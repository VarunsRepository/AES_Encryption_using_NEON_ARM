#include "AES_CORE_NEON.h"
#include <arm_neon.h>

// this enum is used to select the right mask for shuffling the bytes inside the state
enum class RotateBlock {
    None,
    LeftShiftForKeyExpansion,
    ShiftRowsForEncryption,
    RotateColumns_SecondVectorAlignMask,
    RotateColumns_ThirdVectorAlignMask,
    RotateColumns_FourthVectorAlignMask
};

//this is the shuffle mask used for various stages including key generation and encryption
static inline uint8x16_t getRotateMask(RotateBlock kind) {
    // Lane order 0 -> 15 (reversed from x86 _mm_set_epi8)
    static const uint8_t kLeftShift[16] = {
         1,  2,  3,  0,
         5,  6,  7,  4,
         9, 10, 11,  8,
        13, 14, 15, 12
    };
    static const uint8_t kShiftRows[16] = {
         0,  5, 10, 15,
         4,  9, 14,  3,
         8, 13,  2,  7,
        12,  1,  6, 11
    };
    static const uint8_t kRotCol3[16] = {
         2,  0,  0,  1,
         6,  4,  4,  5,
        10,  8,  8,  9,
        14, 12, 12, 13
    };
    static const uint8_t kRotCol4[16] = {
         3,  3,  1,  2,
         7,  7,  5,  6,
        11, 11,  9, 10,
        15, 15, 13, 14
    };
    static const uint8_t kIdentity[16] = {
         0,  1,  2,  3,
         4,  5,  6,  7,
         8,  9, 10, 11,
        12, 13, 14, 15
    };

    switch (kind) {
        case RotateBlock::LeftShiftForKeyExpansion:
        case RotateBlock::RotateColumns_SecondVectorAlignMask:
            return vld1q_u8(kLeftShift);
        case RotateBlock::ShiftRowsForEncryption:
            return vld1q_u8(kShiftRows);
        case RotateBlock::RotateColumns_ThirdVectorAlignMask:
            return vld1q_u8(kRotCol3);
        case RotateBlock::RotateColumns_FourthVectorAlignMask:
            return vld1q_u8(kRotCol4);
        case RotateBlock::None:
        default:
            return vld1q_u8(kIdentity);
    }
}

// function to shuffle bytes inside a register similar to how we did in x86's _mm_shuffle_epi8 instrinsic
static inline uint8x16_t shiftBytesInsideBlock(uint8x16_t block, RotateBlock mode) {
    uint8x16_t mask = getRotateMask(mode);

// When ARM designed 64-bit ARMv8-A (aarch64),
 //they made NEON (Advanced SIMD) mandatory in the base spec. 
 //Every standard 64-bit ARM CPU—Raspberry Pi, Apple Silicon
#if defined(__aarch64__)                 // checking if the architecture supports ARMV8
    return vqtbl1q_u8(block, mask);     // 64-bit ARMv8: single instruction, exact 1:1 match for _mm_shuffle_epi8
#else
    // 32-bit ARMv7: split into two 64-bit lookups. for older architectures we need a fallback mechanism 
    uint8x8x2_t tbl = { vget_low_u8(block), vget_high_u8(block) };
    uint8x8_t lo = vtbl2_u8(tbl, vget_low_u8(mask));     // shuffling the lower 8 byte word
    uint8x8_t hi = vtbl2_u8(tbl, vget_high_u8(mask));    // shuffling the higher 8 byte word
    return vcombine_u8(lo, hi);                         // recombining the lower and upper words
#endif
}

