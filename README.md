# AES-128 using ARMv8 NEON SIMD
A C++ implementation of AES-128 encryption vectorized with 128-bit ARM NEON intrinsics (`vld1q_u8`, `vqtbl1q_u8`, `veorq_u8`).
## Features
- Full 10-round AES-128 block encryption operating directly in 128-bit Q-registers.
- Verified bit-for-bit against the standard FIPS-197 / Stallings test vector (`39 25 84 1d 02 dc 09 fb dc 11 85 97 19 6a 0b 32`).
## Build & Run
- **Native 64-bit ARM:** `g++ -O3 AES_SIMD_using_NEON.cpp -o aes_simd_neon && ./aes_simd_neon`
- **32-bit Raspberry Pi OS (64-bit kernel):** `aarch64-linux-gnu-g++ -O3 -static AES_SIMD_using_NEON.cpp -o aes_simd_neon && ./aes_simd_neon`
## Requirements
AArch64-capable CPU with NEON support and GCC (`g++` or `g++-aarch64-linux-gnu`).
