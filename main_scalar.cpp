#include "AES_CORE_SCALAR.h"
#include "helper.h"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <string>
#include <thread>

#ifdef _WIN32
#define NOMINMAX
#include <conio.h>
#include <windows.h>
static void enable_win_ansi() {
    SetConsoleOutputCP(CP_UTF8);
    HANDLE hOut = GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD mode = 0;
    if (GetConsoleMode(hOut, &mode)) {
        SetConsoleMode(hOut, mode | ENABLE_VIRTUAL_TERMINAL_PROCESSING);
    }
}
#else
#include <sys/select.h>
#include <termios.h>
#include <unistd.h>
#endif

struct TerminalGuard {
#ifndef _WIN32
    termios orig_termios{};
    bool term_saved = false;
#endif
    TerminalGuard() {
#ifdef _WIN32
        enable_win_ansi();
#else
        if (tcgetattr(STDIN_FILENO, &orig_termios) == 0) {
            term_saved = true;
            termios raw = orig_termios;
            raw.c_lflag &= ~(ICANON | ECHO);
            tcsetattr(STDIN_FILENO, TCSANOW, &raw);
        }
#endif
        std::fputs("\x1b[2J\x1b[?25l", stdout);
        std::fflush(stdout);
    }
    ~TerminalGuard() {
#ifndef _WIN32
        if (term_saved) tcsetattr(STDIN_FILENO, TCSANOW, &orig_termios);
#endif
        std::fputs("\x1b[24;1H\x1b[0m\x1b[?25h\n", stdout);
        std::fflush(stdout);
    }
};

constexpr const char* C_RESET     = "\x1b[0m";
constexpr const char* C_DIM       = "\x1b[38;2;120;130;140m";
constexpr const char* C_CYAN      = "\x1b[38;2;0;220;255m";
constexpr const char* C_AMBER     = "\x1b[1;38;2;255;190;40m";
constexpr const char* C_GREEN     = "\x1b[1;38;2;80;250;123m";
constexpr const char* C_HIT       = "\x1b[1;30;48;2;80;250;123m"; // Black on green
constexpr const char* C_HIT_AMBER = "\x1b[1;30;48;2;255;190;40m"; // Black on amber
constexpr const char* C_HIT_CYAN  = "\x1b[1;30;48;2;0;220;255m";  // Black on cyan
constexpr const char* C_BORDER    = "\x1b[38;2;70;95;110m";

enum class NavAction { Next, SkipSweep, Quit };

struct PlaybackState {
    bool paused   = false;
    int  delay_ms = 350;
};

struct ShiftAnim {
    int     row       = -1;
    int     focus_col = -1;
    int     shift_num = 0;
    uint8_t moved     = 0;
    bool    landed    = false;
};

struct MixColAnim {
    int col = -1; // 0..3 during MixColumns sweep, -1 otherwise
    int row = -1; // 0..3
};

struct XorSumInfo {
    bool        active = false;
    std::string label_a;
    std::string label_b;
    std::string label_r;
    uint8_t     a   = 0;
    uint8_t     b   = 0;
    uint8_t     res = 0;
};

static inline uint8_t gf_xtime(uint8_t x) {
    return static_cast<uint8_t>((x << 1) ^ ((x & 0x80) ? 0x1b : 0x00));
}

static int poll_key() {
#ifdef _WIN32
    return _kbhit() ? _getch() : -1;
#else
    timeval tv{0, 0};
    fd_set fds;
    FD_ZERO(&fds);
    FD_SET(STDIN_FILENO, &fds);
    if (select(STDIN_FILENO + 1, &fds, nullptr, nullptr, &tv) > 0) {
        unsigned char c = 0;
        if (read(STDIN_FILENO, &c, 1) == 1) return c;
    }
    return -1;
#endif
}

static std::string build_status_bar(const PlaybackState& pb) {
    char buf[256];
    std::snprintf(buf, sizeof(buf),
                  "\x1b[23;1H   %s[%s]%s  %s%4dms%s  |  "
                  "%s[Space]%s %s  %s[Enter/n]%s Step  %s[+/-]%s Speed  %s[s]%s Skip  %s[q]%s Quit\x1b[K",
                  pb.paused ? C_AMBER : C_GREEN,
                  pb.paused ? "PAUSED " : "PLAYING", C_RESET,
                  C_CYAN, pb.delay_ms, C_RESET,
                  C_CYAN, C_RESET, pb.paused ? "Play " : "Pause",
                  C_CYAN, C_RESET,
                  C_CYAN, C_RESET,
                  C_CYAN, C_RESET,
                  C_CYAN, C_RESET);
    return buf;
}

static NavAction wait_next(PlaybackState& pb, bool is_sweep = false) {
    auto start = std::chrono::steady_clock::now();

    while (true) {
        int ch = poll_key();
        if (ch != -1) {
            if (ch == 'q' || ch == 'Q') return NavAction::Quit;
            if (ch == 's' || ch == 'S') return NavAction::SkipSweep;
            if (ch == ' ') {
                pb.paused = !pb.paused;
                start = std::chrono::steady_clock::now();
                std::string bar = build_status_bar(pb);
                std::fwrite(bar.data(), 1, bar.size(), stdout);
                std::fflush(stdout);
            } else if (ch == '+' || ch == '=') {
                pb.delay_ms = std::max(30, pb.delay_ms - 50);
                std::string bar = build_status_bar(pb);
                std::fwrite(bar.data(), 1, bar.size(), stdout);
                std::fflush(stdout);
            } else if (ch == '-' || ch == '_') {
                pb.delay_ms = std::min(2000, pb.delay_ms + 50);
                std::string bar = build_status_bar(pb);
                std::fwrite(bar.data(), 1, bar.size(), stdout);
                std::fflush(stdout);
            } else if (pb.paused && (ch == '\r' || ch == '\n' || ch == 'n' || ch == 'N')) {
                return NavAction::Next;
            }
        }

        if (!pb.paused) {
            int target_ms = is_sweep ? std::max(30, pb.delay_ms / 2) : pb.delay_ms;
            auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now() - start).count();
            if (elapsed >= target_ms) return NavAction::Next;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(15));
    }
}

static const char* stage_label(const char* stage, bool abbr) {
    if (!abbr) return stage;
    if (std::strcmp(stage, "Plaintext")   == 0) return "PT";
    if (std::strcmp(stage, "AddRoundKey") == 0) return "ARK";
    if (std::strcmp(stage, "SubBytes")    == 0) return "SB";
    if (std::strcmp(stage, "ShiftRows")   == 0) return "SR";
    if (std::strcmp(stage, "MixColumns")  == 0) return "MC";
    return stage;
}

