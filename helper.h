#pragma once

#include <cstdint>
#include <cstdio>
#include <stdexcept>
#include <string>

namespace ansi {
    constexpr const char* RESET  = "\033[0m";
    constexpr const char* DIM    = "\033[2m";
    constexpr const char* CYAN   = "\033[1;36m";
    constexpr const char* GREEN  = "\033[92m";
    constexpr const char* YELLOW = "\033[93m"; // changed byte
}

inline const char* byte_color(uint8_t curr, const uint8_t* prev, int idx) {
    if (!prev) return ansi::GREEN;
    return (curr != prev[idx]) ? ansi::YELLOW : ansi::DIM;
}

inline void print_state(const char* label, const uint8_t state[16], const uint8_t* prev = nullptr) {
    printf("%s%-12s%s: ", ansi::CYAN, label, ansi::RESET);
    for (int i = 0; i < 16; ++i) {
        if (i == 8) printf("%s| %s", ansi::DIM, ansi::RESET);
        printf("%s%02x %s", byte_color(state[i], prev, i), state[i], ansi::RESET);
    }
    printf("\n");
}

inline void print_state_matrix(const char* label, const uint8_t state[16], const uint8_t* prev = nullptr) {
    printf("%s%s%s\n", ansi::CYAN, label, ansi::RESET);
    for (int row = 0; row < 4; ++row) {
        const char* left  = (row == 0) ? "┌ " : (row == 3) ? "└ " : "│ ";
        const char* right = (row == 0) ? "┐"  : (row == 3) ? "┘"  : "│";

        printf("%s%s%s", ansi::DIM, left, ansi::RESET);
        for (int col = 0; col < 4; ++col) {
            int idx = col * 4 + row;
            printf("%s0x%02x %s", byte_color(state[idx], prev, idx), state[idx], ansi::RESET);
        }
        printf("%s%s%s\n", ansi::DIM, right, ansi::RESET);
    }
    printf("\n");
}

inline void hex_to_bytes(const std::string& hex, uint8_t out[16]) {
    if (hex.size() != 32) {
        throw std::invalid_argument("Hex input must be strictly 32 characters (128 bits).");
    }

    auto hex_val = [](char c) -> uint8_t {
        if (c >= '0' && c <= '9') return static_cast<uint8_t>(c - '0');
        if (c >= 'a' && c <= 'f') return static_cast<uint8_t>(c - 'a' + 10);
        if (c >= 'A' && c <= 'F') return static_cast<uint8_t>(c - 'A' + 10);
        throw std::invalid_argument(std::string("Invalid hex character: ") + c);
    };

    for (int i = 0; i < 16; ++i) {
        out[i] = (hex_val(hex[2 * i]) << 4) | hex_val(hex[2 * i + 1]);
    }
}