static inline uint8x16_t expand_one_round_neon(uint8x16_t prev_key, uint8_t rcon) {
    const uint8x16_t zero = vdupq_n_u8(0);

    // 1. Prefix-XOR: [w0, w0^w1, w0^w1^w2, w0^w1^w2^w3]
    uint8x16_t k = veorq_u8(prev_key, vextq_u8(zero, prev_key, 12));
    k = veorq_u8(k, vextq_u8(zero, k, 8));

    // 2. RotWord inside the register using your shuffle mask
    uint8x16_t rotated = shiftBytesInsideBlock(prev_key, RotateBlock::LeftShiftForKeyExpansion);

    // 3. SubWord + Rcon on the rotated w3 (lanes 12..15)
    uint8_t b0 = AES_CORE_NEON::SBOX[vgetq_lane_u8(rotated, 12)] ^ rcon;
    uint8_t b1 = AES_CORE_NEON::SBOX[vgetq_lane_u8(rotated, 13)];
    uint8_t b2 = AES_CORE_NEON::SBOX[vgetq_lane_u8(rotated, 14)];
    uint8_t b3 = AES_CORE_NEON::SBOX[vgetq_lane_u8(rotated, 15)];

    // 4. Broadcast g(w3) to all 4 words and XOR once
    uint32_t g_w3 = (uint32_t)b0 | ((uint32_t)b1 << 8) | ((uint32_t)b2 << 16) | ((uint32_t)b3 << 24);
    uint8x16_t g_vec = vreinterpretq_u8_u32(vdupq_n_u32(g_w3));

    return veorq_u8(k, g_vec);
}

static inline uint8x16_t sub_bytes_neon(uint8x16_t state) {
    // we have to get the bytes back from the state in order to substitute them from the S-Box
    // this sounds like anti-SIMD approach but we need this for individual byte substitutions

    uint8_t buf[16]; // array to pull and store the bytes from AES state into.
    vst1q_u8(buf, state); // this NEON SIMD intrinsic avtually does the Storing 
    //v - Vector 
    //st - Store i.e. data goes from Registers -> RAM (in this case the buf)
    //1  - 1 means the contents from the input will go as one straight continous location into RAM  
    //     here we will store the contents of the register Q straight away into the array as Q0 then Q1 then Q3.. and so on
    //     for context we have 2, 3, and 4 when we want to interleave 2, 3, or 4 separate registers together into RAM(array)
    //     in that case we would fill the RAM with Q0, R0, S0, then Q1, R1, S1 and so on
    
    //q - q register or 128 bits of total length 
    // u8 - unsigned int of 8 bits(the smallest size) 

    for (int i = 0; i < 16; ++i) {
        buf[i] = AES_CORE_NEON::SBOX[buf[i]];  // good old fashioned for loop for substitution
    }
    return vld1q_u8(buf); // this intrinsic will repack the 16 bytes and load then back into the Q register 
}

// function to multiply by 2 in Glois feilds
static inline uint8x16_t aes_xtime(uint8x16_t state) {
    
    uint8x16_t shifted   = vshlq_n_u8(state, 1);
    // v - vector 
    // shl - shift left
    // q - single register q
    // n - number of bits for the operation, in this case its 1 for left shifting by 1 bit
    //  for context NEON also has vshlq_u8(state, shift vector) -  this will be used when you need to shift the different individual lanes by differnt values 
    //   for example you might want to shift lane 1 by 1 bit by but lane 2 by 4 bits 
    // u8 - unsigned int 8 which is the shortest byte

    int8x16_t  as_signed = vreinterpretq_s8_u8(state);
    // vreinterpretq_s8_u8
    // v - vector
    // reinterpret - something to do with casting or reinterpreting, can't be too good as reintyerpret cast was bad(as told in C++ 101)
    // q - single register q
    // s8 - signed 8 bit   
    // u8 - unsigned 8 bit
    //  the u8 and s8 are the parameters for reinterpret instrinsic i.e. change to  signed 8 bit from unsigned 8bit 
    
    // we used Signed Right shifts when we need to propogate the MSB throughout the Lane
    //      this way, if the MSB was one, then the whole lane will become 0xFF (all 1s) after 7 shifts
    //      useful to create masks that are based on the condition of what the MSB might have been 
    
    uint8x16_t mask = vreinterpretq_u8_s8( // retintepret to unsigned 8-bit integer from signed 8-bit integer
                        vshrq_n_s8(as_signed, 7) // shift right by 7 bits, since the input is a signed number, 
                                                 // if the MSB from the input has a 1 at its MSB, 
                                                 // it would be propogated throughout the lane 
                    );
    
    
    return veorq_u8(shifted, vandq_u8(mask, vdupq_n_u8(0x1b)));
    // finally we got XOR operation in AEM architecture. lets decypher the intrinsic
    // v - vector
    // EOR - Exclusive-OR or simply XOR(after all, why should ARM copy x86's namming?)
    // q - q register, 128 bit 
    // u8 - unsigned int 8 kinda pointless here as XOR will still be XOR. so the 
    //      suffix only exists to keep the C++ type-checker happy.            
}