static std::string byte_to_bin(uint8_t v) {
    std::string s(8, '0');
    for (int b = 7; b >= 0; --b) {
        if ((v >> b) & 1u) s[7 - b] = '1';
    }
    return s;
}

static void append_byte_bits(std::string& out, uint8_t val, const uint8_t* prev_byte,
                             const char* flip_color, int* flip_count) {
    for (int b = 7; b >= 0; --b) {
        uint8_t bit = (val >> b) & 1u;
        bool flipped = prev_byte && (bit != (((*prev_byte) >> b) & 1u));
        if (flipped) {
            if (flip_count) ++(*flip_count);
            out += flip_color;
        } else {
            out += bit ? C_RESET : C_DIM;
        }
        out += static_cast<char>('0' + bit);
    }
    out += C_RESET;
}

static void append_state_bits_box(std::string& out,
                                  const std::string& header_37,
                                  const uint8_t state[16],
                                  const uint8_t* prev,
                                  const char* flip_color,
                                  int revealed_cols,
                                  int active_col,
                                  int active_max_row = 3,
                                  int focus_row = -1,
                                  int focus_col = -1) {
    out += std::string(C_BORDER) + "   ┌─────────────────────────────────────┐\x1b[K\n";
    out += std::string(C_BORDER) + "   │" + C_CYAN + header_37 + C_BORDER + "│\x1b[K\n";
    out += std::string(C_BORDER) + "   ├─────────────────────────────────────┤\x1b[K\n";

    int flipped_total = 0;
    for (int r = 0; r < 4; ++r) {
        out += std::string(C_BORDER) + "   │ ";
        for (int c = 0; c < 4; ++c) {
            bool visible = (c < revealed_cols) &&
                           !(active_col >= 0 && c == active_col && r > active_max_row);
            if (visible) {
                uint8_t val = state[c * 4 + r];
                if (active_col >= 0) {
                    for (int b = 7; b >= 0; --b) {
                        uint8_t bit = (val >> b) & 1u;
                        if (c == active_col && r == focus_row) out += C_GREEN;
                        else if (c == active_col)              out += bit ? flip_color : C_DIM;
                        else                                   out += bit ? C_RESET    : C_DIM;
                        out += static_cast<char>('0' + bit);
                    }
                    out += C_RESET;
                } else {
                    const uint8_t* prev_ptr = prev ? &prev[c * 4 + r] : nullptr;
                    if (r == focus_row && c == focus_col) {
                        for (int b = 7; b >= 0; --b) {
                            uint8_t bit = (val >> b) & 1u;
                            if (prev_ptr && bit != (((*prev_ptr) >> b) & 1u)) ++flipped_total;
                            out += C_GREEN;
                            out += static_cast<char>('0' + bit);
                        }
                        out += C_RESET;
                    } else {
                        append_byte_bits(out, val, prev_ptr, flip_color, &flipped_total);
                    }
                }
            } else {
                out += std::string(C_DIM) + "........" + C_RESET;
            }
            out += ' ';
        }
        out += std::string(C_BORDER) + "│\x1b[K\n";
    }

    out += std::string(C_BORDER) + "   └─────────────────────────────────────┘\x1b[K\n";

    if (prev && active_col < 0) {
        char buf[128];
        std::snprintf(buf, sizeof(buf), "   %sBits flipped:%s %s%3d / 128%s (%4.1f%%)\x1b[K\n\x1b[K\n",
                      C_DIM, C_RESET, flip_color, flipped_total, C_RESET,
                      (flipped_total * 100.0) / 128.0);
        out += buf;
    } else {
        out += "\x1b[K\n";
    }
}

// Draws the stacked bitwise XOR math sum anchored at (start_row, start_col)
static void append_xor_panel(std::string& out, int start_row, int start_col,
                             const XorSumInfo& x, bool abbr) {
    if (!x.active) return;

    std::string bin_a = byte_to_bin(x.a);
    std::string bin_b = byte_to_bin(x.b);
    std::string bin_r = byte_to_bin(x.res);
    const char* hdr   = abbr ? "          XOR SUM          "
                             : "      BITWISE XOR SUM      ";
    char buf[256];

    std::snprintf(buf, sizeof(buf), "\x1b[%d;%dH%s┌───────────────────────────┐\x1b[K",
                  start_row, start_col, C_BORDER);
    out += buf;

    std::snprintf(buf, sizeof(buf), "\x1b[%d;%dH%s│%s%s%s│\x1b[K",
                  start_row + 1, start_col, C_BORDER, C_CYAN, hdr, C_BORDER);
    out += buf;

    std::snprintf(buf, sizeof(buf), "\x1b[%d;%dH%s├───────────────────────────┤\x1b[K",
                  start_row + 2, start_col, C_BORDER);
    out += buf;

    std::snprintf(buf, sizeof(buf), "\x1b[%d;%dH%s│   %s%-10s %02X  %s%s │\x1b[K",
                  start_row + 3, start_col, C_BORDER,
                  C_AMBER, x.label_a.c_str(), x.a, bin_a.c_str(), C_BORDER);
    out += buf;

    std::snprintf(buf, sizeof(buf), "\x1b[%d;%dH%s│ %s⊕%s %s%-10s %02X  %s%s │\x1b[K",
                  start_row + 4, start_col, C_BORDER, C_DIM, C_RESET,
                  C_CYAN, x.label_b.c_str(), x.b, bin_b.c_str(), C_BORDER);
    out += buf;

    std::snprintf(buf, sizeof(buf), "\x1b[%d;%dH%s│ ───────────────────────── │\x1b[K",
                  start_row + 5, start_col, C_BORDER);
    out += buf;

    std::snprintf(buf, sizeof(buf), "\x1b[%d;%dH%s│ %s=%s %s%-10s %02X  %s%s │\x1b[K",
                  start_row + 6, start_col, C_BORDER, C_DIM, C_RESET,
                  C_GREEN, x.label_r.c_str(), x.res, bin_r.c_str(), C_BORDER);
    out += buf;

    std::snprintf(buf, sizeof(buf), "\x1b[%d;%dH%s└───────────────────────────┘\x1b[K",
                  start_row + 7, start_col, C_BORDER);
    out += buf;
}

