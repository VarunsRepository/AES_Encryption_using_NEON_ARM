#pragma once
#include <cstdint>
#include <cstring>

struct AESTraceStep {
    int round;
    const char* stage;
    uint8_t state[16];
};

struct AESTrace {
    AESTraceStep steps[41];
    int count = 0;

    void push(int round, const char* stage, const uint8_t s[16]) {
        if (count < 41) {
            steps[count].round = round;
            steps[count].stage = stage;
            std::memcpy(steps[count].state, s, 16);
            ++count;
        }
    }
};

struct AESKeyStep {
    int round;
    uint8_t w3[4];
    uint8_t rot[4];
    uint8_t sub[4];
    uint8_t rcon_byte;
    uint8_t g_out[4];
};

struct AESKeyTrace {
    AESKeyStep steps[10];
};

class AES_CORE_SCALAR {
public:
    explicit AES_CORE_SCALAR(const uint8_t key[16]);            // Fast path (no trace)
    AES_CORE_SCALAR(const uint8_t key[16], AESKeyTrace* trace); // Traced key expansion

    template <bool Trace = false>
    void encrypt_block(const uint8_t in[16], uint8_t out[16], AESTrace* trace = nullptr) const;

    const uint8_t* get_round_key(int round) const { return round_keys[round]; }

     static const uint8_t* get_sbox();


private:
    uint8_t round_keys[11][16];

    template <bool Trace>
    void generate_round_keys(const uint8_t key[16], AESKeyTrace* trace);
};

 