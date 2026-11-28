# AES-128 using ARMv8 NEON SIMD `v1.0.0`

A C++ implementation of AES-128 encryption vectorized with 128-bit ARM NEON intrinsics (`vld1q_u8`, `vqtbl1q_u8`, `veorq_u8`).

## Build & Run
- **Native 64-bit ARM:** `g++ -O3 AES_SIMD_using_NEON.cpp -o aes_simd_neon && ./aes_simd_neon`
- **32-bit Raspberry Pi OS (64-bit kernel):** `aarch64-linux-gnu-g++ -O3 -static AES_SIMD_using_NEON.cpp -o aes_simd_neon && ./aes_simd_neon`

## Version History

### v1.0.0 — 2026-11-28
- Implemented vectorized `MixColumns` using `vqtbl1q_u8` and `aes_xtime`.
- Fixed `std::string` round-key formatting bug.
- Full 10-round AES-128 encryption in 128-bit Q-registers.
- Verified bit-for-bit against the FIPS-197 / Stallings test vector :
   Plaintext     `01 23 45 67 89 ab cd ef fe dc ba 98 76 54 32 10`
   Key           `0f 15 71 c9 47 d9 e8 59 0c b7 ad d6 af 7f 67 98`
   Ciphertext -> `ff 0b 84 4a 08 53 bf 7c 69 34 ab 43 64 14 8f b9`
- Still Pending
     Vectorisation of SBOX substitutions using ARM intrinsics as that is the slowest part of the code in its present format.
     
### v1.2.0 — 2026-11-27  
- Implemented the Round key generation functions  

 