// Draws the 16x16 S-Box anchored at column 46, rows 3..22
static void append_sbox_panel(std::string& out, uint8_t in_byte, bool abbr) {
    const uint8_t* sbox = AES_CORE_SCALAR::get_sbox();
    int hi = (in_byte >> 4) & 0x0F;
    int lo = in_byte & 0x0F;
    uint8_t out_byte = sbox[in_byte];
    char buf[256];

    std::snprintf(buf, sizeof(buf),
                  "\x1b[3;46H%s%s%s %s%02X%s -> %sRow %X%s, %sCol %X%s -> %s %02X %s\x1b[K",
                  C_CYAN, abbr ? "SBOX:" : "S-BOX LOOKUP:", C_RESET,
                  C_AMBER, in_byte, C_RESET,
                  C_AMBER, hi, C_RESET,
                  C_AMBER, lo, C_RESET,
                  C_HIT, out_byte, C_RESET);
    out += buf;

    out += "\x1b[4;46H     ";
    for (int c = 0; c < 16; ++c) {
        std::snprintf(buf, sizeof(buf), "%s %X %s", (c == lo) ? C_AMBER : C_DIM, c, C_RESET);
        out += buf;
    }
    out += "\x1b[K";

    out += "\x1b[5;46H" + std::string(C_BORDER) + "   ┌─────────────────────────────────────────────────┐\x1b[K";

    for (int r = 0; r < 16; ++r) {
        std::snprintf(buf, sizeof(buf), "\x1b[%d;46H %s%X%s %s│ ",
                      6 + r, (r == hi) ? C_AMBER : C_DIM, r, C_RESET, C_BORDER);
        out += buf;

        for (int c = 0; c < 16; ++c) {
            uint8_t val = sbox[(r << 4) | c];
            if (r == hi && c == lo) {
                std::snprintf(buf, sizeof(buf), "%s%02X%s ", C_HIT, val, C_RESET);
            } else if (r == hi || c == lo) {
                std::snprintf(buf, sizeof(buf), "%s%02X%s ", C_AMBER, val, C_RESET);
            } else {
                std::snprintf(buf, sizeof(buf), "%s%02X%s ", C_DIM, val, C_RESET);
            }
            out += buf;
        }
        out += std::string(C_BORDER) + "│\x1b[K";
    }

    out += "\x1b[22;46H" + std::string(C_BORDER) + "   └─────────────────────────────────────────────────┘\x1b[K";
}

// Draws the MixColumns GF(2^8) Matrix x Column breakdown at column 46, rows 3..16
static void append_mixcol_panel(std::string& out,
                                const uint8_t prev_state[16],
                                const uint8_t next_state[16],
                                int col, int active_row,
                                bool abbr) {
    static constexpr uint8_t MC_MAT[4][4] = {
        { 2, 3, 1, 1 },
        { 1, 2, 3, 1 },
        { 1, 1, 2, 3 },
        { 3, 1, 1, 2 }
    };

    const uint8_t* in_col  = prev_state + col * 4;
    const uint8_t* out_col = next_state + col * 4;
    char buf[256];

    // Row 3: Panel title
    std::snprintf(buf, sizeof(buf), "\x1b[3;46H%s%s%s  %s%s %d, %s %d%s\x1b[K",
                  C_CYAN, abbr ? "MC GF(2^8)" : "MIXCOLUMNS GF(2^8)", C_RESET,
                  C_AMBER, abbr ? "c" : "Col", col, abbr ? "r" : "Row", active_row, C_RESET);
    out += buf;

    // Row 4: Top borders
    out += "\x1b[4;46H" + std::string(C_BORDER) + "┌─────────────┐   ┌────┐     ┌────┐\x1b[K";

    // Rows 5..8: Fixed 4x4 matrix x input column = output column
    for (int r = 0; r < 4; ++r) {
        std::snprintf(buf, sizeof(buf), "\x1b[%d;46H%s│ ", 5 + r, C_BORDER);
        out += buf;

        for (int k = 0; k < 4; ++k) {
            const char* c_mat = (r == active_row) ? C_AMBER : C_DIM;
            std::snprintf(buf, sizeof(buf), "%s%02X%s ", c_mat, MC_MAT[r][k], C_RESET);
            out += buf;
        }

        const char* op_mul = (r == 1) ? "×" : " ";
        const char* op_eq  = (r == 1) ? "=" : " ";

        std::snprintf(buf, sizeof(buf), "%s│ %s%s%s %s│ %s%02X%s %s│  %s%s%s  %s│ ",
                      C_BORDER, C_DIM, op_mul, C_RESET,
                      C_BORDER, C_CYAN, in_col[r], C_RESET,
                      C_BORDER, C_DIM, op_eq, C_RESET, C_BORDER);
        out += buf;

        if (r < active_row) {
            std::snprintf(buf, sizeof(buf), "%s%02X%s %s│\x1b[K", C_GREEN, out_col[r], C_RESET, C_BORDER);
        } else if (r == active_row) {
            std::snprintf(buf, sizeof(buf), "%s%02X%s %s│\x1b[K", C_HIT, out_col[r], C_RESET, C_BORDER);
        } else {
            std::snprintf(buf, sizeof(buf), "%s..%s %s│\x1b[K", C_DIM, C_RESET, C_BORDER);
        }
        out += buf;
    }

    // Row 9: Bottom borders
    out += "\x1b[9;46H" + std::string(C_BORDER) + "└─────────────┘   └────┘     └────┘\x1b[K";
    out += "\x1b[10;46H\x1b[K";

    // Rows 11..14: 4 GF(2^8) terms for active_row
    uint8_t sum = 0;
    for (int k = 0; k < 4; ++k) {
        uint8_t coeff = MC_MAT[active_row][k];
        uint8_t val   = in_col[k];
        uint8_t xt    = gf_xtime(val);
        bool    hi_bit = (val & 0x80) != 0;
        uint8_t prod  = (coeff == 1) ? val : (coeff == 2) ? xt : static_cast<uint8_t>(xt ^ val);
        sum ^= prod;

        const char* prefix = (k == 0) ? "  " : "⊕ ";
        char note[32] = "";
        if (coeff == 2) {
            std::snprintf(note, sizeof(note), "%s", hi_bit ? "(<<1 ⊕ 1B)" : "(<<1)");
        } else if (coeff == 3) {
            std::snprintf(note, sizeof(note), hi_bit ? "(xt ⊕ %02X, 1B)" : "(xt ⊕ %02X)", val);
        }

        std::snprintf(buf, sizeof(buf),
                      "\x1b[%d;46H%s%s%s%02X%s · %s%02X%s = %s%02X%s  %s%s%s\x1b[K",
                      11 + k, C_DIM, prefix,
                      C_AMBER, coeff, C_RESET,
                      C_CYAN,  val,   C_RESET,
                      C_RESET, prod,  C_RESET,
                      hi_bit && coeff > 1 ? C_AMBER : C_DIM, note, C_RESET);
        out += buf;
    }

    // Row 15: Divider
    out += "\x1b[15;46H" + std::string(C_BORDER) + "───────────────────────────────────\x1b[K";

    // Row 16: Final XOR result in hex + binary
    std::string bin_sum = byte_to_bin(sum);
    std::snprintf(buf, sizeof(buf), "\x1b[16;46H%s= %s %d   = %s%02X%s  %s%s%s\x1b[K",
                  C_GREEN, abbr ? "r" : "Row", active_row,
                  C_HIT, sum, C_RESET,
                  C_GREEN, bin_sum.c_str(), C_RESET);
    out += buf;
}

