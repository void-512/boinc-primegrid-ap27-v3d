#pragma once

#include <cstdint>

namespace ap27_v3d {

// Must match FIRST_STAGE_PRIMES, ALU_PRIMES, MID_A_STAGE_PRIMES, and MID_B_STAGE_PRIMES in tools/gen_sieve.py.
inline constexpr uint32_t FIRST_STAGE_PRIME_COUNT = 24;
inline constexpr uint32_t ALU_PRIME_COUNT = 7;
inline constexpr uint32_t MID_A_STAGE_PRIME_COUNT = 34;
inline constexpr uint32_t MID_B_STAGE_PRIME_COUNT = 56;
inline constexpr uint32_t ALU_PUSH_WORDS = 48; // 6 words for p=61 + 6*7 words for p=67..89.
inline constexpr uint32_t CANDIDATE_CAPACITY = 1'000'000;
inline constexpr uint32_t EARLY_RECORD_CAPACITY = 6'000'000;
inline constexpr uint32_t MID_A_RECORD_CAPACITY = 2'000'000;
inline constexpr uint32_t INTERMEDIATE_RECORD_CAPACITY = 1'000'000;
// Must match BULK_WORKGROUP_SIZE in shaders/tile.comp.
inline constexpr uint32_t BULK_WORKGROUP_SIZE = 192;
static_assert(EARLY_RECORD_CAPACITY <= 2u * 65535u * BULK_WORKGROUP_SIZE);
static_assert(MID_A_RECORD_CAPACITY <= 65535u * BULK_WORKGROUP_SIZE);
static_assert(INTERMEDIATE_RECORD_CAPACITY <= 65535u * BULK_WORKGROUP_SIZE);
static_assert(CANDIDATE_CAPACITY <= INTERMEDIATE_RECORD_CAPACITY);
// After middle sieve, final records use the head and compact hits use the tail.
inline constexpr uint32_t HIT_RECORD_OFFSET = EARLY_RECORD_CAPACITY - CANDIDATE_CAPACITY;
static_assert(EARLY_RECORD_CAPACITY >= INTERMEDIATE_RECORD_CAPACITY + CANDIDATE_CAPACITY);
inline constexpr uint64_t SECOND_SHIFT_RECORD_TAG = 1ULL << 48;

// Matches Parameters push constants in shaders/tile.comp (224 bytes <= 256-byte limit).
struct PushConstants {
    uint32_t sieve_stride_lo, sieve_stride_hi;
    uint32_t ap_step_lo, ap_step_hi;
    uint32_t first_shift, n59_count;
    uint32_t candidate_capacity, early_record_capacity;
    uint32_t alu_masks[ALU_PUSH_WORDS];
};
static_assert(sizeof(PushConstants) == (8 + ALU_PUSH_WORDS) * sizeof(uint32_t));

inline constexpr uint32_t INTERMEDIATE_RECORD_COUNT_WORD = 0;
inline constexpr uint32_t CANDIDATE_COUNT_WORD = 1;
inline constexpr uint32_t ERROR_FLAGS_WORD = 2;
inline constexpr uint32_t AP_HIT_COUNT_WORD = 3;
inline constexpr uint32_t SIEVE_DISPATCH_WORD = 4; // VkDispatchIndirectCommand, words 4-6.
inline constexpr uint32_t CHECK_DISPATCH_WORD = 8; // VkDispatchIndirectCommand, words 8-10.
inline constexpr uint32_t PRIME_COUNT_WORD = 11;
inline constexpr uint32_t FINAL_RECORD_COUNT_WORD = 12;
inline constexpr uint32_t MID_A_RECORD_COUNT_WORD = 13;
inline constexpr uint32_t EARLY_RECORD_COUNT_WORD = 14;
inline constexpr uint32_t AP2_COUNT_WORD = 15;
inline constexpr uint32_t MID_B_RECORD_COUNT_WORD = 16;

} // namespace ap27_v3d
