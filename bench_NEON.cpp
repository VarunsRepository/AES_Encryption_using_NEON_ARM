#include "AES_CORE_NEON.h"
#include "helper.h"
#include <chrono>
#include <cstdio>
#include <cstring>
#include <vector>

using Clock = std::chrono::steady_clock;

int main() {
    // -------------------------------------------------------------------------
    // 1. MULTI-VECTOR SANITY CHECK (Known-Answer Tests)
    // Verify correctness against 3 standard vectors before timing anything so
    // we never accidentally benchmark a broken NEON or Scalar implementation.
    // -------------------------------------------------------------------------
    struct TestVector {
        uint8_t key[16];
        uint8_t pt[16];
        uint8_t ct[16];
    };

    const TestVector vectors[] = {
        // Stallings textbook vector
        {
            {0x0f,0x15,0x71,0xc9,0x47,0xd9,0xe8,0x59,0x0c,0xb7,0xad,0xd6,0xaf,0x7f,0x67,0x98},
            {0x01,0x23,0x45,0x67,0x89,0xab,0xcd,0xef,0xfe,0xdc,0xba,0x98,0x76,0x54,0x32,0x10},
            {0xff,0x0b,0x84,0x4a,0x08,0x53,0xbf,0x7c,0x69,0x34,0xab,0x43,0x64,0x14,0x8f,0xb9}
        },
        // NIST FIPS-197 Appendix B
        {
            {0x2b,0x7e,0x15,0x16,0x28,0xae,0xd2,0xa6,0xab,0xf7,0x15,0x88,0x09,0xcf,0x4f,0x3c},
            {0x32,0x43,0xf6,0xa8,0x88,0x5a,0x30,0x8d,0x31,0x31,0x98,0xa2,0xe0,0x37,0x07,0x34},
            {0x39,0x25,0x84,0x1d,0x02,0xdc,0x09,0xfb,0xdc,0x11,0x85,0x97,0x19,0x6a,0x0b,0x32}
        },
        // NIST FIPS-197 Appendix C.1
        {
            {0x00,0x01,0x02,0x03,0x04,0x05,0x06,0x07,0x08,0x09,0x0a,0x0b,0x0c,0x0d,0x0e,0x0f},
            {0x00,0x11,0x22,0x33,0x44,0x55,0x66,0x77,0x88,0x99,0xaa,0xbb,0xcc,0xdd,0xee,0xff},
            {0x69,0xc4,0xe0,0xd8,0x6a,0x7b,0x04,0x30,0xd8,0xcd,0xb7,0x80,0x70,0xb4,0xc5,0x5a}
        }
    };

    for (size_t v = 0; v < sizeof(vectors) / sizeof(vectors[0]); ++v) {
        AES_CORE_NEON test_aes(vectors[v].key);
        uint8_t check[16];
        test_aes.encrypt_block(vectors[v].pt, check);
        if (std::memcmp(check, vectors[v].ct, 16) != 0) {
            printf("ERROR: Sanity check failed on test vector %zu! Aborting.\n", v);
            print_state("Got", check);
            print_state("Expected", vectors[v].ct);
            return 1;
        }
    }

    // Use the first vector's key/plaintext for the encryption benchmarks
    AES_CORE_NEON aes(vectors[0].key);
    uint8_t block[16];
    std::memcpy(block, vectors[0].pt, 16);

    // -------------------------------------------------------------------------
    // 2. WARMUP
    // Untimed iterations to wake up the CPU frequency governor (boost clocks)
    // and pull the 256-byte SBOX + round_keys into L1 cache before timing.
    // -------------------------------------------------------------------------
    for (int i = 0; i < 10'000; ++i) {
        aes.encrypt_block(block, block);
    }

    // -------------------------------------------------------------------------
    // 3. BENCHMARK A: Chained Block (Pure Latency)
    // Feeds ciphertext of iteration N directly back as plaintext of N+1.
    // - Isolates raw CPU/NEON math latency (data stays hot in L1/registers).
    // - Cheat-proof: -O3 cannot skip iterations because each block depends on
    //   the previous one, and we print the final byte as an observable sink.
    // -------------------------------------------------------------------------
    constexpr size_t CHAIN_ITERS = 5'000'000;
    auto t0 = Clock::now();
    for (size_t i = 0; i < CHAIN_ITERS; ++i) {
        aes.encrypt_block(block, block);
    }
    auto t1 = Clock::now();

    double chain_sec = std::chrono::duration<double>(t1 - t0).count();
    double chain_ns  = (chain_sec * 1e9) / CHAIN_ITERS;
    double chain_mbs = (CHAIN_ITERS * 16.0) / (1e6 * chain_sec);

    printf("[Chained Block - Latency]\n");
    printf("  Blocks    : %zu\n", CHAIN_ITERS);
    printf("  Time      : %.3f s\n", chain_sec);
    printf("  Latency   : %.2f ns/block\n", chain_ns);
    printf("  Throughput: %.2f MB/s\n", chain_mbs);
    printf("  Sink byte : 0x%02x\n\n", block[0]);

    // -------------------------------------------------------------------------
    // 4. BENCHMARK B: In-Memory Buffer (Real-World Throughput)
    // Streams 16 MB of independent blocks through RAM/cache (4 passes = 64 MB).
    // - Populated with non-repeating bytes BEFORE timing so -O3/-flto cannot
    //   encrypt one constant block and memcpy the rest.
    // - Uses a zero-cost compiler barrier (asm volatile) so the compiler must
    //   assume the entire output buffer is read externally.
    // -------------------------------------------------------------------------
    constexpr size_t BUF_BLOCKS = 1'048'576; // 16 MB
    constexpr size_t PASSES     = 4;         // 64 MB total
    std::vector<uint8_t> in(BUF_BLOCKS * 16);
    std::vector<uint8_t> out(BUF_BLOCKS * 16);

    for (size_t i = 0; i < in.size(); ++i) {
        in[i] = static_cast<uint8_t>(i * 31 + 7); // non-repeating pattern
    }

    auto t2 = Clock::now();
    for (size_t p = 0; p < PASSES; ++p) {
        for (size_t i = 0; i < BUF_BLOCKS; ++i) {
            aes.encrypt_block(&in[i * 16], &out[i * 16]);
        }
        // Zero-instruction compiler barrier: prevents -O3/-flto from dropping
        // earlier passes or skipping blocks other than out.back().
        asm volatile("" : : "r"(out.data()) : "memory");
    }
    auto t3 = Clock::now();

    size_t total_blocks = BUF_BLOCKS * PASSES;
    double buf_sec = std::chrono::duration<double>(t3 - t2).count();
    double buf_ns  = (buf_sec * 1e9) / total_blocks;
    double buf_mbs = (total_blocks * 16.0) / (1e6 * buf_sec);

    printf("[In-Memory Buffer - Throughput]\n");
    printf("  Data      : %zu MB (%zu blocks)\n", (total_blocks * 16) / (1024 * 1024), total_blocks);
    printf("  Time      : %.3f s\n", buf_sec);
    printf("  Latency   : %.2f ns/block\n", buf_ns);
    printf("  Throughput: %.2f MB/s\n", buf_mbs);
    printf("  Sink byte : 0x%02x\n\n", out.back());

    // -------------------------------------------------------------------------
    // 5. BENCHMARK C: Key Expansion (Isolated)
    // Measures AES128 constructor (generate_round_keys) separately from block
    // encryption. Mutates the key every iteration and XORs a byte from the
    // final round key into 'sink' so the compiler cannot hoist or skip it.
    // -------------------------------------------------------------------------
    constexpr size_t KEY_ITERS = 2'000'000;
    uint8_t dyn_key[16] = {0};
    uint8_t sink = 0;

    auto tk0 = Clock::now();
    for (size_t i = 0; i < KEY_ITERS; ++i) {
        dyn_key[0] = static_cast<uint8_t>(i);
        dyn_key[1] = static_cast<uint8_t>(i >> 8);
        dyn_key[2] = static_cast<uint8_t>(i >> 16);
        AES_CORE_NEON temp(dyn_key);
        sink ^= temp.get_round_key(10)[0];
    }
    auto tk1 = Clock::now();

    double key_sec = std::chrono::duration<double>(tk1 - tk0).count();
    double key_ns  = (key_sec * 1e9) / KEY_ITERS;

    printf("[Key Expansion - Latency]\n");
    printf("  Keys      : %zu\n", KEY_ITERS);
    printf("  Time      : %.3f s\n", key_sec);
    printf("  Latency   : %.2f ns/key\n", key_ns);
    printf("  Sink byte : 0x%02x\n", sink);

    return 0;
}