static std::string render_key_frame(const AESKeyStep& ks,
                                    const uint8_t prev_rk[16],
                                    const uint8_t cur_rk[16],
                                    int sub_step,
                                    int sbox_idx,
                                    int rot_phase,
                                    int xor_row,
                                    int frame_idx, int total_frames,
                                    bool abbr,
                                    const PlaybackState& pb) {
    static constexpr const char* STAGES_FULL[8] = {
        "Copy Word 3", "RotWord", "SubWord", "XOR Rcon",
        "Column 0", "Column 1", "Column 2", "Column 3"
    };
    static constexpr const char* STAGES_ABBR[8] = {
        "W3", "RotW", "SubW", "Rcon",
        "Col 0", "Col 1", "Col 2", "Col 3"
    };

    const char* title = abbr ? "AES-128 KEY EXP" : "AES-128 KEY EXPANSION";
    const char* stage = abbr ? STAGES_ABBR[sub_step] : STAGES_FULL[sub_step];

    int revealed_cols = (sub_step >= 4) ? (sub_step - 3) : 0;
    int active_col    = (sub_step >= 4) ? (sub_step - 4) : -1;
    int max_row       = (xor_row >= 0) ? xor_row : 3;

    char buf[512];
    std::string out;
    out.reserve(12288);

    out += "\x1b[H";
    std::snprintf(buf, sizeof(buf),
                  "%s%s%s  |  %s %s%02d/10%s  |  %s%-11s%s  [%02d/%02d]\x1b[K\n\x1b[K\n",
                  C_CYAN, title, C_RESET,
                  abbr ? "Rnd" : "Round", C_AMBER, ks.round, C_RESET,
                  C_GREEN, stage, C_RESET, frame_idx + 1, total_frames);
    out += buf;

    char left_hdr[16], right_hdr[16];
    if (abbr) {
        std::snprintf(left_hdr,  sizeof(left_hdr),  "    RK %02d    ", ks.round - 1);
        std::snprintf(right_hdr, sizeof(right_hdr), "    RK %02d    ", ks.round);
    } else {
        std::snprintf(left_hdr,  sizeof(left_hdr),  "  PREV RK %02d ", ks.round - 1);
        std::snprintf(right_hdr, sizeof(right_hdr), "  NEW  RK %02d ", ks.round);
    }

    out += std::string(C_BORDER) + "   ┌─────────────┐     ┌─────────────┐\x1b[K\n";
    out += std::string(C_BORDER) + "   │" + C_CYAN + left_hdr  + C_BORDER + "│  "
         + C_AMBER + "→" + C_BORDER + "  │" + C_CYAN + right_hdr + C_BORDER + "│\x1b[K\n";
    out += std::string(C_BORDER) + "   ├─────────────┤     ├─────────────┤\x1b[K\n";

    for (int r = 0; r < 4; ++r) {
        out += std::string(C_BORDER) + "   │ ";
        for (int c = 0; c < 4; ++c) {
            uint8_t val = prev_rk[c * 4 + r];
            const char* col = C_DIM;

            if (sub_step == 1 && c == 3 && rot_phase >= 0) {
                val = (rot_phase == 0) ? ks.w3[r] : ks.rot[r];
                bool is_moved = (rot_phase == 0 && r == 0) || (rot_phase == 1 && r == 3);
                col = is_moved ? C_HIT : C_AMBER;
            } else if (active_col >= 0 && c == active_col) {
                col = (r == xor_row) ? C_HIT_AMBER : C_AMBER;
            } else if (sub_step < 4 && c == 3) {
                col = C_AMBER;
            }

            std::snprintf(buf, sizeof(buf), "%s%02X%s ", col, val, C_RESET);
            out += buf;
        }
        out += std::string(C_BORDER) + "│     │ ";

        for (int c = 0; c < 4; ++c) {
            bool visible = (c < revealed_cols) && !(c == active_col && r > max_row);
            if (visible) {
                const char* col = C_DIM;
                if (c == active_col) {
                    col = (r == xor_row) ? C_HIT : C_GREEN;
                } else if (active_col > 0 && c == active_col - 1) {
                    col = (r == xor_row) ? C_HIT_CYAN : C_CYAN;
                }
                std::snprintf(buf, sizeof(buf), "%s%02X%s ", col, cur_rk[c * 4 + r], C_RESET);
            } else {
                std::snprintf(buf, sizeof(buf), "%s..%s ", C_DIM, C_RESET);
            }
            out += buf;
        }
        out += std::string(C_BORDER) + "│\x1b[K\n";
    }

    out += std::string(C_BORDER) + "   └─────────────┘     └─────────────┘\x1b[K\n\x1b[K\n";

    if (sub_step == 1 && rot_phase >= 0) {
        if (rot_phase == 0) {
            std::snprintf(buf, sizeof(buf), "   %s%s: lift top byte %s %02X %s from Col 3%s\x1b[K\n\x1b[K\n",
                          C_CYAN, abbr ? "RotW" : "RotWord", C_HIT, ks.w3[0], C_CYAN, C_RESET);
        } else {
            std::snprintf(buf, sizeof(buf), "   %s%s: Col 3 shifted up -> %s %02X %s wrapped to bottom%s\x1b[K\n\x1b[K\n",
                          C_CYAN, abbr ? "RotW" : "RotWord", C_HIT, ks.rot[3], C_CYAN, C_RESET);
        }
        out += buf;
    } else if (sub_step == 2 && sbox_idx >= 0) {
        out += "   " + std::string(C_CYAN) + (abbr ? "SubW: [" : "SubWord: [") + C_RESET;
        for (int i = 0; i < 4; ++i) {
            uint8_t val = (i <= sbox_idx) ? ks.sub[i] : ks.rot[i];
            const char* col = (i == sbox_idx) ? C_GREEN : ((i < sbox_idx) ? C_AMBER : C_DIM);
            std::snprintf(buf, sizeof(buf), "%s%02X%s%s", col, val, C_RESET, (i < 3) ? " " : "");
            out += buf;
        }
        out += std::string(C_CYAN) + "]" + C_RESET + "\x1b[K\n\x1b[K\n";
    } else {
        switch (sub_step) {
            case 0:
                std::snprintf(buf, sizeof(buf), "   %s%s: [%02X %02X %02X %02X]%s\x1b[K\n\x1b[K\n",
                              C_CYAN, abbr ? "W3" : "Word 3 (last column)",
                              ks.w3[0], ks.w3[1], ks.w3[2], ks.w3[3], C_RESET);
                break;
            case 1:
                std::snprintf(buf, sizeof(buf), "   %s%s: [%02X %02X %02X %02X]%s\x1b[K\n\x1b[K\n",
                              C_CYAN, abbr ? "RotW" : "Rotate Word up by 1",
                              ks.rot[0], ks.rot[1], ks.rot[2], ks.rot[3], C_RESET);
                break;
            case 2:
                std::snprintf(buf, sizeof(buf), "   %s%s: [%02X %02X %02X %02X]%s\x1b[K\n\x1b[K\n",
                              C_CYAN, abbr ? "SubW" : "Substitute Word (S-Box)",
                              ks.sub[0], ks.sub[1], ks.sub[2], ks.sub[3], C_RESET);
                break;
            case 3:
                std::snprintf(buf, sizeof(buf), "   %s%s %02X: [%02X %02X %02X %02X]%s\x1b[K\n\x1b[K\n",
                              C_CYAN, abbr ? "⊕ Rcon" : "XOR Round Constant", ks.rcon_byte,
                              ks.g_out[0], ks.g_out[1], ks.g_out[2], ks.g_out[3], C_RESET);
                break;
            case 4:
                std::snprintf(buf, sizeof(buf), "   %sCol 0%s = %sPrev[0]%s ⊕ %sg(W3)%s\x1b[K\n\x1b[K\n",
                              C_GREEN, C_RESET, C_AMBER, C_RESET, C_CYAN, C_RESET);
                break;
            default:
                std::snprintf(buf, sizeof(buf), "   %sCol %d%s = %sPrev[%d]%s ⊕ %sNew[%d]%s\x1b[K\n\x1b[K\n",
                              C_GREEN, active_col, C_RESET,
                              C_AMBER, active_col, C_RESET,
                              C_CYAN,  active_col - 1, C_RESET);
                break;
        }
        out += buf;
    }

    char bits_hdr[48];
    if (abbr) std::snprintf(bits_hdr, sizeof(bits_hdr), "           RK %02d (128-BIT)           ", ks.round);
    else      std::snprintf(bits_hdr, sizeof(bits_hdr), "      NEW RK %02d BITS (128-bit)       ", ks.round);
    append_state_bits_box(out, bits_hdr, cur_rk, nullptr, C_GREEN, revealed_cols, active_col, max_row, xor_row, active_col);

    int bar_w = 37;
    int filled = ((frame_idx + 1) * bar_w) / total_frames;
    out += "   [";
    out += C_CYAN;
    for (int i = 0; i < bar_w; ++i) out += (i < filled) ? "█" : "░";
    out += C_RESET;
    out += "]\x1b[K\n\x1b[J";

    if (sub_step == 2 && sbox_idx >= 0) {
        append_sbox_panel(out, ks.rot[sbox_idx], abbr);
    } else if (sub_step == 3) {
        XorSumInfo x;
        x.active  = true;
        x.label_a = "SubW[r0]";
        x.label_b = "Rcon";
        x.label_r = "g(W3)[r0]";
        x.a       = ks.sub[0];
        x.b       = ks.rcon_byte;
        x.res     = ks.g_out[0];
        append_xor_panel(out, 3, 46, x, abbr);
    } else if (active_col >= 0 && xor_row >= 0) {
        char la[16], lb[16], lr[16];
        std::snprintf(la, sizeof(la), "P[c%d,r%d]", active_col, xor_row);
        std::snprintf(lr, sizeof(lr), "N[c%d,r%d]", active_col, xor_row);
        uint8_t b_val = 0;
        if (active_col == 0) {
            std::snprintf(lb, sizeof(lb), "g(W3)[r%d]", xor_row);
            b_val = ks.g_out[xor_row];
        } else {
            std::snprintf(lb, sizeof(lb), "N[c%d,r%d]", active_col - 1, xor_row);
            b_val = cur_rk[(active_col - 1) * 4 + xor_row];
        }

        XorSumInfo x;
        x.active  = true;
        x.label_a = la;
        x.label_b = lb;
        x.label_r = lr;
        x.a       = prev_rk[active_col * 4 + xor_row];
        x.b       = b_val;
        x.res     = cur_rk[active_col * 4 + xor_row];
        append_xor_panel(out, 3, 46, x, abbr);
    }

    out += build_status_bar(pb);
    return out;
}

