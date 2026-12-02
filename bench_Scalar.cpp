#include "AES_CORE_SCALAR.h"
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

using Clock = std::chrono::steady_clock;

static double elapsed_sec(Clock::time_point t0, Clock::time_point t1) {
    return std::chrono::duration<double>(t1 - t0).count();
}

int main(int argc, char* argv[]) {
    // Default: 64 MiB total data per encryption benchmark (override via CLI arg in MiB)
    size_t total_mib = 64;
    if (argc >= 2) {
        int parsed = std::stoi(argv[1]);
        if (parsed > 0) total_mib = static_cast<size_t>(parsed);
    }

    const uint8_t key[16] = {
        0x0f, 0x15, 0x71, 0xc9, 0x47, 0xd9, 0xe8, 0x59,
        0x0c, 0xb7, 0xad, 0xd6, 0xaf, 0x7f, 0x67, 0x98
    };
    const uint8_t pt[16] = {
        0x01, 0x23, 0x45, 0x67, 0x89, 0xab, 0xcd, 0xef,
        0xfe, 0xdc, 0xba, 0x98, 0x76, 0x54, 0x32, 0x10
    };
    const uint8_t expected_ct[16] = {
        0xff, 0x0b, 0x84, 0x4a, 0x08, 0x53, 0xbf, 0x7c,
        0x69, 0x34, 0xab, 0x43, 0x64, 0x14, 0x8f, 0xb9
    };

    AES_CORE_SCALAR aes(key);

    // 1. Correctness check
    uint8_t check_ct[16];
    aes.encrypt_block<false>(pt, check_ct);
    if (std::memcmp(check_ct, expected_ct, 16) != 0) {
        std::fprintf(stderr, "ERROR: Ciphertext mismatch! Aborting benchmark.\n");
        return 1;
    }

    std::printf("AES-128 Scalar Fast-Path Benchmark\n");
    std::printf("----------------------------------\n");
    std::printf("sizeof(AES_CORE_SCALAR) : %zu bytes\n", sizeof(AES_CORE_SCALAR));
    std::printf("Test vector check       : PASS\n");
    std::printf("Payload size            : %zu MiB (%zu blocks)\n\n",
                total_mib, (total_mib * 1024ULL * 1024ULL) / 16ULL);

    // Volatile sink prevents dead-code elimination
    volatile uint8_t sink = 0;

    // 2. Key Expansion benchmark
    constexpr size_t key_iters = 100000;
    uint8_t kbuf[16];
    std::memcpy(kbuf, key, 16);

    auto kt0 = Clock::now();
    for (size_t i = 0; i < key_iters; ++i) {
        kbuf[0] ^= static_cast<uint8_t>(i);
        AES_CORE_SCALAR tmp(kbuf);
        sink ^= tmp.get_round_key(10)[0];
    }
    auto kt1 = Clock::now();
    double key_sec = elapsed_sec(kt0, kt1);
    std::printf("[Key Expansion]  %zu schedules in %.4f s  |  %.1f ns/key\n",
                key_iters, key_sec, (key_sec * 1e9) / static_cast<double>(key_iters));

    // Warmup: wake up CPU frequency governor on the Pi
    uint8_t block[16];
    std::memcpy(block, pt, 16);
    for (size_t i = 0; i < 50000; ++i) {
        aes.encrypt_block<false>(block, block);
    }
    sink ^= block[0];

    // 3. Chained single-block latency benchmark
    const size_t total_bytes  = total_mib * 1024ULL * 1024ULL;
    const size_t total_blocks = total_bytes / 16ULL;
    std::memcpy(block, pt, 16);

    auto lt0 = Clock::now();
    for (size_t i = 0; i < total_blocks; ++i) {
        aes.encrypt_block<false>(block, block);
    }
    auto lt1 = Clock::now();
    sink ^= block[0];

    double lat_sec   = elapsed_sec(lt0, lt1);
    double lat_mbs   = (static_cast<double>(total_bytes) / 1e6) / lat_sec;
    double lat_nsblk = (lat_sec * 1e9) / static_cast<double>(total_blocks);
    std::printf("[Chained Block]  %.4f s  |  %7.2f MB/s  |  %6.1f ns/block\n",
                lat_sec, lat_mbs, lat_nsblk);

    // 4. Contiguous 1 MiB buffer throughput benchmark
    constexpr size_t buf_bytes  = 1024ULL * 1024ULL;
    constexpr size_t buf_blocks = buf_bytes / 16ULL;
    std::vector<uint8_t> in_buf(buf_bytes, 0x5A);
    std::vector<uint8_t> out_buf(buf_bytes, 0x00);

    auto bt0 = Clock::now();
    for (size_t pass = 0; pass < total_mib; ++pass) {
        for (size_t b = 0; b < buf_blocks; ++b) {
            aes.encrypt_block<false>(&in_buf[b * 16], &out_buf[b * 16]);
        }
        sink ^= out_buf[(pass * 17) & (buf_bytes - 1)];
    }
    auto bt1 = Clock::now();

    double buf_sec   = elapsed_sec(bt0, bt1);
    double buf_mbs   = (static_cast<double>(total_bytes) / 1e6) / buf_sec;
    double buf_nsblk = (buf_sec * 1e9) / static_cast<double>(total_blocks);
    std::printf("[1 MiB Buffer ]  %.4f s  |  %7.2f MB/s  |  %6.1f ns/block\n",
                buf_sec, buf_mbs, buf_nsblk);

    std::printf("\nChecksum sink: 0x%02X\n", static_cast<unsigned>(sink));
    return 0;
}