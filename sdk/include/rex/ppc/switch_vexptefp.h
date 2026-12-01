#pragma once

#include <cmath>
#include <cstdint>

#include <simde/x86/sse.h>
#if defined(__aarch64__)
#include <arm_neon.h>
#endif

namespace rex::ppc {

#if defined(__SWITCH__)

// Xbox 360 VMX vexptefp128 semantics on Switch without modifying renut_pch.h:
// - x < -126.0f (including -inf and x <= -127.0f): +0.0f
//   ReXGlue's inline emitter computes floor(x), exp_bits = (int(n) + 127) << 23,
//   producing NaN for x == -inf and -inf/negative floats for x <= -127.5f.
// - x >= 128.0f (including +inf): +inf
// - NaN: quiet NaN preserved
// - [-126.0f, 128.0f): identical degree-5 Horner polynomial and 2^n scaling.
[[gnu::always_inline]] static inline simde__m128 RexVexptefp360(simde__m128 in) noexcept {
#if defined(__aarch64__)
  const float32x4_t v = simde__m128_to_neon_f32(in);
  const uint32x4_t under = vcltq_f32(v, vdupq_n_f32(-126.0f));
  const uint32x4_t over = vcgeq_f32(v, vdupq_n_f32(128.0f));
  const uint32x4_t nan = vmvnq_u32(vceqq_f32(v, v));
  const uint32x4_t bad = vorrq_u32(vorrq_u32(under, over), nan);
  const float32x4_t safe_x = vbslq_f32(bad, vdupq_n_f32(0.0f), v);
  const float32x4_t n = vrndmq_f32(safe_x);
  const float32x4_t f = vsubq_f32(safe_x, n);
  float32x4_t p = vdupq_n_f32(1.8775767e-3f);
  p = vfmaq_f32(vdupq_n_f32(8.9893397e-3f), p, f);
  p = vfmaq_f32(vdupq_n_f32(5.5826318e-2f), p, f);
  p = vfmaq_f32(vdupq_n_f32(2.4015361e-1f), p, f);
  p = vfmaq_f32(vdupq_n_f32(6.9315308e-1f), p, f);
  p = vfmaq_f32(vdupq_n_f32(1.0f), p, f);
  const int32x4_t exp_i = vshlq_n_s32(vaddq_s32(vcvtq_s32_f32(n), vdupq_n_s32(127)), 23);
  float32x4_t r = vmulq_f32(p, vreinterpretq_f32_s32(exp_i));
  r = vbslq_f32(under, vdupq_n_f32(0.0f), r);
  r = vbslq_f32(over, vdupq_n_f32(__builtin_inff()), r);
  const uint32x4_t qnan = vorrq_u32(vreinterpretq_u32_f32(v), vdupq_n_u32(0x00400000u));
  r = vbslq_f32(nan, vreinterpretq_f32_u32(qnan), r);
  return simde__m128_from_neon_f32(r);
#else
  return in;
#endif
}

// Prevent tiny negative rounding overshoot (-eps from 1.0 - x^2 in single/FMA) before sqrt.
[[gnu::always_inline]] static inline double ClampSqrtNearZero(double x) noexcept {
  return (x < 0.0 && x >= -1e-3) ? 0.0 : x;
}

// Clear NaN/Inf IEEE float32 bits when persisting recursive DSP/compressor state.
[[gnu::always_inline]] static inline uint32_t SanitizeFloatBitsZero(uint32_t u) noexcept {
  return ((u & 0x7F800000u) == 0x7F800000u) ? 0u : u;
}

// Clear non-finite double accumulators/samples to 0.0 when persisting or feeding DSP state.
[[gnu::always_inline]] static inline double SanitizeDoubleZero(double d) noexcept {
  return std::isfinite(d) ? d : 0.0;
}

// Scrub non-finite lanes from a SIMD float4 register to 0.0f.
[[gnu::always_inline]] static inline simde__m128 SanitizeVecZero(simde__m128 in) noexcept {
#if defined(__aarch64__)
  const float32x4_t v = simde__m128_to_neon_f32(in);
  const uint32x4_t abs_bits = vandq_u32(vreinterpretq_u32_f32(v), vdupq_n_u32(0x7FFFFFFFu));
  const uint32x4_t nonfin = vcgeq_u32(abs_bits, vdupq_n_u32(0x7F800000u));
  return simde__m128_from_neon_f32(vbslq_f32(nonfin, vdupq_n_f32(0.0f), v));
#else
  return in;
#endif
}

#endif  // __SWITCH__

}  // namespace rex::ppc