static std::string render_enc_frame(const AESTraceStep& step,
                                    const uint8_t* display_state,
                                    const uint8_t* prev,
                                    const uint8_t* rk,
                                    int active_byte,
                                    const ShiftAnim& sa,
                                    const MixColAnim& mc,
                                    int idx, int total,
                                    bool abbr,
                                    const PlaybackState& pb) {
    bool is_ark = (std::strcmp(step.stage, "AddRoundKey") == 0) && prev && rk;
    const char* title = abbr ? "AES-128 ENC" : "AES-128 ENCRYPTION";
    const char* stage = stage_label(step.stage, abbr);

    char buf[512];
    std::string out;
    out.reserve(12288);

    out += "\x1b[H";
    std::snprintf(buf, sizeof(buf),
                  "%s%s%s  |  %s %s%02d/10%s  |  %s%-11s%s  [%02d/%02d]\x1b[K\n\x1b[K\n",
                  C_CYAN, title, C_RESET,
                  abbr ? "Rnd" : "Round", C_AMBER, step.round, C_RESET,
                  C_GREEN, stage, C_RESET, idx + 1, total);
    out += buf;

    if (is_ark) {
        const char* h_st  = abbr ? "     ST      " : " STATE (4x4) ";
        const char* h_rk  = abbr ? "     RK      " : "  ROUND KEY  ";
        const char* h_res = abbr ? "     OUT     " : "   RESULT    ";

        out += std::string(C_BORDER) + "   ┌─────────────┐     ┌─────────────┐     ┌─────────────┐\x1b[K\n";
        out += std::string(C_BORDER) + "   │" + C_AMBER + h_st  + C_BORDER + "│  "
             + C_AMBER + "⊕" + C_BORDER + "  │" + C_CYAN  + h_rk  + C_BORDER + "│  "
             + C_AMBER + "=" + C_BORDER + "  │" + C_GREEN + h_res + C_BORDER + "│\x1b[K\n";
        out += std::string(C_BORDER) + "   ├─────────────┤     ├─────────────┤     ├─────────────┤\x1b[K\n";

        for (int r = 0; r < 4; ++r) {
            out += std::string(C_BORDER) + "   │ ";
            for (int c = 0; c < 4; ++c) {
                int pos = c * 4 + r;
                const char* col = (active_byte >= 0)
                                ? ((pos == active_byte) ? C_HIT_AMBER : C_DIM)
                                : C_RESET;
                std::snprintf(buf, sizeof(buf), "%s%02X%s ", col, prev[pos], C_RESET);
                out += buf;
            }
            out += std::string(C_BORDER) + "│     │ ";

            for (int c = 0; c < 4; ++c) {
                int pos = c * 4 + r;
                const char* col = (active_byte >= 0)
                                ? ((pos == active_byte) ? C_HIT_CYAN : C_DIM)
                                : C_CYAN;
                std::snprintf(buf, sizeof(buf), "%s%02X%s ", col, rk[pos], C_RESET);
                out += buf;
            }
            out += std::string(C_BORDER) + "│     │ ";

            for (int c = 0; c < 4; ++c) {
                int pos = c * 4 + r;
                if (active_byte >= 0 && pos > active_byte) {
                    std::snprintf(buf, sizeof(buf), "%s..%s ", C_DIM, C_RESET);
                } else {
                    uint8_t val = display_state[pos];
                    const char* col = (pos == active_byte)
                                    ? C_HIT
                                    : ((val != prev[pos]) ? C_GREEN : C_RESET);
                    std::snprintf(buf, sizeof(buf), "%s%02X%s ", col, val, C_RESET);
                }
                out += buf;
            }
            out += std::string(C_BORDER) + "│\x1b[K\n";
        }

        out += std::string(C_BORDER) + "   └─────────────┘     └─────────────┘     └─────────────┘\x1b[K\n\x1b[K\n";
    } else {
        const char* h_st = abbr ? "     ST      " : " STATE (4x4) ";

        out += std::string(C_BORDER) + "   ┌─────────────┐\x1b[K\n";
        out += std::string(C_BORDER) + "   │" + C_CYAN + h_st + C_BORDER + "│\x1b[K\n";
        out += std::string(C_BORDER) + "   ├─────────────┤\x1b[K\n";

        for (int r = 0; r < 4; ++r) {
            out += std::string(C_BORDER) + "   │ ";
            for (int c = 0; c < 4; ++c) {
                int pos = c * 4 + r;
                uint8_t val = display_state[pos];
                const char* col = C_RESET;

                if (mc.col >= 0) {
                    if (c == mc.col && r == mc.row)      col = C_HIT;
                    else if (c == mc.col && r < mc.row)  col = C_GREEN;
                    else if (c == mc.col)                col = C_AMBER;
                    else if (c < mc.col)                 col = C_CYAN;
                    else                                 col = C_DIM;
                } else if (sa.row >= 0) {
                    if (r == sa.row && c == sa.focus_col) col = C_HIT;
                    else if (r == sa.row)                 col = (sa.row == 0) ? C_CYAN : C_AMBER;
                    else if (r < sa.row)                  col = C_CYAN;
                    else                                  col = C_DIM;
                } else if (active_byte >= 0) {
                    if (pos == active_byte)     col = C_HIT;
                    else if (pos < active_byte) col = C_AMBER;
                    else                        col = C_DIM;
                } else if (prev && val != prev[pos]) {
                    col = C_AMBER;
                }

                std::snprintf(buf, sizeof(buf), "%s%02X%s ", col, val, C_RESET);
                out += buf;
            }
            out += std::string(C_BORDER) + "│";

            if (sa.row == r) {
                if (sa.row == 0) {
                    std::snprintf(buf, sizeof(buf), "  %s← 0 shifts (unchanged)%s", C_CYAN, C_RESET);
                } else if (sa.shift_num == 0) {
                    std::snprintf(buf, sizeof(buf), "  %s← track %s %02X %s at Col 0 (0/%d)%s",
                                  C_AMBER, C_HIT, sa.moved, C_AMBER, sa.row, C_RESET);
                } else {
                    std::snprintf(buf, sizeof(buf), "  %s← %s %02X %s at Col %d (shift %d/%d)%s",
                                  C_GREEN, C_HIT, sa.moved, C_GREEN, sa.focus_col, sa.shift_num, sa.row, C_RESET);
                }
                out += buf;
            }
            out += "\x1b[K\n";
        }

        out += std::string(C_BORDER) + "   └─────────────┘\x1b[K\n\x1b[K\n";
    }

    int focus_r = (mc.col >= 0) ? mc.row
                : (sa.row >= 0) ? sa.row
                : ((is_ark && active_byte >= 0) ? (active_byte % 4) : -1);
    int focus_c = (mc.col >= 0) ? mc.col
                : (sa.row >= 0) ? sa.focus_col
                : ((is_ark && active_byte >= 0) ? (active_byte / 4) : -1);

    const char* bits_hdr = abbr ? "            ST (128-BIT)             "
                                : "         STATE BITS (128-bit)        ";
    append_state_bits_box(out, bits_hdr, display_state, prev, is_ark ? C_GREEN : C_AMBER,
                          4, -1, 3, focus_r, focus_c);

    int bar_w = 37;
    int filled = ((idx + 1) * bar_w) / total;
    out += "   [";
    out += C_CYAN;
    for (int i = 0; i < bar_w; ++i) out += (i < filled) ? "█" : "░";
    out += C_RESET;
    out += "]\x1b[K\n\x1b[J";

    // Right-hand side panel: XOR Sum (AddRoundKey), MixColumns GF(2^8), or S-Box (SubBytes)
    if (is_ark && active_byte >= 0) {
        int r = active_byte % 4;
        int c = active_byte / 4;
        char la[16], lb[16], lr[16];
        std::snprintf(la, sizeof(la), "ST[r%d,c%d]",  r, c);
        std::snprintf(lb, sizeof(lb), "RK[r%d,c%d]",  r, c);
        std::snprintf(lr, sizeof(lr), "OUT[r%d,c%d]", r, c);

        XorSumInfo x;
        x.active  = true;
        x.label_a = la;
        x.label_b = lb;
        x.label_r = lr;
        x.a       = prev[active_byte];
        x.b       = rk[active_byte];
        x.res     = display_state[active_byte];
        append_xor_panel(out, 3, 62, x, abbr);
    } else if (mc.col >= 0 && prev) {
        append_mixcol_panel(out, prev, step.state, mc.col, mc.row, abbr);
    } else if (!is_ark && active_byte >= 0 && prev) {
        append_sbox_panel(out, prev[active_byte], abbr);
    }

    out += build_status_bar(pb);
    return out;
}

