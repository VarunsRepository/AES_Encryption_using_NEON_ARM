# AES-128 in ARM NEON
<img width="717" height="358" alt="image" src="https://github.com/user-attachments/assets/8ce1a395-4bdd-4bdf-9f02-202d45915472" />
<img width="667" height="355" alt="image" src="https://github.com/user-attachments/assets/3061b6a1-9f9a-40ed-8140-714e4c56f298" />

Hand-vectorised AES-128 using 128-bit NEON intrinsics, deliberately **without** hardware
crypto acceleration — no Armv8 Cryptography Extensions, just as the x86 original uses no
AES-NI. Every round transformation is built from table lookups, XORs, shifts and masks.
Port of [AES_Encryption](https://github.com/VarunsRepository/AES_Encryption) (AVX / SSE4.1).

## Build

Needs an **AArch64** target - `vqtbl1q_u8` does not exist on 32-bit ARM. On Raspberry Pi OS
with a 32-bit userspace the native `g++` targets AArch32 and the build fails, so use the
cross-compiler even on the Pi itself; `-static` because there are no 64-bit libraries to link
against. On a 64-bit userspace, plain `g++ -O3` works.

```sh
aarch64-linux-gnu-g++ -O3 -std=c++17 -static main.cpp AES_CORE_NEON.cpp -o aes_neon
```

## Verified byte-for-byte

| Key | Plaintext | Ciphertext | Source |
|---|---|---|---|
| `000102030405060708090a0b0c0d0e0f` | `00112233445566778899aabbccddeeff` | `69c4e0d86a7b0430d8cdb78070b4c55a` | FIPS-197 C.1 |
| `2b7e151628aed2a6abf7158809cf4f3c` | `3243f6a8885a308d313198a2e0370734` | `3925841d02dc09fbdc118597196a0b32` | FIPS-197 B |
| `0f1571c947d9e8590cb7add6af7f6798` | `0123456789abcdeffedcba9876543210` | `ff0b844a0853bf7c6934ab4364148fb9` | Stallings |

## Pending

- `SubBytes` goes through memory in a scalar loop — the slowest part. Fix: `vqtbl4q_u8` over
  four 64-byte chunks of the S-box.
- ARMv7 fallback incomplete -> mix_columns_neon calls vqtbl1q_u8 unguarded, so AArch32 (32-bit ARMv7 / 32-bit OS) builds are not supported by the NEON backend. All modern 64-bit ARMv8-A devices (iPhones, Android phones, Apple Silicon, and 64-bit Raspberry Pi OS) run AArch64 where NEON is mandatory and supported out of the box.
- No throughput benchmark against a scalar baseline yet.

| version | Date | Updates |
|---|---|---|
|**v0.1.0** | 2026-11-26 | key schedule and round-key generation. |
|**v1.0.0** | 2026-11-27 | full 10-round encryption, `MixColumns`, `ShiftRows`. |
|**v0.1.1** | 2026-11-28 | Modulartised the AES cypher into a class and helper header files. main_monolith.cpp: reference copy of the original single-file port; the maintained implementation is AES.h / AES_CORE_NEON.cpp. Added a bench harness to test the performance of the AES implementation |
