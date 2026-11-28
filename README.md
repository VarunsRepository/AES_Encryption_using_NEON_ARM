# AES-128 using ARMv8 NEON SIMD `v1.0.0`

A C++ implementation of AES-128 encryption vectorized with 128-bit ARM NEON intrinsics (`vld1q_u8`, `vqtbl1q_u8`, `veorq_u8`).

## Build & Run
- **Native 64-bit ARM:** `g++ -O3 AES_SIMD_using_NEON.cpp -o aes_simd_neon && ./aes_simd_neon`
- **32-bit Raspberry Pi OS (64-bit kernel):** `aarch64-linux-gnu-g++ -O3 -static AES_SIMD_using_NEON.cpp -o aes_simd_neon && ./aes_simd_neon`

## Version History

### v1.0.0 — 2026-11-28
- Full 10-round AES-128 encryption in 128-bit Q-registers.
- Verified bit-for-bit against the FIPS-197 / Stallings test vector :
   Plaintext 0123456789abcdeffedcba9876543210  Key 0f1571c947d9e8590cb7add6af7f6798 ->  Ciphertext ff0b844a0853bf7c6934ab4364148fb9

### v0.2.0 — 2026-11-27 *(example of an earlier release)*
- Implemented vectorized `MixColumns` using `vqtbl1q_u8` and `aes_xtime`.
- Fixed `std::string` round-key formatting bug.

### v0.1.0 — 2026-11-26 *(example of an initial release)*
- Initial scalar AES-128 reference implementation.