static NavAction play_key_expansion(const AESKeyTrace& ktrace, const AES_CORE_SCALAR& aes,
                                    PlaybackState& pb, bool abbr) {
    constexpr int total_frames = 10 * 8;
    int frame_idx = 0;

    for (int r = 0; r < 10; ++r) {
        const AESKeyStep& ks = ktrace.steps[r];
        const uint8_t* prev_rk = aes.get_round_key(ks.round - 1);
        const uint8_t* cur_rk  = aes.get_round_key(ks.round);

        for (int sub = 0; sub < 8; ++sub, ++frame_idx) {
            if (sub == 1) {
                for (int phase = 0; phase < 2; ++phase) {
                    std::string frame = render_key_frame(ks, prev_rk, cur_rk, sub, -1, phase, -1, frame_idx, total_frames, abbr, pb);
                    std::fwrite(frame.data(), 1, frame.size(), stdout);
                    std::fflush(stdout);
                    NavAction act = wait_next(pb, true);
                    if (act == NavAction::Quit)      return NavAction::Quit;
                    if (act == NavAction::SkipSweep) break;
                }
            } else if (sub == 2) {
                for (int b = 0; b < 4; ++b) {
                    std::string frame = render_key_frame(ks, prev_rk, cur_rk, sub, b, -1, -1, frame_idx, total_frames, abbr, pb);
                    std::fwrite(frame.data(), 1, frame.size(), stdout);
                    std::fflush(stdout);
                    NavAction act = wait_next(pb, true);
                    if (act == NavAction::Quit)      return NavAction::Quit;
                    if (act == NavAction::SkipSweep) break;
                }
            } else if (sub >= 4) {
                bool skipped = false;
                for (int row = 0; row < 4; ++row) {
                    std::string frame = render_key_frame(ks, prev_rk, cur_rk, sub, -1, -1, row, frame_idx, total_frames, abbr, pb);
                    std::fwrite(frame.data(), 1, frame.size(), stdout);
                    std::fflush(stdout);
                    NavAction act = wait_next(pb, true);
                    if (act == NavAction::Quit)      return NavAction::Quit;
                    if (act == NavAction::SkipSweep) { skipped = true; break; }
                }
                if (skipped) {
                    std::string frame = render_key_frame(ks, prev_rk, cur_rk, sub, -1, -1, -1, frame_idx, total_frames, abbr, pb);
                    std::fwrite(frame.data(), 1, frame.size(), stdout);
                    std::fflush(stdout);
                    if (wait_next(pb, false) == NavAction::Quit) return NavAction::Quit;
                }
            } else {
                std::string frame = render_key_frame(ks, prev_rk, cur_rk, sub, -1, -1, -1, frame_idx, total_frames, abbr, pb);
                std::fwrite(frame.data(), 1, frame.size(), stdout);
                std::fflush(stdout);
                if (wait_next(pb, false) == NavAction::Quit) return NavAction::Quit;
            }
        }
    }
    return NavAction::Next;
}