static inline uint8x16_t mix_columns_neon(uint8x16_t s) {
    // Rotate each 4-byte column by 1, 2, and 3 bytes.
    // so these are just rotation masks that tell the CPU which source byte to pull into each output lane
    static const uint8_t kRot1[16] = { 1,2,3,0,  5,6,7,4,  9,10,11,8,  13,14,15,12 };
    static const uint8_t kRot2[16] = { 2,3,0,1,  6,7,4,5, 10,11, 8,9,  14,15,12,13 };
    static const uint8_t kRot3[16] = { 3,0,1,2,  7,4,5,6, 11, 8, 9,10, 15,12,13,14 };

    // we use the above rotation masks align the inputs so as 
    // they're ready for the matrix multiplication
    // which is depiceted in the equation below 
    uint8x16_t s1 = vqtbl1q_u8(s, vld1q_u8(kRot1));
    uint8x16_t s2 = vqtbl1q_u8(s, vld1q_u8(kRot2));
    uint8x16_t s3 = vqtbl1q_u8(s, vld1q_u8(kRot3));

    // 2*(s0 ^ s1) ^ s1 ^ s2 ^ s3  ==  2*s0 ^ 3*s1 ^ s2 ^ s3
    uint8x16_t x = aes_xtime(veorq_u8(s, s1));
    
    return veorq_u8(veorq_u8(x, s1), veorq_u8(s2, s3));
    // this is just matrix multiplication expresseed in XOR operation 
}

// --- AES_CORE_NEON Class Method Implementations ---

AES_CORE_NEON::AES_CORE_NEON(const uint8_t key[16]) {
    generate_round_keys(key);
}

void AES_CORE_NEON::generate_round_keys(const uint8_t key[16]) {
    uint8x16_t rk = vld1q_u8(key);
    vst1q_u8(round_keys[0], rk);
    for (int r = 0; r < 10; ++r) {
        rk = expand_one_round_neon(rk, RCON[r]);
        vst1q_u8(round_keys[r + 1], rk);
    }
}

void AES_CORE_NEON::encrypt_block(const uint8_t plaintext[16], uint8_t ciphertext[16]) const {
    uint8x16_t state = vld1q_u8(plaintext);

    // Initial round
    state = veorq_u8(state, vld1q_u8(round_keys[0]));

    // Rounds 1 to 9
    for (int r = 1; r <= 9; ++r) {
        state = sub_bytes_neon(state);
        state = shiftBytesInsideBlock(state, RotateBlock::ShiftRowsForEncryption);
        state = mix_columns_neon(state);
        state = veorq_u8(state, vld1q_u8(round_keys[r]));
    }

    // Final round (no MixColumns)
    state = sub_bytes_neon(state);
    state = shiftBytesInsideBlock(state, RotateBlock::ShiftRowsForEncryption);
    state = veorq_u8(state, vld1q_u8(round_keys[10]));

    vst1q_u8(ciphertext, state);
}

const uint8_t* AES_CORE_NEON::get_round_key(int round) const {
    return round_keys[round];
}