#include "AES_CORE_NEON.h"
#include "helper.h"
#include <iostream>
#include <string>

int main(int argc, char* argv[]) {
    if (argc < 3 || argc > 4) {
        std::cout << "Usage: " << argv[0]
                  << " <plaintext_hex> <key_hex> [--matrix]\n";
        return 1;
    }

    bool matrix_mode = (argc == 4 && std::string(argv[3]) == "--matrix");

    auto show = [&](const char* label, const uint8_t state[16], const uint8_t* prev = nullptr) {
        if (matrix_mode) {
            print_state_matrix(label, state, prev);
        } else {
            print_state(label, state, prev);
        }
    };

    try {
        uint8_t pt[16], key[16], ct[16];
        hex_to_bytes(argv[1], pt);
        hex_to_bytes(argv[2], key);

        AES_CORE_NEON aes(key);

        for (int round = 0; round < 11; ++round) {
            std::string label = "Round Key " + std::to_string(round);
            const uint8_t* prev = (round > 0) ? aes.get_round_key(round - 1) : nullptr;
            show(label.c_str(), aes.get_round_key(round), prev);
        }

        aes.encrypt_block(pt, ct);
        show("Ciphertext", ct, pt);
    }
    catch (const std::exception& e) {
        std::cerr << "Error: " << e.what() << std::endl;
        return 1;
    }

    return 0;
}