static NavAction play_encryption(const AESTrace& trace, const AES_CORE_SCALAR& aes,
                                 PlaybackState& pb, bool abbr) {
    std::fputs("\x1b[2J", stdout);
    const ShiftAnim  no_shift;
    const MixColAnim no_mc;

    for (int i = 0; i < trace.count; ++i) {
        const AESTraceStep& step = trace.steps[i];
        const uint8_t* prev = (i > 0) ? trace.steps[i - 1].state : nullptr;
        const uint8_t* rk   = aes.get_round_key(step.round);

        if ((std::strcmp(step.stage, "SubBytes") == 0 ||
             std::strcmp(step.stage, "AddRoundKey") == 0) && prev) {
            uint8_t partial[16];
            std::memcpy(partial, prev, 16);
            bool skipped = false;

            for (int b = 0; b < 16; ++b) {
                partial[b] = step.state[b];
                std::string frame = render_enc_frame(step, partial, prev, rk, b, no_shift, no_mc, i, trace.count, abbr, pb);
                std::fwrite(frame.data(), 1, frame.size(), stdout);
                std::fflush(stdout);
                NavAction act = wait_next(pb, true);
                if (act == NavAction::Quit) return NavAction::Quit;
                if (act == NavAction::SkipSweep) {
                    skipped = true;
                    break;
                }
            }
            if (skipped) {
                std::string frame = render_enc_frame(step, step.state, prev, rk, -1, no_shift, no_mc, i, trace.count, abbr, pb);
                std::fwrite(frame.data(), 1, frame.size(), stdout);
                std::fflush(stdout);
                if (wait_next(pb, false) == NavAction::Quit) return NavAction::Quit;
            }
        } else if (std::strcmp(step.stage, "ShiftRows") == 0 && prev) {
            uint8_t cur[16];
            std::memcpy(cur, prev, 16);
            bool skipped = false;

            // Row 0: 0 shifts
            {
                ShiftAnim r0{ 0, -1, 0, cur[0], true };
                std::string f0 = render_enc_frame(step, cur, prev, rk, -1, r0, no_mc, i, trace.count, abbr, pb);
                std::fwrite(f0.data(), 1, f0.size(), stdout);
                std::fflush(stdout);
                NavAction act = wait_next(pb, true);
                if (act == NavAction::Quit)      return NavAction::Quit;
                if (act == NavAction::SkipSweep) skipped = true;
            }

            // Rows 1..3: lock onto original Col 0 byte and track it across shifts
            for (int row = 1; row <= 3 && !skipped; ++row) {
                uint8_t anchor = cur[0 * 4 + row];
                int anchor_col = 0;

                ShiftAnim start_beat{ row, anchor_col, 0, anchor, false };
                std::string fs = render_enc_frame(step, cur, prev, rk, -1, start_beat, no_mc, i, trace.count, abbr, pb);
                std::fwrite(fs.data(), 1, fs.size(), stdout);
                std::fflush(stdout);
                NavAction act = wait_next(pb, true);
                if (act == NavAction::Quit)      return NavAction::Quit;
                if (act == NavAction::SkipSweep) { skipped = true; break; }

                for (int s = 1; s <= row && !skipped; ++s) {
                    uint8_t left = cur[0 * 4 + row];
                    cur[0 * 4 + row] = cur[1 * 4 + row];
                    cur[1 * 4 + row] = cur[2 * 4 + row];
                    cur[2 * 4 + row] = cur[3 * 4 + row];
                    cur[3 * 4 + row] = left;
                    anchor_col = (anchor_col + 3) % 4; // 0 -> 3 -> 2 -> 1

                    ShiftAnim step_beat{ row, anchor_col, s, anchor, true };
                    std::string fn = render_enc_frame(step, cur, prev, rk, -1, step_beat, no_mc, i, trace.count, abbr, pb);
                    std::fwrite(fn.data(), 1, fn.size(), stdout);
                    std::fflush(stdout);
                    act = wait_next(pb, true);
                    if (act == NavAction::Quit)      return NavAction::Quit;
                    if (act == NavAction::SkipSweep) { skipped = true; break; }
                }
            }

            if (skipped) {
                std::string frame = render_enc_frame(step, step.state, prev, rk, -1, no_shift, no_mc, i, trace.count, abbr, pb);
                std::fwrite(frame.data(), 1, frame.size(), stdout);
                std::fflush(stdout);
                if (wait_next(pb, false) == NavAction::Quit) return NavAction::Quit;
            }
        } else if (std::strcmp(step.stage, "MixColumns") == 0 && prev) {
            uint8_t partial[16];
            std::memcpy(partial, prev, 16);
            bool skipped = false;

            for (int col = 0; col < 4 && !skipped; ++col) {
                for (int row = 0; row < 4 && !skipped; ++row) {
                    int pos = col * 4 + row;
                    partial[pos] = step.state[pos];

                    MixColAnim mc{ col, row };
                    std::string frame = render_enc_frame(step, partial, prev, rk, -1, no_shift, mc, i, trace.count, abbr, pb);
                    std::fwrite(frame.data(), 1, frame.size(), stdout);
                    std::fflush(stdout);
                    NavAction act = wait_next(pb, true);
                    if (act == NavAction::Quit)      return NavAction::Quit;
                    if (act == NavAction::SkipSweep) { skipped = true; break; }
                }
            }

            if (skipped) {
                std::string frame = render_enc_frame(step, step.state, prev, rk, -1, no_shift, no_mc, i, trace.count, abbr, pb);
                std::fwrite(frame.data(), 1, frame.size(), stdout);
                std::fflush(stdout);
                if (wait_next(pb, false) == NavAction::Quit) return NavAction::Quit;
            }
        } else {
            std::string frame = render_enc_frame(step, step.state, prev, rk, -1, no_shift, no_mc, i, trace.count, abbr, pb);
            std::fwrite(frame.data(), 1, frame.size(), stdout);
            std::fflush(stdout);
            if (wait_next(pb, false) == NavAction::Quit) return NavAction::Quit;
        }
    }
    return NavAction::Next;
}

