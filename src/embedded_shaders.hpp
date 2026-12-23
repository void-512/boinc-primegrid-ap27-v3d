#pragma once

#include <array>
#include <cstdint>
#include <span>

namespace ap27_v3d::shaders {

// glslc -mfmt=c emits SPIR-V as 32-bit word initializers. Typed arrays provide
// the size and alignment required by VkShaderModuleCreateInfo::pCode.
inline constexpr uint32_t stage_0[] =
#include "stage_0.spv.inc"
;
inline constexpr uint32_t stage_1[] =
#include "stage_1.spv.inc"
;
inline constexpr uint32_t stage_2[] =
#include "stage_2.spv.inc"
;
inline constexpr uint32_t stage_3[] =
#include "stage_3.spv.inc"
;
inline constexpr uint32_t stage_4[] =
#include "stage_4.spv.inc"
;
inline constexpr uint32_t stage_5[] =
#include "stage_5.spv.inc"
;
inline constexpr uint32_t stage_6[] =
#include "stage_6.spv.inc"
;
inline constexpr uint32_t stage_7[] =
#include "stage_7.spv.inc"
;
inline constexpr uint32_t stage_8[] =
#include "stage_8.spv.inc"
;
inline constexpr uint32_t stage_9[] =
#include "stage_9.spv.inc"
;
inline constexpr uint32_t stage_10[] =
#include "stage_10.spv.inc"
;
inline constexpr uint32_t stage_11[] =
#include "stage_11.spv.inc"
;
inline constexpr uint32_t stage_12[] =
#include "stage_12.spv.inc"
;

inline constexpr std::array<std::span<const uint32_t>, 13> stages = {
    stage_0, stage_1, stage_2, stage_3, stage_4, stage_5, stage_6,
    stage_7, stage_8, stage_9, stage_10, stage_11, stage_12
};

} // namespace ap27_v3d::shaders
