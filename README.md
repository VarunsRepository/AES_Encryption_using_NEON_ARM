# AES-128 in ARM NEON

Hand-vectorised AES-128 using 128-bit NEON intrinsics, deliberately **without** hardware
crypto acceleration - no Armv8 Cryptography Extensions, just as the x86 original uses no
AES-NI. Every round transformation is built from table lookups, XORs, shifts and masks.
Port of [AES_Encryption](https://github.com/VarunsRepository/AES_Encryption) (AVX / SSE4.1).

```sh
g++ -O3 AES_using_NEON.cpp -o aes_simd_neon                              # native AArch64
aarch64-linux-gnu-g++ -O3 -static AES_using_NEON.cpp -o aes_simd_neon    # cross from x86
```

Verified byte-for-byte against both FIPS-197 known-answer vectors (Appendix B and C.1) and
the Stallings worked example.

**Pending:** `SubBytes` still goes through memory in a scalar loop — the slowest part. Fix is
`vqtbl4q_u8` over four 64-byte chunks of the S-box. No throughput benchmark yet.

**v0.1.0** · 2026-11-26 - key schedule and round-key generation.
**v1.0.0** · 2026-11-27 - full 10-round encryption, `MixColumns`, `ShiftRows`, ARMv7 fallback.