int main(int argc, char* argv[]) {
    if (argc < 3) {
        std::cout << "Usage: " << argv[0]
                  << " <plaintext_hex> <key_hex> [--matrix | --animate [--skip-keys] [--abbr] [--step] [--delay <ms>]]\n";
        return 1;
    }

    bool matrix_mode  = false;
    bool animate_mode = false;
    bool skip_keys    = false;
    bool abbr_mode    = false;
    PlaybackState pb;

    for (int i = 3; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--matrix")         matrix_mode  = true;
        else if (arg == "--animate")   animate_mode = true;
        else if (arg == "--skip-keys") skip_keys    = true;
        else if (arg == "--abbr")      abbr_mode    = true;
        else if (arg == "--step")      pb.paused    = true;
        else if (arg == "--delay" && i + 1 < argc) pb.delay_ms = std::stoi(argv[++i]);
    }

    auto show = [&](const char* label, const uint8_t state[16], const uint8_t* prev = nullptr) {
        if (matrix_mode) print_state_matrix(label, state, prev);
        else             print_state(label, state, prev);
    };

    try {
        uint8_t pt[16], key[16], ct[16];
        hex_to_bytes(argv[1], pt);
        hex_to_bytes(argv[2], key);

        if (animate_mode) {
            AESKeyTrace ktrace;
            AES_CORE_SCALAR aes(key, &ktrace);
            AESTrace etrace;
            aes.encrypt_block<true>(pt, ct, &etrace);

            TerminalGuard guard;
            if (!skip_keys) {
                if (play_key_expansion(ktrace, aes, pb, abbr_mode) == NavAction::Quit) return 0;
            }
            play_encryption(etrace, aes, pb, abbr_mode);
        } else {
            AES_CORE_SCALAR aes(key);
            for (int round = 0; round < 11; ++round) {
                std::string label = (abbr_mode ? "RK " : "Round Key ") + std::to_string(round);
                const uint8_t* prev = (round > 0) ? aes.get_round_key(round - 1) : nullptr;
                show(label.c_str(), aes.get_round_key(round), prev);
            }
            aes.encrypt_block<false>(pt, ct);
            show(abbr_mode ? "CT" : "Ciphertext", ct, pt);
        }
    } catch (const std::exception& e) {
        std::cerr << "Error: " << e.what() << "\n";
        return 1;
    }

    return 0;
}