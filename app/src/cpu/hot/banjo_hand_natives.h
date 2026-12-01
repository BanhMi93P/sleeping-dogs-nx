// banjo-nx - hand-written native versions of hot guest functions (CPU
// enhancements banjo_hand_*).
//
// The localized copies of tools/localize_native.py keep a function's own
// statements; these replace the statements: the XDK C runtime's memcpy and
// memset and Direct3D's two shader float-constant writers, written from what
// the routines do. They are sa2-nx's natives (app/src/cpu/hot/n_nbref_7F05C0.h,
// n_nbref_7EFEA0.h, n_d3d_constants.h, GPL-3.0; the memcpy came there from
// masseffect-nx's n_nbref_AC4AF0.h): tools/crt_signatures.py of sa2-nx finds
// the same three C runtime routines in Banjo's image (unique matches), and the
// two constant writers are the same instructions with the same two offsets.
// Banjo's own additions are the two writers of Direct3D's state flush
// (namespace flush below). What is different here is how they are used and
// checked:
//
//   * Each is a template on the store policy of banjo_hot_common.h, so the
//   guard's logged form records what it is
//     about to write like any generated copy (no hand-written list of written
//     ranges).
//   * tools/localize_native.py puts them IN FRONT of the generated copy of the
//   same function wherever that copy is
//     used: as a hook of its own, and inside every other function's copy that
//     contains it (app/src/cpu/hot/hand.txt). Inside a caller's copy the call
//     is inlined: no hook, no hand-over of every register (on the Switch that
//     hand-over is what made copies with real calls slower than their
//     originals).
//   * A native returns false to DECLINE a call it does not cover (nothing
//   written yet): the generated copy of the
//     original then runs, in the same place.
//   * The registers the original leaves behind as scratch (hand.txt gives them
//   per function; tools/localize_native.py
//     takes them from the original's own statements) are NOT reproduced: the
//     natives write no register. Those registers are left out of the guard's
//     register compare for every hook whose copy contains the native. Sound
//     because they are caller-saved scratch of assembly routines and of a
//     callee the callers reach through the normal calling convention: a caller
//     that read one after the call would get a different value, would act on
//     it, and the guard would see that in everything else it compares.
//
// ARM (the A57 is where this has to pay, and sa2-nx's first native Direct3D
// layer lost there for reasons no PC run showed: docs/api-renderer.md of
// sa2-nx, section 6): nothing here is per thread (no thread_local: a function
// call on the Switch), nothing copies a context, no loop keeps a count where a
// store could alias it, nothing is byte-swapped word by word (the copies are
// guest order to guest order), and sizes up to 128 bytes (memcpy; 64 for
// memset) are moved with overlapping 16/8/4/2-byte loads and stores without a
// call into the C library. In a PC run of title, menus, intro and gameplay 62 %
// of the 21.9 million memcpy calls were under 64 bytes and 21 % were 64 to 127;
// 46 % of the memsets were 4 to 7 bytes; 98 % of the 26 million constant
// uploads were 1 to 7 vectors.
//
// Guest function addresses may be named in this folder only
// (tools/direct_calls.py and tools/localize_native.py read every other source's
// addresses as hooked functions; these four are hooked, by
// app/src/cpu/hot/localized.txt).
#pragma once

#include <cmath>
#include <cstdint>
#include <cstring>

#include <rex/ppc/context.h>

#if defined(__aarch64__)
#include <arm_neon.h>
#endif

#include "cpu/banjo_hot_common.h"
// blur-nx (2026-11-12; port 96): the natives' fmadds / fnmsubs take the
// generated code's form (tools/fma_single.py writes it into the pch; a file
// without the pch gets the same definition here).
#ifndef REX_FMADDS
#include <rex/ppc/fma_single.h>
#define REX_FMADDS(a, b, c) rex::ppc::FmaddsSingle((a), (b), (c))
#endif
#include <rex/ppc/diet_ops.h> // katamari-nx: rex::ppc::SingleToDoublePure

// katamari-nx: the in-run A/B's target in its off half
// (renut_engine/gpu/banjo_renut_tuning.cpp).
#include <atomic>
namespace banjo::renut_gpu {
extern std::atomic<int> g_ab_off;
} // namespace banjo::renut_gpu

namespace banjo::hand {

// The natives' own keys (banjo_hot_guest.cpp), each read once: 0 not read yet,
// 1 off, 2 on. katamari-nx: kMatCopy / kMatMul / kMatTranslation are Beautiful
// Katamari's (the end of this file); kMemset serves its C runtime memset too.
// N&B's other natives stay for reference: hand.txt does not list them here, so
// they never compile.
enum : uint32_t {
  kMemcpy = 0,
  kMemset = 1,
  kConstants = 2,
  kFlush = 3,
  kAudioFilter = 4,
  kXAudioMix = 5,
  kExp = 6,
  kSdSkin = 7,
  kSdFogLut = 8,
  kSdTileCull = 9,
  kSdCull = 10,
  kSdHizRast = 11,
  kSdAudioLap = 12,
  kSdAudioPitch = 13,
  kSdAudioHuff = 14,
  kSdXform = 15,
  kSdQuat40 = 16,
  kSdFrustumLod = 17,
  kSdAudioImdct = 18,
  kSdLzDecomp = 19,
  kNatives = 20
};
extern uint8_t g_state[kNatives];
uint8_t Init(uint32_t which);
[[gnu::always_inline]] inline bool On(uint32_t which) {
  const uint8_t state = g_state[which];
  if (state == 2) [[likely]]
    return true;
  return state == 0 && Init(which) == 2;
}

namespace detail {

// 16 bytes through a register (any alignment; one NEON load or store on the
// A57).
struct B16 {
  uint8_t b[16];
};
[[gnu::always_inline]] inline B16 L16(const uint8_t *p) {
  B16 v;
  std::memcpy(v.b, p, 16);
  return v;
}
[[gnu::always_inline]] inline void S16(uint8_t *p, const B16 &v) {
  std::memcpy(p, v.b, 16);
}

// 1 <= n <= 64; all loads before all stores (memmove semantics for dst <= src
// overlap).
[[gnu::always_inline]] inline void CopySmall(uint8_t *d, const uint8_t *s,
                                             uint32_t n) {
  if (n >= 16) {
    if (n > 32) {
      const B16 a = L16(s), b = L16(s + 16), c = L16(s + n - 32),
                e = L16(s + n - 16);
      S16(d, a);
      S16(d + 16, b);
      S16(d + n - 32, c);
      S16(d + n - 16, e);
    } else {
      const B16 a = L16(s), e = L16(s + n - 16);
      S16(d, a);
      S16(d + n - 16, e);
    }
  } else if (n >= 8) {
    uint64_t a, e;
    std::memcpy(&a, s, 8);
    std::memcpy(&e, s + n - 8, 8);
    std::memcpy(d, &a, 8);
    std::memcpy(d + n - 8, &e, 8);
  } else if (n >= 4) {
    uint32_t a, e;
    std::memcpy(&a, s, 4);
    std::memcpy(&e, s + n - 4, 4);
    std::memcpy(d, &a, 4);
    std::memcpy(d + n - 4, &e, 4);
  } else if (n >= 2) {
    uint16_t a, e;
    std::memcpy(&a, s, 2);
    std::memcpy(&e, s + n - 2, 2);
    std::memcpy(d, &a, 2);
    std::memcpy(d + n - 2, &e, 2);
  } else {
    *d = *s;
  }
}

// 64 < n <= 128; all loads before all stores. (Banjo's calls: a fifth are 64 to
// 127 bytes.)
[[gnu::always_inline]] inline void CopyMedium(uint8_t *d, const uint8_t *s,
                                              uint32_t n) {
  const B16 a = L16(s), b = L16(s + 16), c = L16(s + 32), e = L16(s + 48);
  const B16 f = L16(s + n - 64), g = L16(s + n - 48), h = L16(s + n - 32),
            i = L16(s + n - 16);
  S16(d, a);
  S16(d + 16, b);
  S16(d + 32, c);
  S16(d + 48, e);
  S16(d + n - 64, f);
  S16(d + n - 48, g);
  S16(d + n - 32, h);
  S16(d + n - 16, i);
}

// 1 <= n <= 64, every byte = v.
[[gnu::always_inline]] inline void FillSmall(uint8_t *d, uint8_t v,
                                             uint32_t n) {
  if (n >= 16) {
    B16 x;
    std::memset(x.b, v, 16);
    S16(d, x);
    S16(d + n - 16, x);
    if (n > 32) {
      S16(d + 16, x);
      S16(d + n - 32, x);
    }
  } else {
    const uint64_t x = uint64_t(v) * 0x0101010101010101ull;
    if (n >= 8) {
      std::memcpy(d, &x, 8);
      std::memcpy(d + n - 8, &x, 8);
    } else if (n >= 4) {
      std::memcpy(d, &x, 4);
      std::memcpy(d + n - 4, &x, 4);
    } else if (n >= 2) {
      std::memcpy(d, &x, 2);
      std::memcpy(d + n - 2, &x, 2);
    } else {
      *d = v;
    }
  }
}

// [a, a + n) is one stretch of host memory: it does not wrap around 4 GB and
// (on hosts with the physical-view offset) does not cross its boundary. n >= 1.
[[gnu::always_inline]] inline bool Straight(uint32_t a, uint32_t n) {
  if (uint64_t(a) + n > 0x100000000ull)
    return false;
  return ::banjo::hot::PhysOff(a) == ::banjo::hot::PhysOff(a + n - 1u);
}

// sasrt-nx (2026-11-11, port 74; its idea 57, sasrt-nx's of 2026-11-08): the
// four stvewx of one vector at e0, e0 + 4, e0 + 8, e0 + 12 (e0 4-aligned),
// merged by tools/localize_native.py (merge_vector_stores): word j of [e0, e0 +
// 16) gets the vector's lane 3 - (((e0 >> 2) + j) & 3) (the generated code's
// lane-by-address form); with the host's lane order that is the vector rotated
// by (e0 >> 2) & 3 lanes, then one byte-swapped 16-byte store, and the four
// card marks of the four stores (REX_CARD as this header is read: before
// banjo_hot_prelude.h's card runs, so they mark at once). false: the logged
// form's run is over (nothing written).
template <class S>
[[gnu::always_inline]] inline bool
StoreWordsOfVector(uint8_t *base, S &s, uint32_t e0, const PPCVRegister &v) {
  if (!s.Note(e0, 16u))
    return false;
  simde__m128i h = simde_mm_load_si128((const simde__m128i *)v.u8);
  switch ((e0 >> 2) & 3u) {
  case 1:
    h = simde_mm_shuffle_epi32(h, 0x93); // lanes (3, 0, 1, 2)
    break;
  case 2:
    h = simde_mm_shuffle_epi32(h, 0x4E); // lanes (2, 3, 0, 1)
    break;
  case 3:
    h = simde_mm_shuffle_epi32(h, 0x39); // lanes (1, 2, 3, 0)
    break;
  default:
    break;
  }
  simde_mm_storeu_si128((simde__m128i *)REX_RAW_ADDR(e0), REX_BSWAP128(h));
  REX_CARD(e0);
  REX_CARD(e0 + 4u);
  REX_CARD(e0 + 8u);
  REX_CARD(e0 + 12u);
  return true;
}

} // namespace detail

// sub_82C111C0 - XDK C runtime memcpy: r3 = dst, r4 = src, r5 = n (its 32-bit
// part); returns r3 as it came.
//
// The original stores r3 at -8(r1) first (a real store: it reloads r3 from
// there at every return), then copies FORWARD: a byte head up to 8-byte dst
// alignment, then 128-byte blocks / doublewords / words / bytes chosen by the
// alignment of src; dcbt / dcbtst are hints. Facts used:
//   * every size and address is the 32-bit part (cmplw, rlwinm, ea = u32 +
//   u32);
//   * no loop reads past src + n or writes past dst + n;
//   * within each unit all loads precede its stores and units run upward: for
//   dst <= src the result is memmove's,
//     for ranges that do not overlap a plain copy. For dst > src with dst - src
//     < n the forward copy smears bytes it already copied: DECLINED;
//   * n == 0 copies nothing (the save of r3 still happens).
// Also declined: ranges that wrap around 4 GB, and a destination that covers
// the save slot (the original would then return what was copied over it).
// Scratch the original leaves and this does not reproduce (hand.txt): r0,
// r4-r12.
namespace n_nbref_C111C0 {

template <class S>
[[gnu::always_inline]] inline bool
Native(PPCContext &__restrict ctx, uint8_t *base, [[maybe_unused]] S &s) {
  if (!On(kMemcpy)) [[unlikely]]
    return false;
  const uint32_t dst = ctx.r3.u32, src = ctx.r4.u32, n = ctx.r5.u32,
                 slot = ctx.r1.u32 - 8u;
  s.Hand(kMemcpy, n);
  if (n) {
    if (uint32_t(dst - src - 1u) < n - 1u) [[unlikely]]
      return false; // dst > src, dst - src < n
    if (!detail::Straight(dst, n) || !detail::Straight(src, n)) [[unlikely]]
      return false;
    if (uint64_t(uint32_t(slot + 7u - dst)) < uint64_t(n) + 7u) [[unlikely]]
      return false; // dst covers the slot
  }
  if (!s.Note(slot, 8)) [[unlikely]]
    return true;
  const uint64_t saved = __builtin_bswap64(ctx.r3.u64);
  std::memcpy(::banjo::hot::Raw(base, slot), &saved, 8);
  if (n == 0)
    return true;
  if (!s.Note(dst, n)) [[unlikely]]
    return true;
  ::banjo::hot::Card(base, dst, n);
  uint8_t *d = ::banjo::hot::Raw(base, dst);
  const uint8_t *p = ::banjo::hot::Raw(base, src);
  if (n <= 64) {
    detail::CopySmall(d, p, n);
  } else if (n <= 128) {
    detail::CopyMedium(d, p, n);
  } else if (uint32_t(src - dst) < n) {
    std::memmove(
        d, p,
        n); // dst < src (or equal), overlapping: the forward copy is memmove
  } else {
    std::memcpy(d, p, n);
  }
  return true;
}

} // namespace n_nbref_C111C0

// Sleeping Dogs XDK memcpy (no -8(r1) save of r3): r3 = dst, r4 = src, r5 = n;
// returns r3 unchanged. Declines dst > src overlapping forward copy,
// wraparound, or non-32-bit upper bits in r5 (64-bit ctr).
namespace n_sd_memcpy_small {

template <class S>
[[gnu::always_inline]] inline bool
Native(PPCContext &__restrict ctx, uint8_t *base, [[maybe_unused]] S &s) {
  if (!On(kMemcpy)) [[unlikely]]
    return false;
  if (ctx.r5.u64 >> 32) [[unlikely]]
    return false;
  const uint32_t dst = ctx.r3.u32, src = ctx.r4.u32, n = ctx.r5.u32;
  s.Hand(kMemcpy, n);
  if (n == 0)
    return true;
  if (uint32_t(dst - src - 1u) < n - 1u) [[unlikely]]
    return false; // dst > src, dst - src < n
  if (!detail::Straight(dst, n) || !detail::Straight(src, n)) [[unlikely]]
    return false;
  if (!s.Note(dst, n)) [[unlikely]]
    return true;
  ::banjo::hot::Card(base, dst, n);
  uint8_t *d = ::banjo::hot::Raw(base, dst);
  const uint8_t *p = ::banjo::hot::Raw(base, src);
  if (n <= 64) {
    detail::CopySmall(d, p, n);
  } else if (n <= 128) {
    detail::CopyMedium(d, p, n);
  } else if (uint32_t(src - dst) < n) {
    std::memmove(d, p, n);
  } else {
    std::memcpy(d, p, n);
  }
  return true;
}

} // namespace n_sd_memcpy_small

// Sleeping Dogs XDK double exp(double): f1 = exp(f1), using the exact
// overflow/underflow bounds from 0x82F58780.
namespace n_sd_exp {

template <class S>
[[gnu::always_inline]] inline bool
Native(PPCContext &__restrict ctx, uint8_t *base, [[maybe_unused]] S &s) {
  (void)base;
  if (!On(kExp)) [[unlikely]]
    return false;
  const double x = ctx.f1.f64;
  if (std::isnan(x)) [[unlikely]]
    return false;
  s.Hand(kExp, 1);
  ctx.fpscr.disableFlushMode();
  ctx.f1.f64 = (x >= 709.782712893385)    ? INFINITY
               : (x <= -708.396418532265) ? 0.0
                                          : std::exp(x);
  return true;
}

} // namespace n_sd_exp

// sub_82C116F0 - XDK C runtime memset: r3 = dst, r4 = value (its low byte), r5
// = n; r3 is not written.
//
// The original (ori r6,r3,0; ctr = n + 1): single bytes until r6 is 4-aligned
// or n is used up, the low byte of r4 replicated into a word, 16-byte blocks of
// four stw, up to three stw, up to three stb. Every store writes that byte,
// each byte of [dst, dst + n) exactly once, nothing outside, and nothing is
// read. Facts used:
//   * ctr = r5 + 1 is 64-bit: with anything in the upper half of r5 the head
//   loop could run past n: DECLINED;
//   * ranges that wrap around 4 GB are declined.
// Scratch not reproduced (hand.txt): r0, r4, r5, r6.
namespace n_nbref_C116F0 {

template <class S>
[[gnu::always_inline]] inline bool
Native(PPCContext &__restrict ctx, uint8_t *base, [[maybe_unused]] S &s) {
  if (!On(kMemset)) [[unlikely]]
    return false;
  if (ctx.r5.u64 >> 32) [[unlikely]]
    return false;
  const uint32_t dst = ctx.r3.u32, n = ctx.r5.u32;
  s.Hand(kMemset, n);
  if (n == 0)
    return true;
  if (!detail::Straight(dst, n)) [[unlikely]]
    return false;
  if (!s.Note(dst, n)) [[unlikely]]
    return true;
  ::banjo::hot::Card(base, dst, n);
  uint8_t *d = ::banjo::hot::Raw(base, dst);
  if (n <= 64) {
    detail::FillSmall(d, ctx.r4.u8, n);
  } else {
    std::memset(d, int(ctx.r4.u8), n);
  }
  return true;
}

} // namespace n_nbref_C116F0

// Direct3D's two shader float-constant writers (called for every constant
// upload of every draw):
//   sub_821FE108: r3 = device, r4 = first constant, r5 = source (any
//   alignment), r6 = count of 16-byte vectors,
//                 r7 = 64-bit dirty bits. Destination ((r3 + (r4 + 120) * 16) &
//                 ~15) + 16 k; dirty mask at r3 + 0.
//   sub_821FE230: the same with (r4 + 376) and the dirty mask at r3 + 8.
// The originals copy four vectors per iteration, then one per iteration: lvlx +
// lvrx + vor is an unaligned 16-byte load (lvrx at an aligned address loads
// nothing), stvx128 an aligned store, dcbt are hints; then ld / or r7 / std on
// the dirty mask. Facts used:
//   * every address is the 32-bit part. The counters here are 32-bit compares
//   (addic. / cmplwi), but r9 = r6 is
//     decremented as 64 bits: a count with anything in its upper half is
//     DECLINED;
//   * the four-at-a-time loop loads its four vectors before it stores them:
//   ranges that overlap are DECLINED, as are
//     ranges that wrap around 4 GB;
//   * the dirty mask is read after the copy, in the same order here;
//   * the base game's originals saved r31 at -8(r1) first (eight zero bytes,
//   the local r31); title update 3's
//     compile of them saves nothing (count loop on ctr, r8 for the third
//     offset), so nothing is written there.
// Scratch not reproduced (hand.txt): r4, r5, r6, r8-r11, v0, v10-v13.
namespace constants {

template <class S>
[[gnu::always_inline]] inline bool
Upload(PPCContext &__restrict ctx, uint8_t *base, [[maybe_unused]] S &s,
       uint32_t first, uint32_t mask_offset) {
  if (!On(kConstants)) [[unlikely]]
    return false;
  if (ctx.r6.u64 >> 32) [[unlikely]]
    return false;
  const uint32_t count = ctx.r6.u32, src = ctx.r5.u32,
                 mask = ctx.r3.u32 + mask_offset;
  const uint32_t dst = (((ctx.r4.u32 + first) << 4) + ctx.r3.u32) & ~15u;
  s.Hand(kConstants, count);
  if (mask > 0xFFFFFFF7u) [[unlikely]]
    return false;
  if (count > 0x0FFFFFFFu) [[unlikely]]
    return false;
  const uint32_t bytes = count << 4;
  if (count) {
    if (!detail::Straight(dst, bytes) || !detail::Straight(src, bytes))
        [[unlikely]]
      return false;
    if (uint32_t(src - dst) < bytes || uint32_t(dst - src) < bytes) [[unlikely]]
      return false;
  }
  // (Title update 3, banjo-nx 2026-10-29: its writers save no register, so the
  // base's eight zero bytes at r1 - 8 are not written; the guard found them as
  // the one difference of the PC run's 64-call checks.)
  if (count) {
    if (!s.Note(dst, bytes)) [[unlikely]]
      return true;
    ::banjo::hot::Card(base, dst, bytes);
    uint8_t *d = ::banjo::hot::Raw(base, dst);
    const uint8_t *p = ::banjo::hot::Raw(base, src);
    if (count <= 8) {
      const uint8_t *const end =
          p +
          bytes; // (a pointer cursor: no store here can alias the loop's bound)
      do {
        detail::S16(d, detail::L16(p));
        d += 16;
        p += 16;
      } while (p != end);
    } else {
      std::memcpy(d, p, bytes);
    }
  }
  if (!s.Note(mask, 8)) [[unlikely]]
    return true;
  ::banjo::hot::Card(base, mask, 8);
  uint64_t m;
  std::memcpy(&m, ::banjo::hot::Raw(base, mask), 8);
  m |= __builtin_bswap64(ctx.r7.u64);
  std::memcpy(::banjo::hot::Raw(base, mask), &m, 8);
  return true;
}

} // namespace constants

namespace n_nbref_1FE108 {
template <class S>
[[gnu::always_inline]] inline bool Native(PPCContext &__restrict ctx,
                                          uint8_t *base, S &s) {
  return constants::Upload(ctx, base, s, 120, 0);
}
} // namespace n_nbref_1FE108

namespace n_nbref_1FE230 {
template <class S>
[[gnu::always_inline]] inline bool Native(PPCContext &__restrict ctx,
                                          uint8_t *base, S &s) {
  return constants::Upload(ctx, base, s, 376, 8);
}
} // namespace n_nbref_1FE230

// Direct3D's state flush, the two functions that turn dirty bits into PM4
// packets in the command buffer (called by the flush of every draw, once per
// dirty block of state):
//   sub_821FBC70: r3 = device, r4 = 64 dirty bits (bit 63 first), r5 = register
//   number of the first bit, r6 = the
//                 shadow words (word i belongs to bit i). For every run of set
//                 bits: a type-0 header
//                 ((length - 1) << 16 | register) and the run's words, appended
//                 after the write pointer at device + 48 (which names the last
//                 word written); the new pointer is stored at the end.
//   sub_821FC1C8: the same for the float constants, one bit per block of four
//   vectors (16 registers, 64 bytes): the
//                 run is first padded with type-2 packets (0x80000000) so that
//                 its vectors land 16-aligned (the original stores them with
//                 stvx), then header ((16 * blocks - 1) << 16 | register) and
//                 the blocks.
// Facts used:
//   * both reload the buffer's limit (device + 52) for every run and call
//   Direct3D's "more space" function when a
//     run does not fit: a call in which a run could fail is DECLINED before
//     anything is written (Runs below);
//   * no dirty bit at all is declined (the originals would then write a run of
//   length 0 and loop);
//   * words go from guest memory to guest memory unchanged: no byte order is
//   touched;
//   * the constants' source must be 16-aligned and the write pointer a multiple
//   of 4 (the vector loads and stores
//     round their addresses down): otherwise declined;
//   * the buffer between the write pointer and its limit must not overlap the
//   shadow words or the device's two
//     pointer words (declined), and no address may be near the top of the 4 GB;
//   * the originals' prologue links a stack frame (stwu r1,-144 / -176): the
//   old stack pointer is stored at the new
//     one unless the build elides the back chain (REX_BACK_CHAIN_ELIDE, off in
//     the shipped build). Their saves of the non-volatile registers are not
//     stores in the generated code (those registers are locals of the
//     function).
// Scratch not reproduced (hand.txt): r4-r12, and v0, v11-v13 for the constants.
// r1 and r3 end as they came.
namespace flush {

[[gnu::always_inline]] inline uint32_t Load32(uint8_t *base, uint32_t a) {
  uint32_t v;
  std::memcpy(&v, ::banjo::hot::Raw(base, a), 4);
  return __builtin_bswap32(v);
}
[[gnu::always_inline]] inline void Store32(uint8_t *p, uint32_t v) {
  v = __builtin_bswap32(v);
  std::memcpy(p, &v, 4);
}
// [a, a + n) and [b, b + m) share a byte (n, m >= 1; neither wraps).
[[gnu::always_inline]] inline bool Overlap(uint32_t a, uint32_t n, uint32_t b,
                                           uint32_t m) {
  return uint64_t(a) < uint64_t(b) + m && uint64_t(b) < uint64_t(a) + n;
}

// kUnit: bytes per dirty bit (4: register words, 64: constant blocks). kFrame:
// the original's frame size.
//
// One pass, no register saved for it, and only the tests exactness needs. (The
// first version checked every run in a pass of its own and compared the exact
// ranges: 131 A57 instructions for a call with one short run, where the
// recompiled original takes 152 on average. A second, in one pass but with
// every pair of ranges tested, still took 119. Measured with
// tools/hot_arm_compare.py and the Switch build's disassembly; none of it
// showed on the PC.)
//   * the runs are written into the window between the write pointer and the
//   buffer's limit, so that window as a
//     whole is what must not touch the 64 shadow units, the device's two
//     pointer words or the frame word;
//   * a run that does not fit is where the original calls for more space.
//   Whether any run could fail is decided
//     up front from the number of dirty bits alone: n bits make at most n runs,
//     each at most 16 bytes of padding and header besides its words, so with
//     start + 16 n + (bytes of n units) + 12 below the limit every run passes
//     the original's own test and none of them is tested again. Otherwise the
//     call is DECLINED before anything is written (about 1 call in 1000 in a PC
//     run; the original runs, with its call for space). (Handing the rest of
//     the bits to the original at the first run that fails is also exact, but
//     those calls reach a call the guard cannot repeat, so that path would have
//     run unchecked.)
template <class S, uint32_t kUnit, uint32_t kFrame>
[[gnu::always_inline]] inline bool Runs(PPCContext &__restrict ctx,
                                        uint8_t *base, [[maybe_unused]] S &s) {
  if (!On(kFlush)) [[unlikely]]
    return false;
  uint64_t m = ctx.r4.u64;
  if (m == 0) [[unlikely]]
    return false;
  const uint32_t device = ctx.r3.u32, reg0 = ctx.r5.u32, src = ctx.r6.u32,
                 frame = ctx.r1.u32 - kFrame;
  constexpr uint32_t kShadow =
      64u * kUnit; // the shadow bytes 64 dirty bits can name (256 or 4096)
  // No address near the top of the 4 GB, so no sum below wraps.
  if (device > 0xFFFFE000u || frame > 0xFFFFE000u || src > 0xFFFFE000u)
      [[unlikely]]
    return false;
  if (kUnit == 64 && (src & 15u)) [[unlikely]]
    return false;
  // The original's first store, the frame's back chain, comes before it reads
  // anything. Made here before the checks that need the buffer's pointers:
  // should one of them decline, the original starts by storing the same word.
#if !defined(REX_BACK_CHAIN_ELIDE)
  if (!s.Note(frame, 4)) [[unlikely]]
    return true;
  Store32(::banjo::hot::Raw(base, frame), ctx.r1.u32); // stwu r1,-frame(r1)
#endif
  const uint32_t start = Load32(base, device + 48),
                 limit = Load32(base, device + 52);
  constexpr uint32_t kWordsPerBit = kUnit / 4;
  const uint32_t bits = uint32_t(__builtin_popcountll(m));
  // Every run fits as the original judges it (above); this also says limit >
  // start + 12.
  if (uint64_t(start) + 16u * bits + 4u * kWordsPerBit * bits + 12u >= limit)
      [[unlikely]]
    return false;
  if (limit > 0xFFFFFFE0u || (kUnit == 64 && (start & 3u))) [[unlikely]]
    return false;
  // Every word written lies in [start + 4, limit + 8): a run is only written
  // when its last word is below limit. That window must not touch the shadow
  // units (they are read while it is written) nor the device's two pointer
  // words (the original reads the limit again for every run and stores the
  // pointer at the end). The frame word needs no test: it is written before
  // everything else, here as there.
  const uint32_t window = limit - start + 8u;
  if (Overlap(start, window, src, kShadow) ||
      Overlap(start, window, device + 48, 8)) [[unlikely]]
    return false;
  if (::banjo::hot::PhysOff(start) != ::banjo::hot::PhysOff(limit + 7u) ||
      ::banjo::hot::PhysOff(src) != ::banjo::hot::PhysOff(src + kShadow - 1u))
      [[unlikely]]
    return false;
  s.Hand(kFlush, bits);
  uint8_t *const buffer =
      ::banjo::hot::Raw(base, start); // the word the write pointer names
  const uint8_t *const shadow = ::banjo::hot::Raw(base, src);
  uint32_t wp = start;
  uint32_t bit = 0; // the dirty bit the top of m stands for
  do {
    const uint32_t zeros = uint32_t(__builtin_clzll(m));
    m <<= zeros;
    bit += zeros;
    const uint32_t length = ~m ? uint32_t(__builtin_clzll(~m)) : 64u;
    const uint32_t words = length * kWordsPerBit, bytes = words * 4u;
    // (sub_821FBC70's test, wp + 4 * length < limit, and sub_821FC1C8's, wp + 4
    // * (16 * blocks + 3) < limit, hold for every run: decided above.)
    uint32_t pads = 0;
    if (kUnit == 64) {
      const uint32_t at = wp & 15u; // 8: the header lands on 12 already
      pads = at == 4 ? 1u : at == 0 ? 2u : at == 12 ? 3u : 0u;
    }
    const uint32_t run_bytes = 4u * pads + 4u + bytes;
    if (!s.Note(wp + 4u, run_bytes)) [[unlikely]]
      return true;
    ::banjo::hot::Card(base, wp + 4u, run_bytes);
    uint8_t *d = buffer + (wp - start) + 4;
    for (uint32_t k = 0; k < pads; ++k) {
      Store32(d, 0x80000000u);
      d += 4;
    }
    Store32(d,
            (((words - 1u) << 16) & 0xFFFF0000u) | (reg0 + bit * kWordsPerBit));
    d += 4;
    const uint8_t *p = shadow + size_t(bit) * kUnit;
    if (bytes <= 64) {
      detail::CopySmall(d, p, bytes);
    } else {
      std::memcpy(d, p, bytes);
    }
    wp += run_bytes;
    bit += length;
    m = length == 64 ? 0 : m << length;
  } while (m);
  if (!s.Note(device + 48, 4)) [[unlikely]]
    return true;
  ::banjo::hot::Card(base, device + 48, 4);
  Store32(::banjo::hot::Raw(base, device + 48), wp);
  return true;
}

} // namespace flush

namespace n_nbref_1FBC70 {
template <class S>
[[gnu::always_inline]] inline bool Native(PPCContext &__restrict ctx,
                                          uint8_t *base, S &s) {
  return flush::Runs<S, 4, 144>(ctx, base, s);
}
} // namespace n_nbref_1FBC70

namespace n_nbref_1FC1C8 {
template <class S>
[[gnu::always_inline]] inline bool Native(PPCContext &__restrict ctx,
                                          uint8_t *base, S &s) {
  return flush::Runs<S, 64, 176>(ctx, base, s);
}
} // namespace n_nbref_1FC1C8

// XAudio's per-voice state-variable filter, sub_82B6B258 (banjo-nx 2026-10-23,
// the user's request: hand-optimise the audio thread; the hottest guest
// function of that thread, a fifth of it in the console's city profile).
//   r3 = the filter, r4 = the voice's frame buffer. It calls
//   XAudioFrameBuffer::GetProcessingData (0x8264E7B0), which copies the
//   buffer's words +12, +16, +20 to its stack frame (+80): byte +81 is the
//   channel count, +88 the samples (256 floats a channel, a channel every 1024
//   bytes). With byte filter+24 set, the six channels' state (low at +32, band
//   at +56, a float each) is zeroed first. Then for each channel and sample,
//   with q at +28, frequency at +80 and the mode at +20 (> 0 high-pass, < 0
//   low-pass, 0 band-pass):
//     d = x - low; high = -(fma(q, band, -d)); band += freq * high; low += freq
//     * band; x = the mode's output
//   each a float result of a double multiply-add (as the generated code
//   computes fnmsubs / fmadds).
// The original stores band, low and the sample at every sample and reloads q,
// the frequency, the mode and the buffer pointer every time, each a
// byte-swapped guest access (nothing it writes can alias them: declined
// otherwise). Here the state stays in registers and the channels run side by
// side, a scalar chain each (ChannelsN). Bit-identical: the same double
// operations in the same order, rounded to float where the original rounds
// (-0.0 included: the negation follows the multiply-add as there); flush to
// zero off as the original sets it. Stores made as the original's (its frame:
// LR save, the save slot of r31, a local of the copy so 0, the back chain,
// GetProcessingData's three words), so the guard compares everything. Declined:
// no buffer object, more than 6 channels, a buffer that overlaps the filter's
// words or the frame, a range that is not one stretch of memory. Scratch not
// reproduced (hand.txt): r4-r12, f0, f10-f13. r1 ends as it came, r3 = 0.
namespace audio_filter {

[[gnu::always_inline]] inline uint32_t Load32(uint8_t *base, uint32_t a) {
  uint32_t v;
  std::memcpy(&v, ::banjo::hot::Raw(base, a), 4);
  return __builtin_bswap32(v);
}
[[gnu::always_inline]] inline float LoadF(const uint8_t *p) {
  uint32_t v;
  std::memcpy(&v, p, 4);
  v = __builtin_bswap32(v);
  float f;
  std::memcpy(&f, &v, 4);
  return f;
}
[[gnu::always_inline]] inline void StoreF(uint8_t *p, float f) {
  uint32_t v;
  std::memcpy(&v, &f, 4);
  v = __builtin_bswap32(v);
  std::memcpy(p, &v, 4);
}
[[gnu::always_inline]] inline void Store32(uint8_t *p, uint32_t v) {
  v = __builtin_bswap32(v);
  std::memcpy(p, &v, 4);
}
[[gnu::always_inline]] inline bool Overlap(uint32_t a, uint32_t n, uint32_t b,
                                           uint32_t m) {
  return uint64_t(a) < uint64_t(b) + m && uint64_t(b) < uint64_t(a) + n;
}

template <int kMode, uint32_t N>
[[gnu::always_inline]] inline void
ChannelsN(uint8_t *samples, float q, float freq, float *low, float *band) {
  float l[N], b[N];
  for (uint32_t c = 0; c < N; ++c) {
    l[c] = low[c];
    b[c] = band[c];
  }
  // banjo-nx (2026-10-23, batch 6): high = -h with h = float(fma(q, band, -d))
  // (rounding is symmetric: float(-x) is -float(x)), and freq * high = (-freq)
  // * h exactly, so the band update takes h and -freq: the negation leaves the
  // chain each sample waits on (one instruction of its latency). The same
  // values, -0.0 included; a NaN's sign is the only bit that can differ, as
  // with the reverb (real audio has none).
  const double dq = double(q), dfreq = double(freq), ndfreq = -dfreq;
  for (uint32_t i = 0; i < 256; ++i) {
    for (uint32_t c = 0; c < N; ++c) {
      uint8_t *at = samples + 1024u * c + 4u * i;
      const double d = double(LoadF(at) - l[c]); // fsubs
      // renut-ultimate (2026-11-12, port 96): REX_FMADDS, the generated code's
      // form of these (rounded once in single precision; tools/fma_single.py);
      // its negated forms are (-REX_FMADDS), so h keeps its meaning.
      const float h = float(
          REX_FMADDS(dq, double(b[c]), -d)); // fnmsubs before its negation
      b[c] = float(REX_FMADDS(ndfreq, double(h),
                              double(b[c]))); // fmadds: freq * high + band
      l[c] = float(REX_FMADDS(dfreq, double(b[c]), double(l[c]))); // fmadds
      StoreF(at, kMode > 0 ? -h : kMode < 0 ? l[c] : b[c]);
    }
  }
  for (uint32_t c = 0; c < N; ++c) {
    low[c] = l[c];
    band[c] = b[c];
  }
}

template <int kMode>
[[gnu::always_inline]] inline void Channels(uint8_t *samples, uint32_t nch,
                                            float q, float freq, float *low,
                                            float *band) {
  switch (nch) {
  case 1:
    ChannelsN<kMode, 1>(samples, q, freq, low, band);
    break;
  case 2:
    ChannelsN<kMode, 2>(samples, q, freq, low, band);
    break;
  case 3:
    ChannelsN<kMode, 3>(samples, q, freq, low, band);
    break;
  case 4:
    ChannelsN<kMode, 4>(samples, q, freq, low, band);
    break;
  case 5:
    ChannelsN<kMode, 5>(samples, q, freq, low, band);
    break;
  default:
    ChannelsN<kMode, 6>(samples, q, freq, low, band);
    break;
  }
}

template <class S>
[[gnu::always_inline]] inline bool Run(PPCContext &__restrict ctx,
                                       uint8_t *base, [[maybe_unused]] S &s) {
  if (!On(kAudioFilter)) [[unlikely]]
    return false;
  const uint32_t self = ctx.r3.u32, fb = ctx.r4.u32, sp = ctx.r1.u32,
                 frame = sp - 112u;
  if (fb == 0 || self > 0xFFFFE000u || fb > 0xFFFFE000u || sp > 0xFFFFE000u ||
      sp < 0x1000u) [[unlikely]]
    return false;
  // GetProcessingData's three words (+12, +16, +20 of the buffer object).
  const uint32_t w0 = Load32(base, fb + 12), w1 = Load32(base, fb + 16),
                 samples = Load32(base, fb + 20);
  const uint32_t nch =
      (w0 >> 16) & 0xFFu; // byte +81 of the frame: the word's second byte
  if (nch > 6) [[unlikely]]
    return false;
  if (::banjo::hot::PhysOff(self + 20) != ::banjo::hot::PhysOff(self + 83) ||
      ::banjo::hot::PhysOff(frame) != ::banjo::hot::PhysOff(sp - 1))
      [[unlikely]]
    return false;
  const uint32_t bytes = 1024u * nch;
  if (nch) {
    if (samples > 0xFFFFFFFFu - bytes ||
        ::banjo::hot::PhysOff(samples) !=
            ::banjo::hot::PhysOff(samples + bytes - 1) ||
        Overlap(samples, bytes, self + 20, 64) ||
        Overlap(samples, bytes, frame, 112)) [[unlikely]]
      return false;
  }
  s.Hand(kAudioFilter, nch);
  // The frame, as the original makes it (each store unless the build elides
  // it).
#if !defined(REX_LR_MOVES_ELIDE)
  if (!s.Note(sp - 8, 4)) [[unlikely]]
    return true;
  Store32(::banjo::hot::Raw(base, sp - 8), uint32_t(ctx.lr));
#endif
#if !defined(REX_NV_SAVES_ELIDE)
  if (!s.Note(sp - 16, 8)) [[unlikely]]
    return true;
  std::memset(::banjo::hot::Raw(base, sp - 16), 0,
              8); // r31 is a local of the copy: its save writes 0
#endif
#if !defined(REX_BACK_CHAIN_ELIDE)
  if (!s.Note(frame, 4)) [[unlikely]]
    return true;
  Store32(::banjo::hot::Raw(base, frame), sp);
#endif
  if (!s.Note(frame + 80, 12)) [[unlikely]]
    return true;
  ::banjo::hot::Card(base, frame + 80, 12);
  uint8_t *const out = ::banjo::hot::Raw(base, frame + 80);
  Store32(out, w0);
  Store32(out + 4, w1);
  Store32(out + 8, samples);
  uint8_t *const f = ::banjo::hot::Raw(base, self);
  float low[6], band[6];
  if (f[24] != 0) {
    ctx.fpscr.disableFlushMode();
    if (!s.Note(self + 32, 48)) [[unlikely]]
      return true;
    ::banjo::hot::Card(base, self + 32, 48);
    std::memset(f + 32, 0, 48); // the constant at 0x820062F8: 0.0f
  }
  if (nch) {
    ctx.fpscr.disableFlushMode();
    for (uint32_t c = 0; c < nch; ++c) {
      low[c] = LoadF(f + 32 + 4 * c);
      band[c] = LoadF(f + 56 + 4 * c);
    }
    const float q = LoadF(f + 28), freq = LoadF(f + 80);
    const int32_t mode = int32_t(Load32(base, self + 20));
    if (!s.Note(samples, bytes) || !s.Note(self + 32, 4 * nch) ||
        !s.Note(self + 56, 4 * nch)) [[unlikely]]
      return true;
    ::banjo::hot::Card(base, samples, bytes);
    ::banjo::hot::Card(base, self + 32, 4 * nch);
    ::banjo::hot::Card(base, self + 56, 4 * nch);
    uint8_t *const p = ::banjo::hot::Raw(base, samples);
    if (mode > 0)
      Channels<1>(p, nch, q, freq, low, band);
    else if (mode < 0)
      Channels<-1>(p, nch, q, freq, low, band);
    else
      Channels<0>(p, nch, q, freq, low, band);
    for (uint32_t c = 0; c < nch; ++c) {
      StoreF(f + 32 + 4 * c, low[c]);
      StoreF(f + 56 + 4 * c, band[c]);
    }
  }
  ctx.r3.u64 = 0;
  return true;
}

} // namespace audio_filter

namespace n_nbref_B6B258 {
template <class S>
[[gnu::always_inline]] inline bool Native(PPCContext &__restrict ctx,
                                          uint8_t *base, S &s) {
  return audio_filter::Run(ctx, base, s);
}
} // namespace n_nbref_B6B258

// XAudio's ramped channel mix, rex_XAudioMixFrameBufferChannel (banjo-nx
// 2026-10-23, batch 6, the user's request: the audio mixer further): the loop
// of XAUDIO::CRouterEffect::Process, a sixth of the audio thread in the
// console's city profile. r3 = the destination channel, r4 = the source channel
// (256 big-endian floats each), r5 = the gain at the first sample (a vector,
// address rounded down to 16), r6 = the gain step per sample (likewise). The
// original (hand written VMX): saves r31 at -8(r1) (a local of the copy, so 0:
// the save writes 0 unless the build elides it), sets the flush-to-zero mode,
// makes the four lanes' gains g0 = gain, g1 = g0 + s, g2 = g0 + 2s, g3 = g0 +
// (2s + s) and the step 4s = 2s + 2s, then for 16 blocks of 64 bytes loads the
// source's four vectors and the destination's four, computes dst_k = src_k *
// g_k + dst_k (vmaddfp as the generated code makes it: a multiply, then an add)
// and stores the four, and adds 4s to each gain. Here: the same operations on
// the same values, a block at a time in the same order (all of a block's loads
// before its stores: the same result where the channels overlap), each guest
// float byte-reversed once, the destination's store cards marked once for its
// 1024 bytes instead of at each vector store. Declined (the copy runs): a
// channel not 16-byte aligned, a range that is not one stretch of memory.
// Scratch not reproduced (hand.txt): r3-r10, v0-v13. r1 ends as it came.
namespace n_rex_XAudioMixFrameBufferChannel {

template <class S>
[[gnu::always_inline]] inline bool
Native(PPCContext &__restrict ctx, uint8_t *base, [[maybe_unused]] S &s) {
  if (!On(kXAudioMix)) [[unlikely]]
    return false;
  const uint32_t dst = ctx.r3.u32, src = ctx.r4.u32, gain = ctx.r5.u32 & ~15u,
                 step = ctx.r6.u32 & ~15u;
  if (((dst | src) & 15u) || !detail::Straight(dst, 1024) ||
      !detail::Straight(src, 1024) || !detail::Straight(gain, 16) ||
      !detail::Straight(step, 16)) [[unlikely]]
    return false;
  s.Hand(kXAudioMix, 256);
#if !defined(REX_NV_SAVES_ELIDE)
  {
    const uint32_t slot =
        ctx.r1.u32 - 8u; // std r31,-8(r1): the local r31, zero
    if (!s.Note(slot, 8)) [[unlikely]]
      return true;
    std::memset(::banjo::hot::Raw(base, slot), 0, 8);
  }
#endif
  ctx.fpscr.enableFlushMode();
  if (!s.Note(dst, 1024)) [[unlikely]]
    return true;
  ::banjo::hot::Card(base, dst, 1024);
  uint8_t *d = ::banjo::hot::Raw(base, dst);
  const uint8_t *p = ::banjo::hot::Raw(base, src);
#if defined(__aarch64__)
  auto load = [](const uint8_t *at) {
    return vreinterpretq_f32_u8(vrev32q_u8(vld1q_u8(at)));
  };
  auto store = [](uint8_t *at, float32x4_t v) {
    vst1q_u8(at, vrev32q_u8(vreinterpretq_u8_f32(v)));
  };
  const float32x4_t sv = load(::banjo::hot::Raw(base, step));
  const float32x4_t s2 = vaddq_f32(sv, sv);
  float32x4_t g0 = load(::banjo::hot::Raw(base, gain));
  float32x4_t g1 = vaddq_f32(g0, sv);
  float32x4_t g2 = vaddq_f32(g0, s2);
  float32x4_t g3 = vaddq_f32(g0, vaddq_f32(s2, sv));
  const float32x4_t s4 = vaddq_f32(s2, s2);
  for (uint32_t block = 0; block < 16; ++block, d += 64, p += 64) {
    const float32x4_t a0 = load(p), a1 = load(p + 16), a2 = load(p + 32),
                      a3 = load(p + 48);
    const float32x4_t b0 = load(d), b1 = load(d + 16), b2 = load(d + 32),
                      b3 = load(d + 48);
    store(d, vaddq_f32(vmulq_f32(a0, g0), b0));
    store(d + 16, vaddq_f32(vmulq_f32(a1, g1), b1));
    store(d + 32, vaddq_f32(vmulq_f32(a2, g2), b2));
    store(d + 48, vaddq_f32(vmulq_f32(a3, g3), b3));
    g0 = vaddq_f32(g0, s4);
    g1 = vaddq_f32(g1, s4);
    g2 = vaddq_f32(g2, s4);
    g3 = vaddq_f32(g3, s4);
  }
#else
  // PC: lane by lane, each a float multiply then an add (the build does not
  // contract them).
  auto load = [](const uint8_t *at, float out[4]) {
    for (uint32_t k = 0; k < 4; ++k)
      out[k] = audio_filter::LoadF(at + 4 * k);
  };
  float sv[4], g[4][4], s4[4];
  load(::banjo::hot::Raw(base, step), sv);
  load(::banjo::hot::Raw(base, gain), g[0]);
  for (uint32_t k = 0; k < 4; ++k) {
    const float s2 = sv[k] + sv[k];
    g[1][k] = g[0][k] + sv[k];
    g[2][k] = g[0][k] + s2;
    g[3][k] = g[0][k] + (s2 + sv[k]);
    s4[k] = s2 + s2;
  }
  for (uint32_t block = 0; block < 16; ++block, d += 64, p += 64) {
    float a[4][4], b[4][4];
    for (uint32_t v = 0; v < 4; ++v) {
      load(p + 16 * v, a[v]);
      load(d + 16 * v, b[v]);
    }
    for (uint32_t v = 0; v < 4; ++v) {
      for (uint32_t k = 0; k < 4; ++k) {
        const float product = a[v][k] * g[v][k];
        audio_filter::StoreF(d + 16 * v + 4 * k, product + b[v][k]);
        g[v][k] = g[v][k] + s4[k];
      }
    }
  }
#endif
  return true;
}

} // namespace n_rex_XAudioMixFrameBufferChannel

// Sleeping Dogs: pure-leaf VMX128 mesh vertex skinners (sub_826E9410, 25.8%
// Game Thread CPU; sub_826E9CF8, 11.4%). Each reads a 60-byte SkinJob at
// ctx.r5:
//   +0  out_verts     (16B * vertex_count, 16B aligned)
//   +4  in_verts      (16B * vertex_count, 16B aligned)
//   +8  weights_idx   (8B * vertex_count)
//   +16 qst_bones     (48B per unique bone, 16B aligned)
//   +20 bone_count    (uint16_t)
//   +24 in_extra      (8B * vertex_count, sub_826E9CF8 morph deltas only)
//   +36 vertex_count  (uint32_t)
//   +40 tan_buf       (optional 32B per bone SH/ambient table, 16B aligned, 0
//   if absent) +52 bind_matrices (64B per unique bone, 16B aligned) +56
//   bone_remap    (uint8_t[bone_count], 0xFF -> identity)
// Keeps the exact QST*bind matrix order, vertex
// FMA/VRSQRTEFP/clamp/round-to-even/saturate/pack semantics and zero guest
// register writes (matches f_sub_826E9410 / f_sub_826E9CF8 byte-for-byte in
// host difftests).
namespace sd_skin {

struct alignas(16) Vec4 {
#if defined(__aarch64__)
  float32x4_t v;
#else
  float f[4];
#endif
};

[[gnu::always_inline]] inline Vec4 VZero() {
#if defined(__aarch64__)
  return {vdupq_n_f32(0.0f)};
#else
  return {{0.0f, 0.0f, 0.0f, 0.0f}};
#endif
}

[[gnu::always_inline]] inline Vec4 VSet(float x, float y, float z, float w) {
#if defined(__aarch64__)
  const float a[4] = {x, y, z, w};
  return {vld1q_f32(a)};
#else
  return {{x, y, z, w}};
#endif
}

[[gnu::always_inline]] inline Vec4 VSplat(float x) {
#if defined(__aarch64__)
  return {vdupq_n_f32(x)};
#else
  return {{x, x, x, x}};
#endif
}

[[gnu::always_inline]] inline uint32_t ReadBE32(const uint8_t *p) {
  uint32_t v;
  std::memcpy(&v, p, 4);
  return __builtin_bswap32(v);
}

[[gnu::always_inline]] inline uint16_t ReadBE16(const uint8_t *p) {
  uint16_t v;
  std::memcpy(&v, p, 2);
  return __builtin_bswap16(v);
}

[[gnu::always_inline]] inline Vec4 LoadBE4(const uint8_t *p) {
#if defined(__aarch64__)
  return {vreinterpretq_f32_u8(vrev32q_u8(vld1q_u8(p)))};
#else
  Vec4 r;
  for (int i = 0; i < 4; ++i) {
    uint32_t u = ReadBE32(p + 4 * i);
    std::memcpy(&r.f[i], &u, 4);
  }
  return r;
#endif
}

[[gnu::always_inline]] inline Vec4 VAdd(Vec4 a, Vec4 b) {
#if defined(__aarch64__)
  return {vaddq_f32(a.v, b.v)};
#else
  return {{a.f[0] + b.f[0], a.f[1] + b.f[1], a.f[2] + b.f[2], a.f[3] + b.f[3]}};
#endif
}

[[gnu::always_inline]] inline Vec4 VSub(Vec4 a, Vec4 b) {
#if defined(__aarch64__)
  return {vsubq_f32(a.v, b.v)};
#else
  return {{a.f[0] - b.f[0], a.f[1] - b.f[1], a.f[2] - b.f[2], a.f[3] - b.f[3]}};
#endif
}

[[gnu::always_inline]] inline Vec4 VMul(Vec4 a, Vec4 b) {
#if defined(__aarch64__)
  return {vmulq_f32(a.v, b.v)};
#else
  return {{a.f[0] * b.f[0], a.f[1] * b.f[1], a.f[2] * b.f[2], a.f[3] * b.f[3]}};
#endif
}

[[gnu::always_inline]] inline Vec4 VMadd(Vec4 a, Vec4 b, Vec4 c) {
#if defined(__aarch64__) && defined(REX_VMX_FUSED_MADD)
  return {vfmaq_f32(c.v, a.v, b.v)};
#elif defined(__aarch64__)
  return {vaddq_f32(vmulq_f32(a.v, b.v), c.v)};
#else
  const simde__m128 r = REX_VMADDFP(
      simde_mm_loadu_ps(a.f), simde_mm_loadu_ps(b.f), simde_mm_loadu_ps(c.f));
  Vec4 out;
  simde_mm_storeu_ps(out.f, r);
  return out;
#endif
}

[[gnu::always_inline]] inline Vec4 VNmsub(Vec4 a, Vec4 b, Vec4 c) {
#if defined(__aarch64__) && defined(REX_VMX_FUSED_MADD)
  return {vnegq_f32(vfmaq_f32(vnegq_f32(c.v), a.v, b.v))};
#elif defined(__aarch64__)
  const uint32x4_t s = vdupq_n_u32(0x80000000u);
  return {vreinterpretq_f32_u32(veorq_u32(
      vreinterpretq_u32_f32(vsubq_f32(vmulq_f32(a.v, b.v), c.v)), s))};
#else
  Vec4 r;
  for (int i = 0; i < 4; ++i) {
    float v = a.f[i] * b.f[i] - c.f[i];
    uint32_t u;
    std::memcpy(&u, &v, 4);
    u ^= 0x80000000u;
    std::memcpy(&r.f[i], &u, 4);
  }
  return r;
#endif
}

[[gnu::always_inline]] inline Vec4 VRsqrte(Vec4 x) {
#if defined(__aarch64__) && defined(REX_VMX_FAST_ESTIMATES)
  const float32x4_t e0 = vrsqrteq_f32(x.v);
  float32x4_t e = vmulq_f32(e0, vrsqrtsq_f32(vmulq_f32(x.v, e0), e0));
  e = vmulq_f32(e, vrsqrtsq_f32(vmulq_f32(x.v, e), e));
  const uint32x4_t special =
      vorrq_u32(vceqq_f32(e0, vdupq_n_f32(0.0f)),
                vceqq_f32(vabsq_f32(e0), vdupq_n_f32(__builtin_inff())));
  return {vbslq_f32(special, e0, e)};
#else
  Vec4 r;
  for (int i = 0; i < 4; ++i)
    r.f[i] = 1.0f / std::sqrt(x.f[i]);
  return r;
#endif
}

[[gnu::always_inline]] inline float RsqrtScalar(float x) {
#if defined(__aarch64__) && defined(REX_VMX_FAST_ESTIMATES)
  const float e0 = vrsqrtes_f32(x);
  const float e1 = e0 * vrsqrtss_f32(x * e0, e0);
  // Positive finite float iff (xb - 1u) < 0x7F7FFFFFu (pure SIMD, zero GPR
  // fmov).
  const uint32x2_t xv = vreinterpret_u32_f32(vdup_n_f32(x));
  const uint32x2_t mask =
      vclt_u32(vsub_u32(xv, vdup_n_u32(1u)), vdup_n_u32(0x7F7FFFFFu));
  return vget_lane_f32(vbsl_f32(mask, vdup_n_f32(e1), vdup_n_f32(e0)), 0);
#else
  return 1.0f / std::sqrt(x);
#endif
}

// 3-component dot product matching renut's lane sum order: ((p[0] + p[1]) +
// (p[2] + 0)) or (p[2] + (p[1] + p[0])) In renut LE order, BE X=lane3, Y=lane2,
// Z=lane1, W=lane0: simde_mm_dp_ps & rex_dp_ps_ both add (lane0 + lane1) +
// (lane2 + lane3) = pZ + (pY + pX).
[[gnu::always_inline]] inline float Dp3Scalar(Vec4 a, Vec4 b) {
#if defined(__aarch64__)
  const float32x4_t p = vmulq_f32(a.v, b.v);
  return vgetq_lane_f32(p, 2) + (vgetq_lane_f32(p, 1) + vgetq_lane_f32(p, 0));
#else
  return (a.f[2] * b.f[2]) + (a.f[1] * b.f[1] + a.f[0] * b.f[0]);
#endif
}

[[gnu::always_inline]] inline Vec4 VClampSignedUnit(Vec4 v) {
#if defined(__aarch64__)
  return {vminnmq_f32(vmaxnmq_f32(v.v, vdupq_n_f32(-1.0f)), vdupq_n_f32(1.0f))};
#else
  Vec4 r;
  for (int i = 0; i < 4; ++i) {
    float a = (v.f[i] > -1.0f) ? v.f[i] : -1.0f;
    r.f[i] = (a < 1.0f) ? a : 1.0f;
  }
  return r;
#endif
}

[[gnu::always_inline]] inline Vec4 VRoundEven(Vec4 v) {
#if defined(__aarch64__)
  return {vrndnq_f32(v.v)};
#else
  simde__m128 m =
      simde_mm_round_ps(simde_mm_loadu_ps(v.f), SIMDE_MM_FROUND_TO_NEAREST_INT |
                                                    SIMDE_MM_FROUND_NO_EXC);
  Vec4 r;
  simde_mm_storeu_ps(r.f, m);
  return r;
#endif
}

[[gnu::always_inline]] inline float ScaleConst(uint32_t bits) {
  float f;
  std::memcpy(&f, &bits, 4);
  return f;
}

template <int kLane>
[[gnu::always_inline]] inline Vec4 VMulLane(Vec4 acc, Vec4 m, Vec4 src) {
#if defined(__aarch64__) && defined(REX_VMX_FUSED_MADD)
  return {vfmaq_laneq_f32(acc.v, m.v, src.v, kLane)};
#elif defined(__aarch64__)
  return {vaddq_f32(vmulq_laneq_f32(m.v, src.v, kLane), acc.v)};
#else
  return VMadd(m, VSplat(src.f[kLane]), acc);
#endif
}

template <int kLane>
[[gnu::always_inline]] inline Vec4 VMulLaneFirst(Vec4 m, Vec4 src) {
#if defined(__aarch64__)
  return {vmulq_laneq_f32(m.v, src.v, kLane)};
#else
  return VMul(m, VSplat(src.f[kLane]));
#endif
}

struct alignas(16) BoneMat {
  Vec4 r[4];
};

[[gnu::always_inline]] inline void
BuildBonePalette(const uint8_t *base, uint32_t qst_bones,
                 uint32_t bind_matrices, uint32_t bone_remap,
                 uint32_t bone_count, BoneMat *out) {
  const uint8_t *qst = base + qst_bones;
  const uint8_t *bind = base + bind_matrices;
  const uint8_t *remap = base + bone_remap;
#if defined(__aarch64__)
  static constexpr uint8_t kPerm1203[16] = {4, 5, 6, 7, 8,  9,  10, 11,
                                            0, 1, 2, 3, 12, 13, 14, 15};
  static constexpr uint8_t kPerm2013[16] = {8, 9, 10, 11, 0,  1,  2,  3,
                                            4, 5, 6,  7,  12, 13, 14, 15};
  static constexpr uint8_t kZeroW[16] = {0, 1, 2,  3,  4,    5,    6,    7,
                                         8, 9, 10, 11, 0xFF, 0xFF, 0xFF, 0xFF};
  const uint8x16_t tbl1203 = vld1q_u8(kPerm1203);
  const uint8x16_t tbl2013 = vld1q_u8(kPerm2013);
  const uint8x16_t tbl_zw = vld1q_u8(kZeroW);
#endif
  for (uint32_t i = 0; i < bone_count; ++i) {
    if (i + 1u < bone_count) {
      const uint32_t next_idx = remap[i + 1u];
      if (next_idx != 0xFFu) {
        __builtin_prefetch(qst + next_idx * 48u, 0, 3);
        __builtin_prefetch(bind + next_idx * 64u, 0, 3);
      }
    }
    const uint32_t idx = remap[i];
    if (idx == 0xFFu) {
      out[i].r[0] = VSet(1.0f, 0.0f, 0.0f, 0.0f);
      out[i].r[1] = VSet(0.0f, 1.0f, 0.0f, 0.0f);
      out[i].r[2] = VSet(0.0f, 0.0f, 1.0f, 0.0f);
      out[i].r[3] = VSet(0.0f, 0.0f, 0.0f, 1.0f);
      continue;
    }
    const Vec4 t_raw = LoadBE4(qst + idx * 48u);
    const Vec4 q = LoadBE4(qst + idx * 48u + 16u);
#if defined(__aarch64__)
    const float32x4_t twoq = vaddq_f32(q.v, q.v);
    const float32x4_t v6 =
        vreinterpretq_f32_u8(vqtbl1q_u8(vreinterpretq_u8_f32(q.v), tbl1203));
    const float32x4_t v8 =
        vreinterpretq_f32_u8(vqtbl1q_u8(vreinterpretq_u8_f32(q.v), tbl2013));
    const float32x4_t tq48 =
        vreinterpretq_f32_u8(vqtbl1q_u8(vreinterpretq_u8_f32(twoq), tbl1203));
    const float32x4_t tq80 =
        vreinterpretq_f32_u8(vqtbl1q_u8(vreinterpretq_u8_f32(twoq), tbl2013));
    const float32x4_t qw_v = vdupq_laneq_f32(q.v, 3);
    const Vec4 v25 = VMul({v6}, {twoq});
    const Vec4 v26 = VMul({tq48}, {qw_v});
    const Vec4 v27 = VNmsub({v6}, {tq48}, VSplat(1.0f));
    const Vec4 v10_d =
        VNmsub({tq80}, {qw_v}, v25); // [2xy-2zw, 2yz-2xw, 2zx-2yw, ...]
    const Vec4 v11_d =
        VMadd({v8}, {twoq}, v26); // [2xz+2yw, 2yx+2zw, 2zy+2xw, ...]
    const Vec4 v13_d =
        VNmsub({v8}, {tq80}, v27); // [1-2(yy+zz), 1-2(zz+xx), 1-2(xx+yy), ...]
    // Permute 3x3 transpose rows in SIMD registers:
    // r0 = [d0, p1, m2, 0], r1 = [m0, d1, p2, 0], r2 = [p0, m1, d2, 0].
    float32x4_t row0 = vsetq_lane_f32(vgetq_lane_f32(v11_d.v, 1), v13_d.v, 1);
    row0 = vsetq_lane_f32(vgetq_lane_f32(v10_d.v, 2), row0, 2);
    float32x4_t row1 = vsetq_lane_f32(vgetq_lane_f32(v10_d.v, 0), v13_d.v, 0);
    row1 = vsetq_lane_f32(vgetq_lane_f32(v11_d.v, 2), row1, 2);
    float32x4_t row2 = vsetq_lane_f32(vgetq_lane_f32(v11_d.v, 0), v13_d.v, 0);
    row2 = vsetq_lane_f32(vgetq_lane_f32(v10_d.v, 1), row2, 1);
    const Vec4 r0 = {
        vreinterpretq_f32_u8(vqtbl1q_u8(vreinterpretq_u8_f32(row0), tbl_zw))};
    const Vec4 r1 = {
        vreinterpretq_f32_u8(vqtbl1q_u8(vreinterpretq_u8_f32(row1), tbl_zw))};
    const Vec4 r2 = {
        vreinterpretq_f32_u8(vqtbl1q_u8(vreinterpretq_u8_f32(row2), tbl_zw))};
    const Vec4 r3 = {vsetq_lane_f32(1.0f, t_raw.v, 3)};
#else
    const Vec4 twoq = VAdd(q, q);
    const float qw = q.f[3];
    const Vec4 v6 = {{q.f[1], q.f[2], q.f[0], qw}};
    const Vec4 v8 = {{q.f[2], q.f[0], q.f[1], qw}};
    const Vec4 tq48 = {{twoq.f[1], twoq.f[2], twoq.f[0], twoq.f[3]}};
    const Vec4 tq80 = {{twoq.f[2], twoq.f[0], twoq.f[1], twoq.f[3]}};
    const Vec4 v25 = VMadd(v6, twoq, VZero());
    const Vec4 v26 = VMadd(tq48, VSplat(qw), VZero());
    const Vec4 v27 = VNmsub(v6, tq48, VSplat(1.0f));
    const Vec4 v10_d = VNmsub(tq80, VSplat(qw), v25);
    const Vec4 v11_d = VMadd(v8, twoq, v26);
    const Vec4 v13_d = VNmsub(v8, tq80, v27);
    const Vec4 r0 = {{v13_d.f[0], v11_d.f[1], v10_d.f[2], 0.0f}};
    const Vec4 r1 = {{v10_d.f[0], v13_d.f[1], v11_d.f[2], 0.0f}};
    const Vec4 r2 = {{v11_d.f[0], v10_d.f[1], v13_d.f[2], 0.0f}};
    const Vec4 r3 = {{t_raw.f[0], t_raw.f[1], t_raw.f[2], 1.0f}};
#endif
    const uint8_t *bp = bind + idx * 64u;
    for (int k = 0; k < 4; ++k) {
      const Vec4 b = LoadBE4(bp + k * 16);
      Vec4 acc = VMulLaneFirst<0>(r0, b);
      acc = VMulLane<1>(acc, r1, b);
      acc = VMulLane<2>(acc, r2, b);
      acc = VMulLane<3>(acc, r3, b);
      out[i].r[k] = acc;
    }
  }
}

#if defined(__aarch64__)
struct SkinPackConst {
  float32x4_t c4096;
  float32x4_t c127_5;
  float32x4_t nscl;
  uint32x4_t nmask;
  int32x4_t nshl;
  float32x4_t neg1;
  float32x4_t pos1;
};

[[gnu::always_inline]] inline SkinPackConst MakeSkinPackConst() {
  static constexpr uint32_t kNrmPackMask[4] = {0x7FFu, 0x7FFu, 0x3FFu, 0u};
  static constexpr int32_t kNrmPackShl[4] = {0, 11, 22, 0};
  const float scl[4] = {ScaleConst(0x447FC000u), ScaleConst(0x447FC000u),
                        ScaleConst(0x43FF8000u), 0.0f};
  return {
      vdupq_n_f32(4096.0f),    vdupq_n_f32(127.5f),    vld1q_f32(scl),
      vld1q_u32(kNrmPackMask), vld1q_s32(kNrmPackShl), vdupq_n_f32(-1.0f),
      vdupq_n_f32(1.0f),
  };
}

[[gnu::always_inline]] inline void
StoreSkinnedVertexFast(uint8_t *dst, Vec4 pos, Vec4 nrm, Vec4 tan, float pos_w,
                       float tan_w_sgn, const SkinPackConst &pk) {
  const float32x4_t pv = vsetq_lane_f32(pos_w, pos.v, 3);
  const int16x4_t ps16 = vqmovn_s32(vcvtq_s32_f32(vmulq_f32(pv, pk.c4096)));
  const uint8x8_t pos_be8 = vrev16_u8(vreinterpret_u8_s16(ps16));

  const float32x4_t nc = vminnmq_f32(vmaxnmq_f32(nrm.v, pk.neg1), pk.pos1);
  const int32x4_t ni = vcvtnq_s32_f32(vmulq_f32(pk.nscl, nc));
  const uint32x4_t nu_shifted =
      vshlq_u32(vandq_u32(vreinterpretq_u32_s32(ni), pk.nmask), pk.nshl);
  uint32x2_t np = vorr_u32(vget_low_u32(nu_shifted), vget_high_u32(nu_shifted));
  np = vpadd_u32(np, np);
  const uint32x2_t n_be =
      vreinterpret_u32_u8(vrev32_u8(vreinterpret_u8_u32(np)));

  const float32x4_t tc = vminnmq_f32(vmaxnmq_f32(tan.v, pk.neg1), pk.pos1);
  const float32x4_t tw = vsetq_lane_f32(tan_w_sgn, tc, 3);
#if defined(REX_VMX_FUSED_MADD)
  const float32x4_t ts = vfmaq_f32(pk.c127_5, tw, pk.c127_5);
#else
  const float32x4_t ts = vaddq_f32(vmulq_f32(tw, pk.c127_5), pk.c127_5);
#endif
  const uint16x4_t tu16 = vqmovn_u32(vcvtnq_u32_f32(ts));
  const uint8x8_t tu8 = vqmovn_u16(vcombine_u16(tu16, tu16));
  const uint32x2_t t_be = vreinterpret_u32_u8(vrev32_u8(tu8));
  const uint32x2_t nt_be = vzip1_u32(n_be, t_be);
  vst1q_u8(dst, vcombine_u8(pos_be8, vreinterpret_u8_u32(nt_be)));
}
#endif

[[gnu::always_inline]] inline void StoreSkinnedVertex(uint8_t *dst, Vec4 pos,
                                                      Vec4 nrm, Vec4 tan,
                                                      float pos_w,
                                                      float tan_w_sgn) {
#if defined(__aarch64__)
  StoreSkinnedVertexFast(dst, pos, nrm, tan, pos_w, tan_w_sgn,
                         MakeSkinPackConst());
#else
  const Vec4 pv = {{pos.f[0], pos.f[1], pos.f[2], pos_w}};
  const Vec4 pm = VMul(pv, VSplat(4096.0f));
  const simde__m128i ps32 = rex::ppc::simde_mm_vctsxs(simde_mm_loadu_ps(pm.f));
  const simde__m128i ps16 = simde_mm_packs_epi32(ps32, ps32);
  int16_t s16[8];
  simde_mm_storeu_si128(reinterpret_cast<simde__m128i *>(s16), ps16);
  const Vec4 nc = VClampSignedUnit(nrm);
  const Vec4 ns = VMadd(VSet(ScaleConst(0x447FC000u), ScaleConst(0x447FC000u),
                             ScaleConst(0x43FF8000u), 0.0f),
                        nc, VZero());
  const Vec4 nr = VRoundEven(ns);
  const simde__m128i ni = rex::ppc::simde_mm_vctsxs(simde_mm_loadu_ps(nr.f));
  int32_t iv[4];
  simde_mm_storeu_si128(reinterpret_cast<simde__m128i *>(iv), ni);
  const uint32_t packed_n = (uint32_t(iv[2]) << 22) |
                            ((uint32_t(iv[1]) & 0x7FFu) << 11) |
                            (uint32_t(iv[0]) & 0x7FFu);
  const Vec4 tc = VClampSignedUnit(tan);
  const Vec4 tw = {{tc.f[0], tc.f[1], tc.f[2], tan_w_sgn}};
  const Vec4 ts = VMadd(tw, VSplat(127.5f), VSplat(127.5f));
  const Vec4 tr = VRoundEven(ts);
  const simde__m128i tu32 = rex::ppc::simde_mm_vctuxs(simde_mm_loadu_ps(tr.f));
  const simde__m128i tu16 = simde_mm_packus_epi32(tu32, tu32);
  const simde__m128i tu8 = simde_mm_packus_epi16(tu16, tu16);
  uint8_t tb[16];
  simde_mm_storeu_si128(reinterpret_cast<simde__m128i *>(tb), tu8);
  const uint32_t w0 = (uint32_t(uint16_t(s16[0])) << 16) | uint16_t(s16[1]);
  const uint32_t w1 = (uint32_t(uint16_t(s16[2])) << 16) | uint16_t(s16[3]);
  const uint32_t be0 = __builtin_bswap32(w0), be1 = __builtin_bswap32(w1),
                 be2 = __builtin_bswap32(packed_n);
  std::memcpy(dst + 0, &be0, 4);
  std::memcpy(dst + 4, &be1, 4);
  std::memcpy(dst + 8, &be2, 4);
  dst[12] = tb[3];
  dst[13] = tb[2];
  dst[14] = tb[1];
  dst[15] = tb[0];
#endif
}

[[gnu::always_inline]] inline void
EvalTanBufAcc(const uint8_t *tan_ptr, const uint8_t idx[4], const uint8_t wb[4],
              const Vec4 &wv, Vec4 &acc0, Vec4 &acc1) {
  acc0 = VZero();
  acc1 = VZero();
#if defined(__aarch64__)
  auto add_term = [&](uint8_t k_wb, uint8_t k_idx, int kLane) {
    if (k_wb) {
      const Vec4 t0 = LoadBE4(tan_ptr + k_idx * 32u);
      const Vec4 t1 = LoadBE4(tan_ptr + k_idx * 32u + 16u);
#if defined(REX_VMX_FUSED_MADD)
      acc0.v = vfmaq_laneq_f32(acc0.v, t0.v, wv.v, kLane);
      acc1.v = vfmaq_laneq_f32(acc1.v, t1.v, wv.v, kLane);
#else
      acc0.v = vaddq_f32(acc0.v, vmulq_laneq_f32(t0.v, wv.v, kLane));
      acc1.v = vaddq_f32(acc1.v, vmulq_laneq_f32(t1.v, wv.v, kLane));
#endif
    }
  };
  if (wb[3]) {
    acc0 = LoadBE4(tan_ptr + idx[3] * 32u);
    acc1 = LoadBE4(tan_ptr + idx[3] * 32u + 16u);
    acc0.v = vmulq_laneq_f32(acc0.v, wv.v, 3);
    acc1.v = vmulq_laneq_f32(acc1.v, wv.v, 3);
  }
  add_term(wb[2], idx[2], 2);
  add_term(wb[1], idx[1], 1);
  add_term(wb[0], idx[0], 0);
#else
  if (wb[3]) {
    acc0 = VMadd(LoadBE4(tan_ptr + idx[3] * 32u), VSplat(wv.f[3]), acc0);
    acc1 = VMadd(LoadBE4(tan_ptr + idx[3] * 32u + 16u), VSplat(wv.f[3]), acc1);
  }
  if (wb[2]) {
    acc0 = VMadd(LoadBE4(tan_ptr + idx[2] * 32u), VSplat(wv.f[2]), acc0);
    acc1 = VMadd(LoadBE4(tan_ptr + idx[2] * 32u + 16u), VSplat(wv.f[2]), acc1);
  }
  if (wb[1]) {
    acc0 = VMadd(LoadBE4(tan_ptr + idx[1] * 32u), VSplat(wv.f[1]), acc0);
    acc1 = VMadd(LoadBE4(tan_ptr + idx[1] * 32u + 16u), VSplat(wv.f[1]), acc1);
  }
  if (wb[0]) {
    acc0 = VMadd(LoadBE4(tan_ptr + idx[0] * 32u), VSplat(wv.f[0]), acc0);
    acc1 = VMadd(LoadBE4(tan_ptr + idx[0] * 32u + 16u), VSplat(wv.f[0]), acc1);
  }
#endif
}

[[gnu::always_inline]] inline Vec4 FinishTanBuf(Vec4 acc0, Vec4 acc1,
                                                Vec4 nrm_in) {
#if defined(__aarch64__)
  const uint32x4_t sign_mask = vcgtq_f32(vdupq_n_f32(0.0f), nrm_in.v);
  const uint32x4_t neg_acc1 =
      vorrq_u32(vreinterpretq_u32_f32(acc1.v), vdupq_n_u32(0x80000000u));
  const float32x4_t sel = vreinterpretq_f32_u32(
      vbslq_u32(sign_mask, neg_acc1, vreinterpretq_u32_f32(acc0.v)));
  return {vmulq_f32(sel, nrm_in.v)};
#else
  Vec4 sel;
  for (int i = 0; i < 4; ++i) {
    if (0.0f > nrm_in.f[i]) {
      uint32_t u;
      std::memcpy(&u, &acc1.f[i], 4);
      u |= 0x80000000u;
      std::memcpy(&sel.f[i], &u, 4);
    } else {
      sel.f[i] = acc0.f[i];
    }
  }
  return VMul(sel, nrm_in);
#endif
}

template <bool kHasExtra, bool kHasTan, bool kMorphActive>
[[gnu::always_inline]] inline void
RunVertexLoop(uint8_t *__restrict dst, const uint8_t *__restrict src_v,
              const uint8_t *__restrict src_w, const uint8_t *__restrict src_e,
              const uint8_t *__restrict tan_ptr, const BoneMat *__restrict mats,
              uint32_t vertex_count, uint32_t bone_count, float morph_weight) {
  const float inv127_5 = ScaleConst(0x3C008081u);
  const float inv255 = ScaleConst(0x3B808081u);
  const float inv511 = ScaleConst(0x3B004020u);
  const float inv1023 = ScaleConst(0x3A802008u);
  const Vec4 inv_dec = VSet(inv1023, inv1023, inv511, 0.0f);
  const Vec4 c127_5 = VSplat(127.5f);
  const Vec4 scale_dp = VSplat(inv511 * morph_weight);
  const Vec4 scale_dn = VSplat(inv127_5 * morph_weight);
  const uint32_t max_bone = (bone_count < 256u) ? bone_count : 255u;

#if defined(__aarch64__)
  static constexpr uint8_t kDposTbl[16] = {3, 0, 0, 0, 2, 0, 0, 0,
                                           1, 0, 0, 0, 8, 0, 0, 0};
  static constexpr uint8_t kDnrmTbl[16] = {7, 4, 4, 4, 6, 4, 4, 4,
                                           5, 4, 4, 4, 8, 0, 0, 0};
  static constexpr uint8_t kPermN78[16] = {8, 9, 10, 11, 0,  1,  2,  3,
                                           4, 5, 6,  7,  12, 13, 14, 15};
  static constexpr uint8_t kPermN9c[16] = {4, 5, 6, 7, 8,  9,  10, 11,
                                           0, 1, 2, 3, 12, 13, 14, 15};
  static constexpr int32_t kNrmShl[4] = {21, 10, 0, 0};
  static constexpr int32_t kNrmSar[4] = {-21, -21, -22, 0};
  const uint8x16_t tbl_dpos = vld1q_u8(kDposTbl);
  const uint8x16_t tbl_dnrm = vld1q_u8(kDnrmTbl);
  const uint8x16_t tbl_n78 = vld1q_u8(kPermN78);
  const uint8x16_t tbl_n9c = vld1q_u8(kPermN9c);
  const int32x4_t nrm_shl = vld1q_s32(kNrmShl);
  const int32x4_t nrm_sar = vld1q_s32(kNrmSar);
  const float32x4_t v_inv127_5 = vdupq_n_f32(inv127_5);
  const float32x4_t v_inv255 = vdupq_n_f32(inv255);
#else
  (void)scale_dp;
  (void)scale_dn;
#endif

  bool has_cached = false;
  uint64_t cached_wp64 = 0ull;
  BoneMat cached_mat{};
  Vec4 cached_tan0{}, cached_tan1{};
  uint32_t cached_s_idx = ~0u;
  Vec4 cached_s_tan0{}, cached_s_tan1{};

  const uint8_t *vp = src_v;
  const uint8_t *wp = src_w;
  const uint8_t *ep = src_e;
  uint8_t *dp = dst;
#if defined(__aarch64__)
  const SkinPackConst pack_const = MakeSkinPackConst();
#endif

  for (uint32_t v = 0; v < vertex_count;
       ++v, vp += 16, wp += 8, ep += 8, dp += 16) {
    if ((v & 3u) == 0u) {
      __builtin_prefetch(vp + 256, 0, 3);
      __builtin_prefetch(wp + 128, 0, 3);
      if constexpr (kMorphActive)
        __builtin_prefetch(ep + 128, 0, 3);
    }

    uint64_t wp64;
    std::memcpy(&wp64, wp, 8);
    const uint8_t wb0 = uint8_t(wp64 >> 32);

    // Unpack position, tangent, and normal from a single 16-byte load.
#if defined(__aarch64__)
    const uint8x16_t v16 = vld1q_u8(vp);
    const uint8x16_t v16_rev = vrev32q_u8(v16);
    const int16x4_t pos16 = vreinterpret_s16_u8(vrev16_u8(vget_low_u8(v16)));
    const float32x4_t pos_f =
        vmulq_n_f32(vcvtq_f32_s32(vmovl_s16(pos16)), 1.0f / 4096.0f);
    Vec4 pos_in = {vsetq_lane_f32(1.0f, pos_f, 3)};

    const uint8x8_t hi8_rev = vget_high_u8(v16_rev);
    const uint32x4_t tu32 = vmovl_u16(vget_high_u16(vmovl_u8(hi8_rev)));
    Vec4 tan_raw = {
        vmulq_f32(vsubq_f32(vcvtq_f32_u32(tu32), c127_5.v), v_inv127_5)};
    const float tw_val = vgetq_lane_f32(tan_raw.v, 3);

    const int32x4_t nw_v = vdupq_laneq_s32(vreinterpretq_s32_u8(v16_rev), 2);
    const int32x4_t ni_v = vshlq_s32(vshlq_s32(nw_v, nrm_shl), nrm_sar);
    // inv_dec.v lane 3 is 0.0f so lane 3 output is guaranteed 0.0f.
    Vec4 nrm_in = {vmulq_f32(vcvtq_f32_s32(ni_v), inv_dec.v)};
#else
    Vec4 pos_in =
        VSet(float(int16_t(ReadBE16(vp + 0))) * (1.0f / 4096.0f),
             float(int16_t(ReadBE16(vp + 2))) * (1.0f / 4096.0f),
             float(int16_t(ReadBE16(vp + 4))) * (1.0f / 4096.0f), 1.0f);

    const Vec4 b15_12 =
        VSet(float(vp[15]), float(vp[14]), float(vp[13]), float(vp[12]));
    Vec4 tan_raw = VMul(VSub(b15_12, c127_5), VSplat(inv127_5));
    const float tw_val = tan_raw.f[3];

    const uint32_t nw = ReadBE32(vp + 8);
    const int32_t nx_i = int32_t(nw << 21) >> 21;
    const int32_t ny_i = int32_t(nw << 10) >> 21;
    const int32_t nz_i = int32_t(nw) >> 22;
    Vec4 nrm_in =
        VMul(VSet(float(nx_i), float(ny_i), float(nz_i), 0.0f), inv_dec);
#endif
    const float tan_w_sgn = (0.0f > tw_val) ? -1.0f : 1.0f;

    Vec4 tan_in;
    if constexpr (!kHasExtra) {
#if defined(__aarch64__)
      tan_in = {vsetq_lane_f32(0.0f, tan_raw.v, 3)};
#else
      tan_in = {{tan_raw.f[0], tan_raw.f[1], tan_raw.f[2], 0.0f}};
#endif
    } else {
      if constexpr (kMorphActive) {
#if defined(__aarch64__)
        const uint8x8_t e8 = vld1_u8(ep);
        const uint8x16_t e16 = vcombine_u8(e8, vdup_n_u8(0x7Fu));
        const uint32x4_t dp_u32 =
            vreinterpretq_u32_u8(vqtbl1q_u8(e16, tbl_dpos));
        const uint32x4_t dn_u32 =
            vreinterpretq_u32_u8(vqtbl1q_u8(e16, tbl_dnrm));
        const Vec4 dpos = VMul(VSub({vcvtq_f32_u32(dp_u32)}, c127_5), scale_dp);
        const Vec4 dn = VMul(VSub({vcvtq_f32_u32(dn_u32)}, c127_5), scale_dn);
#else
        const uint32_t dpx_u = (uint32_t(ep[0]) * 0x01010100u) | ep[3];
        const uint32_t dpy_u = (uint32_t(ep[0]) * 0x01010100u) | ep[2];
        const uint32_t dpz_u = (uint32_t(ep[0]) * 0x01010100u) | ep[1];
        const uint32_t dpw_u = (uint32_t(ep[0]) * 0x01010100u) | 0x7Fu;
        const Vec4 dpos = VMul(
            VSub(VSet(float(dpx_u), float(dpy_u), float(dpz_u), float(dpw_u)),
                 c127_5),
            scale_dp);
        const uint32_t dnx_u = (uint32_t(ep[4]) * 0x01010100u) | ep[7];
        const uint32_t dny_u = (uint32_t(ep[4]) * 0x01010100u) | ep[6];
        const uint32_t dnz_u = (uint32_t(ep[4]) * 0x01010100u) | ep[5];
        const uint32_t dnw_u = (uint32_t(ep[0]) * 0x01010100u) | 0x7Fu;
        const Vec4 dn = VMul(
            VSub(VSet(float(dnx_u), float(dny_u), float(dnz_u), float(dnw_u)),
                 c127_5),
            scale_dn);
#endif
        pos_in = VAdd(pos_in, dpos);
        nrm_in = VAdd(nrm_in, dn);
      }

      const Vec4 nunit =
          VMul(nrm_in, VSplat(RsqrtScalar(Dp3Scalar(nrm_in, nrm_in))));
#if defined(__aarch64__)
      const Vec4 tan_base = {vsetq_lane_f32(0.0f, tan_raw.v, 3)};
      const Vec4 n78 = {vreinterpretq_f32_u8(
          vqtbl1q_u8(vreinterpretq_u8_f32(nunit.v), tbl_n78))};
      const Vec4 n9c = {vreinterpretq_f32_u8(
          vqtbl1q_u8(vreinterpretq_u8_f32(nunit.v), tbl_n9c))};
#else
      const Vec4 tan_base = {{tan_raw.f[0], tan_raw.f[1], tan_raw.f[2], 0.0f}};
      const Vec4 n78 = {{nunit.f[2], nunit.f[0], nunit.f[1], nunit.f[3]}};
      const Vec4 n9c = {{nunit.f[1], nunit.f[2], nunit.f[0], nunit.f[3]}};
#endif
      const Vec4 nt = VSplat(Dp3Scalar(nunit, tan_base));
      const Vec4 proj = VNmsub(nt, n9c, VMul(nt, n78));
      const Vec4 t_sub = VSub(tan_base, proj);
      tan_in = VMul(t_sub, VSplat(RsqrtScalar(Dp3Scalar(t_sub, t_sub))));
      nrm_in = nunit;
    }

    auto skin3 = [](const BoneMat &m, Vec4 vec) {
      Vec4 t = VMulLaneFirst<0>(m.r[0], vec);
      t = VMulLane<1>(t, m.r[1], vec);
      return VMulLane<2>(t, m.r[2], vec);
    };
    auto skin4 = [](const BoneMat &m, Vec4 vec) {
      Vec4 t = VMulLaneFirst<0>(m.r[0], vec);
      t = VMulLane<1>(t, m.r[1], vec);
      t = VMulLane<2>(t, m.r[2], vec);
      return VMulLane<3>(t, m.r[3], vec);
    };

    float pos_w = 0.0f;
    Vec4 out_n, out_t, out_p;
    if ((wp64 & 0xFFFFFF0000000000ull) == 0ull) {
      const uint32_t i0 = uint32_t(uint8_t(wp64));
      const uint8_t idx0 = uint8_t(i0 < max_bone ? i0 : max_bone);
      if constexpr (kHasTan) {
        if (wb0) {
          if (idx0 != cached_s_idx) {
            cached_s_idx = idx0;
            cached_s_tan0 = LoadBE4(tan_ptr + idx0 * 32u);
            cached_s_tan1 = LoadBE4(tan_ptr + idx0 * 32u + 16u);
          }
          const float w0 = float(wb0) * inv255;
          const Vec4 vw0 = VSplat(w0);
          Vec4 t0 = VMul(cached_s_tan0, vw0);
          Vec4 t1 = VMul(cached_s_tan1, vw0);
          const Vec4 prod = FinishTanBuf(t0, t1, nrm_in);
          pos_w = Dp3Scalar(prod, VSplat(1.0f));
        }
      }
      const BoneMat &m = mats[idx0];
      out_n = skin3(m, nrm_in);
      out_t = skin3(m, tan_in);
      out_p = skin4(m, pos_in);
      if (wb0 != 255u) {
        const Vec4 vw = VSplat(float(wb0) * inv255);
        out_n = VMul(out_n, vw);
        out_t = VMul(out_t, vw);
        out_p = VMul(out_p, vw);
      }
    } else {
      if (!has_cached || wp64 != cached_wp64) {
        const uint32_t i0 = uint32_t(uint8_t(wp64));
        const uint32_t i1 = uint32_t(uint8_t(wp64 >> 8));
        const uint32_t i2 = uint32_t(uint8_t(wp64 >> 16));
        const uint32_t i3 = uint32_t(uint8_t(wp64 >> 24));
        const uint8_t idx[4] = {
            uint8_t(i0 < max_bone ? i0 : max_bone),
            uint8_t(i1 < max_bone ? i1 : max_bone),
            uint8_t(i2 < max_bone ? i2 : max_bone),
            uint8_t(i3 < max_bone ? i3 : max_bone),
        };
        const uint8_t wb1 = uint8_t(wp64 >> 40);
        const uint8_t wb2 = uint8_t(wp64 >> 48);
        const uint8_t wb3 = uint8_t(wp64 >> 56);
#if defined(__aarch64__)
        const uint32_t w32 = uint32_t(wp64 >> 32);
        const uint16x8_t w16 = vmovl_u8(vreinterpret_u8_u32(vdup_n_u32(w32)));
        const uint32x4_t w_u32 = vmovl_u16(vget_low_u16(w16));
        const Vec4 wv = {vmulq_f32(vcvtq_f32_u32(w_u32), v_inv255)};
        if constexpr (kHasTan) {
          const uint8_t wb[4] = {wb0, wb1, wb2, wb3};
          EvalTanBufAcc(tan_ptr, idx, wb, wv, cached_tan0, cached_tan1);
        }
        const BoneMat &m0 = mats[idx[0]];
        const BoneMat &m1 = mats[idx[1]];
        for (int r = 0; r < 4; ++r) {
          float32x4_t mr = vmulq_laneq_f32(m0.r[r].v, wv.v, 0);
#if defined(REX_VMX_FUSED_MADD)
          mr = vfmaq_laneq_f32(mr, m1.r[r].v, wv.v, 1);
#else
          mr = vaddq_f32(mr, vmulq_laneq_f32(m1.r[r].v, wv.v, 1));
#endif
          cached_mat.r[r].v = mr;
        }
        if (wb2 | wb3) {
          if (wb2) {
            const BoneMat &m2 = mats[idx[2]];
            for (int r = 0; r < 4; ++r) {
#if defined(REX_VMX_FUSED_MADD)
              cached_mat.r[r].v =
                  vfmaq_laneq_f32(cached_mat.r[r].v, m2.r[r].v, wv.v, 2);
#else
              cached_mat.r[r].v = vaddq_f32(
                  cached_mat.r[r].v, vmulq_laneq_f32(m2.r[r].v, wv.v, 2));
#endif
            }
          }
          if (wb3) {
            const BoneMat &m3 = mats[idx[3]];
            for (int r = 0; r < 4; ++r) {
#if defined(REX_VMX_FUSED_MADD)
              cached_mat.r[r].v =
                  vfmaq_laneq_f32(cached_mat.r[r].v, m3.r[r].v, wv.v, 3);
#else
              cached_mat.r[r].v = vaddq_f32(
                  cached_mat.r[r].v, vmulq_laneq_f32(m3.r[r].v, wv.v, 3));
#endif
            }
          }
        }
#else
        const Vec4 wv = {{float(wb0) * inv255, float(wb1) * inv255,
                          float(wb2) * inv255, float(wb3) * inv255}};
        if constexpr (kHasTan) {
          const uint8_t wb[4] = {wb0, wb1, wb2, wb3};
          EvalTanBufAcc(tan_ptr, idx, wb, wv, cached_tan0, cached_tan1);
        }
        const Vec4 w0v = VSplat(wv.f[0]);
        const Vec4 w1v = VSplat(wv.f[1]);
        for (int r = 0; r < 4; ++r) {
          cached_mat.r[r] =
              VMadd(mats[idx[1]].r[r], w1v, VMul(mats[idx[0]].r[r], w0v));
        }
        if (wb2) {
          const Vec4 w2v = VSplat(wv.f[2]);
          for (int r = 0; r < 4; ++r)
            cached_mat.r[r] = VMadd(mats[idx[2]].r[r], w2v, cached_mat.r[r]);
        }
        if (wb3) {
          const Vec4 w3v = VSplat(wv.f[3]);
          for (int r = 0; r < 4; ++r)
            cached_mat.r[r] = VMadd(mats[idx[3]].r[r], w3v, cached_mat.r[r]);
        }
#endif
        cached_wp64 = wp64;
        has_cached = true;
      }
      if constexpr (kHasTan) {
        const Vec4 prod = FinishTanBuf(cached_tan0, cached_tan1, nrm_in);
        pos_w = Dp3Scalar(prod, VSplat(1.0f));
      }
      out_n = skin3(cached_mat, nrm_in);
      out_t = skin3(cached_mat, tan_in);
      out_p = skin4(cached_mat, pos_in);
    }

#if defined(__aarch64__)
    StoreSkinnedVertexFast(dp, out_p, out_n, out_t, pos_w, tan_w_sgn,
                           pack_const);
#else
    StoreSkinnedVertex(dp, out_p, out_n, out_t, pos_w, tan_w_sgn);
#endif
  }
}

#if defined(__aarch64__)
[[gnu::noinline, gnu::noclone]] inline void
MorphUnpackChunk(const uint8_t *__restrict vp, const uint8_t *__restrict ep,
                 Vec4 *__restrict pos_buf, Vec4 *__restrict nrm_buf,
                 Vec4 *__restrict tan_buf, float *__restrict tanw_buf,
                 uint32_t count, float morph_weight) {
  const float inv127_5 = ScaleConst(0x3C008081u);
  const float inv511 = ScaleConst(0x3B004020u);
  const float inv1023 = ScaleConst(0x3A802008u);
  const Vec4 inv_dec = VSet(inv1023, inv1023, inv511, 0.0f);
  const Vec4 c127_5 = VSplat(127.5f);
  const Vec4 scale_dp = VSplat(inv511 * morph_weight);
  const Vec4 scale_dn = VSplat(inv127_5 * morph_weight);

  static constexpr uint8_t kDposTbl[16] = {3, 0, 0, 0, 2, 0, 0, 0,
                                           1, 0, 0, 0, 8, 0, 0, 0};
  static constexpr uint8_t kDnrmTbl[16] = {7, 4, 4, 4, 6, 4, 4, 4,
                                           5, 4, 4, 4, 8, 0, 0, 0};
  static constexpr int32_t kNrmShl[4] = {21, 10, 0, 0};
  static constexpr int32_t kNrmSar[4] = {-21, -21, -22, 0};
  const uint8x16_t tbl_dpos = vld1q_u8(kDposTbl);
  const uint8x16_t tbl_dnrm = vld1q_u8(kDnrmTbl);
  const int32x4_t nrm_shl = vld1q_s32(kNrmShl);
  const int32x4_t nrm_sar = vld1q_s32(kNrmSar);
  const float32x4_t v_inv127_5 = vdupq_n_f32(inv127_5);
  const float32x4_t v_zero = vdupq_n_f32(0.0f);
  const uint32x4_t v_one_u = vdupq_n_u32(1u);
  const uint32x4_t v_fin_lim = vdupq_n_u32(0x7F7FFFFFu);

  auto rsqrt4 = [&](float32x4_t x) -> float32x4_t {
    const float32x4_t e0 = vrsqrteq_f32(x);
    const float32x4_t e1 = vmulq_f32(e0, vrsqrtsq_f32(vmulq_f32(x, e0), e0));
    const uint32x4_t xv = vreinterpretq_u32_f32(x);
    const uint32x4_t mask = vcltq_u32(vsubq_u32(xv, v_one_u), v_fin_lim);
    return vbslq_f32(mask, e1, e0);
  };

  for (uint32_t v = 0; v < count; v += 4u, vp += 64, ep += 32, pos_buf += 4,
                nrm_buf += 4, tan_buf += 4, tanw_buf += 4) {
    __builtin_prefetch(vp + 128, 0, 3);
    __builtin_prefetch(ep + 64, 0, 3);

    float32x4_t nrm_arr[4];
    float32x4_t tan_arr[4];
    for (int k = 0; k < 4; ++k) {
      const uint8x16_t v16 = vld1q_u8(vp + k * 16);
      const uint8x16_t v16_rev = vrev32q_u8(v16);
      const int16x4_t pos16 = vreinterpret_s16_u8(vrev16_u8(vget_low_u8(v16)));
      const float32x4_t pos_f =
          vmulq_n_f32(vcvtq_f32_s32(vmovl_s16(pos16)), 1.0f / 4096.0f);
      Vec4 p = {vsetq_lane_f32(1.0f, pos_f, 3)};

      const uint8x8_t hi8_rev = vget_high_u8(v16_rev);
      const uint32x4_t tu32 = vmovl_u16(vget_high_u16(vmovl_u8(hi8_rev)));
      const float32x4_t tan_raw =
          vmulq_f32(vsubq_f32(vcvtq_f32_u32(tu32), c127_5.v), v_inv127_5);
      const float tw_val = vgetq_lane_f32(tan_raw, 3);
      tanw_buf[k] = (0.0f > tw_val) ? -1.0f : 1.0f;
      tan_arr[k] = vsetq_lane_f32(0.0f, tan_raw, 3);

      const int32x4_t nw_v = vdupq_laneq_s32(vreinterpretq_s32_u8(v16_rev), 2);
      const int32x4_t ni_v = vshlq_s32(vshlq_s32(nw_v, nrm_shl), nrm_sar);
      Vec4 n = {vmulq_f32(vcvtq_f32_s32(ni_v), inv_dec.v)};

      const uint8x8_t e8 = vld1_u8(ep + k * 8);
      const uint8x16_t e16 = vcombine_u8(e8, vdup_n_u8(0x7Fu));
      const uint32x4_t dp_u32 = vreinterpretq_u32_u8(vqtbl1q_u8(e16, tbl_dpos));
      const uint32x4_t dn_u32 = vreinterpretq_u32_u8(vqtbl1q_u8(e16, tbl_dnrm));
      const Vec4 dpos = VMul(VSub({vcvtq_f32_u32(dp_u32)}, c127_5), scale_dp);
      const Vec4 dn = VMul(VSub({vcvtq_f32_u32(dn_u32)}, c127_5), scale_dn);
      pos_buf[k] = VAdd(p, dpos);
      nrm_arr[k] = VAdd(n, dn).v;
    }

    const float32x4_t nt01_lo = vtrn1q_f32(nrm_arr[0], nrm_arr[1]);
    const float32x4_t nt23_lo = vtrn1q_f32(nrm_arr[2], nrm_arr[3]);
    const float32x4_t nt01_hi = vtrn2q_f32(nrm_arr[0], nrm_arr[1]);
    const float32x4_t nt23_hi = vtrn2q_f32(nrm_arr[2], nrm_arr[3]);
    const float32x4_t Nx =
        vcombine_f32(vget_low_f32(nt01_lo), vget_low_f32(nt23_lo));
    const float32x4_t Ny =
        vcombine_f32(vget_low_f32(nt01_hi), vget_low_f32(nt23_hi));
    const float32x4_t Nz =
        vcombine_f32(vget_high_f32(nt01_lo), vget_high_f32(nt23_lo));

    const float32x4_t tt01_lo = vtrn1q_f32(tan_arr[0], tan_arr[1]);
    const float32x4_t tt23_lo = vtrn1q_f32(tan_arr[2], tan_arr[3]);
    const float32x4_t tt01_hi = vtrn2q_f32(tan_arr[0], tan_arr[1]);
    const float32x4_t tt23_hi = vtrn2q_f32(tan_arr[2], tan_arr[3]);
    const float32x4_t Tx =
        vcombine_f32(vget_low_f32(tt01_lo), vget_low_f32(tt23_lo));
    const float32x4_t Ty =
        vcombine_f32(vget_low_f32(tt01_hi), vget_low_f32(tt23_hi));
    const float32x4_t Tz =
        vcombine_f32(vget_high_f32(tt01_lo), vget_high_f32(tt23_lo));

    const float32x4_t n_len2 = vaddq_f32(
        vmulq_f32(Nz, Nz), vaddq_f32(vmulq_f32(Ny, Ny), vmulq_f32(Nx, Nx)));
    const float32x4_t rN = rsqrt4(n_len2);
    const float32x4_t UNx = vmulq_f32(Nx, rN);
    const float32x4_t UNy = vmulq_f32(Ny, rN);
    const float32x4_t UNz = vmulq_f32(Nz, rN);

    const float32x4_t Nt = vaddq_f32(
        vmulq_f32(UNz, Tz), vaddq_f32(vmulq_f32(UNy, Ty), vmulq_f32(UNx, Tx)));
#if defined(REX_VMX_FUSED_MADD)
    const float32x4_t Px = vfmsq_f32(vmulq_f32(Nt, UNz), Nt, UNy);
    const float32x4_t Py = vfmsq_f32(vmulq_f32(Nt, UNx), Nt, UNz);
    const float32x4_t Pz = vfmsq_f32(vmulq_f32(Nt, UNy), Nt, UNx);
#else
    const float32x4_t Px = vsubq_f32(vmulq_f32(Nt, UNz), vmulq_f32(Nt, UNy));
    const float32x4_t Py = vsubq_f32(vmulq_f32(Nt, UNx), vmulq_f32(Nt, UNz));
    const float32x4_t Pz = vsubq_f32(vmulq_f32(Nt, UNy), vmulq_f32(Nt, UNx));
#endif
    const float32x4_t STx = vsubq_f32(Tx, Px);
    const float32x4_t STy = vsubq_f32(Ty, Py);
    const float32x4_t STz = vsubq_f32(Tz, Pz);
    const float32x4_t t_len2 =
        vaddq_f32(vmulq_f32(STz, STz),
                  vaddq_f32(vmulq_f32(STy, STy), vmulq_f32(STx, STx)));
    const float32x4_t rT = rsqrt4(t_len2);
    const float32x4_t UTx = vmulq_f32(STx, rT);
    const float32x4_t UTy = vmulq_f32(STy, rT);
    const float32x4_t UTz = vmulq_f32(STz, rT);

    auto transpose_store = [&](float32x4_t X, float32x4_t Y, float32x4_t Z,
                               Vec4 *out) {
      const float32x4_t xy0 = vtrn1q_f32(X, Y);
      const float32x4_t xy1 = vtrn2q_f32(X, Y);
      const float32x4_t zw0 = vtrn1q_f32(Z, v_zero);
      const float32x4_t zw1 = vtrn2q_f32(Z, v_zero);
      out[0].v = vreinterpretq_f32_u64(
          vcombine_u64(vget_low_u64(vreinterpretq_u64_f32(xy0)),
                       vget_low_u64(vreinterpretq_u64_f32(zw0))));
      out[1].v = vreinterpretq_f32_u64(
          vcombine_u64(vget_low_u64(vreinterpretq_u64_f32(xy1)),
                       vget_low_u64(vreinterpretq_u64_f32(zw1))));
      out[2].v = vreinterpretq_f32_u64(
          vcombine_u64(vget_high_u64(vreinterpretq_u64_f32(xy0)),
                       vget_high_u64(vreinterpretq_u64_f32(zw0))));
      out[3].v = vreinterpretq_f32_u64(
          vcombine_u64(vget_high_u64(vreinterpretq_u64_f32(xy1)),
                       vget_high_u64(vreinterpretq_u64_f32(zw1))));
    };
    transpose_store(UNx, UNy, UNz, nrm_buf);
    transpose_store(UTx, UTy, UTz, tan_buf);
  }
}

[[gnu::noinline, gnu::noclone]] inline void
SkinPackChunk(uint8_t *__restrict dp, const uint8_t *__restrict wp,
              const Vec4 *__restrict pos_buf, const Vec4 *__restrict nrm_buf,
              const Vec4 *__restrict tan_buf, const float *__restrict tanw_buf,
              const BoneMat *__restrict mats, uint32_t count, uint32_t max_bone,
              bool &has_cached, uint64_t &cached_wp64, BoneMat &cached_mat) {
  const float inv255 = ScaleConst(0x3B808081u);
  const float32x4_t v_inv255 = vdupq_n_f32(inv255);
  const SkinPackConst pack_const = MakeSkinPackConst();
  bool hc = has_cached;
  uint64_t cwp = cached_wp64;
  BoneMat cmat = cached_mat;

  auto skin3 = [](const BoneMat &m, Vec4 vec) {
    Vec4 t = VMulLaneFirst<0>(m.r[0], vec);
    t = VMulLane<1>(t, m.r[1], vec);
    return VMulLane<2>(t, m.r[2], vec);
  };
  auto skin4 = [](const BoneMat &m, Vec4 vec) {
    Vec4 t = VMulLaneFirst<0>(m.r[0], vec);
    t = VMulLane<1>(t, m.r[1], vec);
    t = VMulLane<2>(t, m.r[2], vec);
    return VMulLane<3>(t, m.r[3], vec);
  };

  for (uint32_t i = 0; i < count; ++i, wp += 8, dp += 16) {
    if ((i & 3u) == 0u)
      __builtin_prefetch(wp + 64, 0, 3);
    uint64_t wp64;
    std::memcpy(&wp64, wp, 8);
    const uint32_t w32 = uint32_t(wp64 >> 32);
    const uint8_t wb0 = uint8_t(w32);
    const Vec4 pos_in = pos_buf[i];
    const Vec4 nrm_in = nrm_buf[i];
    const Vec4 tan_in = tan_buf[i];

    Vec4 out_n, out_t, out_p;
    if ((wp64 & 0xFFFFFF0000000000ull) == 0ull) {
      const uint32_t i0 = uint32_t(uint8_t(wp64));
      const uint8_t idx0 = uint8_t(i0 < max_bone ? i0 : max_bone);
      const BoneMat &m = mats[idx0];
      out_n = skin3(m, nrm_in);
      out_t = skin3(m, tan_in);
      out_p = skin4(m, pos_in);
      if (wb0 != 255u) {
        const Vec4 vw = VSplat(float(wb0) * inv255);
        out_n = VMul(out_n, vw);
        out_t = VMul(out_t, vw);
        out_p = VMul(out_p, vw);
      }
    } else {
      if (!hc || wp64 != cwp) {
        const uint32_t i0 = uint32_t(uint8_t(wp64));
        const uint32_t i1 = uint32_t(uint8_t(wp64 >> 8));
        const uint32_t i2 = uint32_t(uint8_t(wp64 >> 16));
        const uint32_t i3 = uint32_t(uint8_t(wp64 >> 24));
        const uint8_t idx[4] = {
            uint8_t(i0 < max_bone ? i0 : max_bone),
            uint8_t(i1 < max_bone ? i1 : max_bone),
            uint8_t(i2 < max_bone ? i2 : max_bone),
            uint8_t(i3 < max_bone ? i3 : max_bone),
        };
        const uint8_t wb2 = uint8_t(w32 >> 16);
        const uint8_t wb3 = uint8_t(w32 >> 24);
        const uint16x8_t w16 = vmovl_u8(vreinterpret_u8_u32(vdup_n_u32(w32)));
        const uint32x4_t w_u32 = vmovl_u16(vget_low_u16(w16));
        const Vec4 wv = {vmulq_f32(vcvtq_f32_u32(w_u32), v_inv255)};
        const BoneMat &m0 = mats[idx[0]];
        const BoneMat &m1 = mats[idx[1]];
        for (int r = 0; r < 4; ++r) {
          float32x4_t mr = vmulq_laneq_f32(m0.r[r].v, wv.v, 0);
#if defined(REX_VMX_FUSED_MADD)
          mr = vfmaq_laneq_f32(mr, m1.r[r].v, wv.v, 1);
#else
          mr = vaddq_f32(mr, vmulq_laneq_f32(m1.r[r].v, wv.v, 1));
#endif
          cmat.r[r].v = mr;
        }
        if (wb2 | wb3) {
          if (wb2) {
            const BoneMat &m2 = mats[idx[2]];
            for (int r = 0; r < 4; ++r) {
#if defined(REX_VMX_FUSED_MADD)
              cmat.r[r].v = vfmaq_laneq_f32(cmat.r[r].v, m2.r[r].v, wv.v, 2);
#else
              cmat.r[r].v =
                  vaddq_f32(cmat.r[r].v, vmulq_laneq_f32(m2.r[r].v, wv.v, 2));
#endif
            }
          }
          if (wb3) {
            const BoneMat &m3 = mats[idx[3]];
            for (int r = 0; r < 4; ++r) {
#if defined(REX_VMX_FUSED_MADD)
              cmat.r[r].v = vfmaq_laneq_f32(cmat.r[r].v, m3.r[r].v, wv.v, 3);
#else
              cmat.r[r].v =
                  vaddq_f32(cmat.r[r].v, vmulq_laneq_f32(m3.r[r].v, wv.v, 3));
#endif
            }
          }
        }
        cwp = wp64;
        hc = true;
      }
      out_n = skin3(cmat, nrm_in);
      out_t = skin3(cmat, tan_in);
      out_p = skin4(cmat, pos_in);
    }
    StoreSkinnedVertexFast(dp, out_p, out_n, out_t, 0.0f, tanw_buf[i],
                           pack_const);
  }
  has_cached = hc;
  cached_wp64 = cwp;
  cached_mat = cmat;
}
#endif

inline void RunVertexLoopMorphExtraNoTan(
    uint8_t *__restrict dst, const uint8_t *__restrict src_v,
    const uint8_t *__restrict src_w, const uint8_t *__restrict src_e,
    const BoneMat *__restrict mats, uint32_t vertex_count, uint32_t bone_count,
    float morph_weight) {
#if !defined(__aarch64__)
  RunVertexLoop<true, false, true>(dst, src_v, src_w, src_e, nullptr, mats,
                                   vertex_count, bone_count, morph_weight);
#else
  constexpr uint32_t kChunk = 32u;
  const uint32_t max_bone = (bone_count < 256u) ? bone_count : 255u;
  alignas(16) Vec4 pos_buf[kChunk];
  alignas(16) Vec4 nrm_buf[kChunk];
  alignas(16) Vec4 tan_buf[kChunk];
  alignas(16) float tanw_buf[kChunk];

  bool has_cached = false;
  uint64_t cached_wp64 = 0ull;
  BoneMat cached_mat{};

  const uint8_t *vp = src_v;
  const uint8_t *wp = src_w;
  const uint8_t *ep = src_e;
  uint8_t *dp = dst;

  uint32_t v = 0;
  const uint32_t main_count = vertex_count & ~3u;
  while (v < main_count) {
    const uint32_t rem = main_count - v;
    const uint32_t chunk = (rem < kChunk) ? rem : kChunk;
    MorphUnpackChunk(vp, ep, pos_buf, nrm_buf, tan_buf, tanw_buf, chunk,
                     morph_weight);
    SkinPackChunk(dp, wp, pos_buf, nrm_buf, tan_buf, tanw_buf, mats, chunk,
                  max_bone, has_cached, cached_wp64, cached_mat);
    v += chunk;
    vp += chunk * 16u;
    wp += chunk * 8u;
    ep += chunk * 8u;
    dp += chunk * 16u;
  }
  if (v < vertex_count) {
    RunVertexLoop<true, false, true>(dp, vp, wp, ep, nullptr, mats,
                                     vertex_count - v, bone_count,
                                     morph_weight);
  }
#endif
}

template <bool kHasExtra, bool kCheckTan = true, class S>
[[gnu::always_inline]] inline bool Run(PPCContext &__restrict ctx,
                                       uint8_t *base, [[maybe_unused]] S &s) {
  if (!On(kSdSkin)) [[unlikely]]
    return false;
  const uint32_t job = ctx.r5.u32;
  if (!detail::Straight(job, 60u)) [[unlikely]]
    return false;
  const uint8_t *jp = ::banjo::hot::Raw(base, job);
  const uint32_t out_verts = ReadBE32(jp + 0);
  const uint32_t in_verts = ReadBE32(jp + 4);
  const uint32_t weights_idx = ReadBE32(jp + 8);
  const uint32_t qst_bones = ReadBE32(jp + 16);
  const uint32_t bone_count = ReadBE16(jp + 20);
  const uint32_t in_extra = kHasExtra ? ReadBE32(jp + 24) : 0u;
  const uint32_t vertex_count = ReadBE32(jp + 36);
  const uint32_t tan_buf = kCheckTan ? ReadBE32(jp + 40) : 0u;
  const uint32_t bind_matrices = ReadBE32(jp + 52);
  const uint32_t bone_remap = ReadBE32(jp + 56);
  const float morph_weight = kHasExtra ? ScaleConst(ReadBE32(jp + 28)) : 0.0f;
  if (vertex_count > 0u && vertex_count <= 0x100000u)
    ::banjo::hot::MarkSdSkinPages(out_verts, vertex_count * 16u);
  if (bone_count > 256u) [[unlikely]]
    return false;
  if (((out_verts | in_verts | qst_bones | bind_matrices | tan_buf) & 15u) !=
      0u) [[unlikely]]
    return false;
  auto straight_opt = [](uint32_t a, uint32_t n) {
    return n == 0u || detail::Straight(a, n);
  };
  if (!straight_opt(out_verts, vertex_count * 16u) ||
      !straight_opt(in_verts, vertex_count * 16u) ||
      !straight_opt(weights_idx & ~15u,
                    vertex_count
                        ? ((weights_idx & 15u) + vertex_count * 8u + 15u) & ~15u
                        : 0u) ||
      (kHasExtra &&
       !straight_opt(in_extra & ~15u,
                     vertex_count
                         ? ((in_extra & 15u) + vertex_count * 8u + 15u) & ~15u
                         : 0u)) ||
      (bone_count && (!detail::Straight(bone_remap, bone_count) ||
                      !detail::Straight(qst_bones, 256u * 48u) ||
                      !detail::Straight(bind_matrices, 256u * 64u))) ||
      (tan_buf && vertex_count && !detail::Straight(tan_buf, 256u * 32u)))
      [[unlikely]]
    return false;
  if (vertex_count > 0u) {
    const uint64_t o0 = out_verts, o1 = o0 + uint64_t(vertex_count) * 16u;
    auto overlaps = [&](uint32_t a, uint64_t n) {
      if (n == 0u)
        return false;
      const uint64_t a0 = a, a1 = a0 + n;
      return a0 < o1 && o0 < a1;
    };
    if (overlaps(in_verts, uint64_t(vertex_count) * 16u) ||
        overlaps(weights_idx, uint64_t(vertex_count) * 8u) ||
        (kHasExtra && overlaps(in_extra, uint64_t(vertex_count) * 8u)) ||
        (bone_count && (overlaps(bone_remap, bone_count) ||
                        overlaps(qst_bones, 256ull * 48u) ||
                        overlaps(bind_matrices, 256ull * 64u))) ||
        (tan_buf && overlaps(tan_buf, 256ull * 32u))) [[unlikely]]
      return false;
  }
  s.Hand(kSdSkin, vertex_count);
  ctx.fpscr.enableFlushMode();
  if (vertex_count == 0u)
    return true;
  const uint32_t out_bytes = vertex_count * 16u;
  if (!s.Note(out_verts, out_bytes)) [[unlikely]]
    return true;
  ::banjo::hot::Card(base, out_verts, out_bytes);

  alignas(16) BoneMat mats[256];
  // Clear only one sentinel slot if any vertex has an out-of-range weight index
  // (avoids 16 KB memset per submesh job).
  if (bone_count < 256u)
    std::memset(mats + bone_count, 0, sizeof(BoneMat));
  if (bone_count > 0u)
    BuildBonePalette(base, qst_bones, bind_matrices, bone_remap, bone_count,
                     mats);

  uint8_t *dst = ::banjo::hot::Raw(base, out_verts);
  const uint8_t *src_v = ::banjo::hot::Raw(base, in_verts);
  const uint8_t *src_w = ::banjo::hot::Raw(base, weights_idx);
  const uint8_t *src_e =
      kHasExtra ? ::banjo::hot::Raw(base, in_extra) : nullptr;
  const uint8_t *tan_ptr = tan_buf ? ::banjo::hot::Raw(base, tan_buf) : nullptr;

  if constexpr (!kHasExtra) {
    if (tan_ptr) {
      RunVertexLoop<false, true, false>(dst, src_v, src_w, src_e, tan_ptr, mats,
                                        vertex_count, bone_count, 0.0f);
    } else {
      RunVertexLoop<false, false, false>(dst, src_v, src_w, src_e, tan_ptr,
                                         mats, vertex_count, bone_count, 0.0f);
    }
  } else {
    if (morph_weight != 0.0f) {
      if (tan_ptr) {
        RunVertexLoop<true, true, true>(dst, src_v, src_w, src_e, tan_ptr, mats,
                                        vertex_count, bone_count, morph_weight);
      } else {
        RunVertexLoopMorphExtraNoTan(dst, src_v, src_w, src_e, mats,
                                     vertex_count, bone_count, morph_weight);
      }
    } else {
      if (tan_ptr) {
        RunVertexLoop<true, true, false>(dst, src_v, src_w, src_e, tan_ptr,
                                         mats, vertex_count, bone_count, 0.0f);
      } else {
        RunVertexLoop<true, false, false>(dst, src_v, src_w, src_e, tan_ptr,
                                          mats, vertex_count, bone_count, 0.0f);
      }
    }
  }
  return true;
}

} // namespace sd_skin

namespace n_sd_skin_826F72A0 {
template <class S>
[[gnu::always_inline]] inline bool
Native(PPCContext &__restrict ctx, uint8_t *base, [[maybe_unused]] S &s) {
  return sd_skin::Run<false>(ctx, base, s);
}
} // namespace n_sd_skin_826F72A0

namespace n_sd_skin_826F7B88 {
template <class S>
[[gnu::always_inline]] inline bool
Native(PPCContext &__restrict ctx, uint8_t *base, [[maybe_unused]] S &s) {
  return sd_skin::Run<true>(ctx, base, s);
}
} // namespace n_sd_skin_826F7B88

namespace n_sd_skin_82335880 {
template <class S>
[[gnu::always_inline]] inline bool
Native(PPCContext &__restrict ctx, uint8_t *base, [[maybe_unused]] S &s) {
  return sd_skin::Run<false, false>(ctx, base, s);
}
} // namespace n_sd_skin_82335880

// Sleeping Dogs: 3D atmospheric fog LUT worker (sub_826F1D68, 20.5% active Game
// Thread CPU across Main + 4 workers in e15f9e3a console profile, 386
// Q-spills). Computes 32x32x32 ARGB8 slices (32 rows x 16 pixel pairs, 128-byte
// pitch gap skipped per row) with identical VMX trig, ray-dot, Beer-Lambert
// exp2f polynomial, and ARGB8 clamping/packing, eliminating all 16-byte stack
// permute mask reloads/stores and scalar 16/8-bit saturation loops.
namespace sd_fog_lut {

struct alignas(16) Vec4 {
#if defined(__aarch64__)
  float32x4_t v;
#else
  float f[4];
#endif
};

[[gnu::always_inline]] inline Vec4 VZero() {
#if defined(__aarch64__)
  return {vdupq_n_f32(0.0f)};
#else
  return {{0.0f, 0.0f, 0.0f, 0.0f}};
#endif
}

[[gnu::always_inline]] inline Vec4 VSplat(float x) {
#if defined(__aarch64__)
  return {vdupq_n_f32(x)};
#else
  return {{x, x, x, x}};
#endif
}

[[gnu::always_inline]] inline Vec4 VSplatU32(uint32_t u) {
#if defined(__aarch64__)
  return {vreinterpretq_f32_u32(vdupq_n_u32(u))};
#else
  float f;
  std::memcpy(&f, &u, 4);
  return {{f, f, f, f}};
#endif
}

// Host lane order matches REX_BSWAP128: lane 3 = BE X, lane 2 = BE Y,
// lane 1 = BE Z, lane 0 = BE W.
[[gnu::always_inline]] inline Vec4 VSetBE(float x, float y, float z, float w) {
#if defined(__aarch64__)
  const float a[4] = {w, z, y, x};
  return {vld1q_f32(a)};
#else
  return {{w, z, y, x}};
#endif
}

[[gnu::always_inline]] inline Vec4 LoadBE4Rev(const uint8_t *p) {
#if defined(__aarch64__)
  uint8x16_t b = vld1q_u8(p);
  uint8x16_t r = vrev64q_u8(b);
  return {vreinterpretq_f32_u8(vextq_u8(r, r, 8))};
#else
  Vec4 r;
  for (int i = 0; i < 4; ++i) {
    uint32_t u;
    std::memcpy(&u, p + (3 - i) * 4, 4);
    u = __builtin_bswap32(u);
    std::memcpy(&r.f[i], &u, 4);
  }
  return r;
#endif
}

[[gnu::always_inline]] inline float ScaleConst(uint32_t bits) {
  float f;
  std::memcpy(&f, &bits, 4);
  return f;
}

[[gnu::always_inline]] inline uint32_t ReadBE32(const uint8_t *p) {
  uint32_t v;
  std::memcpy(&v, p, 4);
  return __builtin_bswap32(v);
}

[[gnu::always_inline]] inline float ReadBEF32(const uint8_t *p) {
  uint32_t u = ReadBE32(p);
  float f;
  std::memcpy(&f, &u, 4);
  return f;
}

[[gnu::always_inline]] inline Vec4 VAdd(Vec4 a, Vec4 b) {
#if defined(__aarch64__)
  return {vaddq_f32(a.v, b.v)};
#else
  return {{a.f[0] + b.f[0], a.f[1] + b.f[1], a.f[2] + b.f[2], a.f[3] + b.f[3]}};
#endif
}

[[gnu::always_inline]] inline Vec4 VSub(Vec4 a, Vec4 b) {
#if defined(__aarch64__)
  return {vsubq_f32(a.v, b.v)};
#else
  return {{a.f[0] - b.f[0], a.f[1] - b.f[1], a.f[2] - b.f[2], a.f[3] - b.f[3]}};
#endif
}

[[gnu::always_inline]] inline Vec4 VMul(Vec4 a, Vec4 b) {
#if defined(__aarch64__)
  return {vmulq_f32(a.v, b.v)};
#else
  return {{a.f[0] * b.f[0], a.f[1] * b.f[1], a.f[2] * b.f[2], a.f[3] * b.f[3]}};
#endif
}

[[gnu::always_inline]] inline Vec4 VMadd(Vec4 a, Vec4 b, Vec4 c) {
#if defined(__aarch64__) && defined(REX_VMX_FUSED_MADD)
  return {vfmaq_f32(c.v, a.v, b.v)};
#elif defined(__aarch64__)
  return {vaddq_f32(vmulq_f32(a.v, b.v), c.v)};
#else
  const simde__m128 r = REX_VMADDFP(
      simde_mm_loadu_ps(a.f), simde_mm_loadu_ps(b.f), simde_mm_loadu_ps(c.f));
  Vec4 out;
  simde_mm_storeu_ps(out.f, r);
  return out;
#endif
}

[[gnu::always_inline]] inline Vec4 VMaxFp(Vec4 a, Vec4 b) {
#if defined(__aarch64__)
  return {vmaxnmq_f32(a.v, b.v)};
#else
  const simde__m128 r =
      rex::ppc::VMaxFp(simde_mm_loadu_ps(a.f), simde_mm_loadu_ps(b.f));
  Vec4 out;
  simde_mm_storeu_ps(out.f, r);
  return out;
#endif
}

[[gnu::always_inline]] inline Vec4 VMinFp(Vec4 a, Vec4 b) {
#if defined(__aarch64__)
  return {vminnmq_f32(a.v, b.v)};
#else
  const simde__m128 r =
      rex::ppc::VMinFp(simde_mm_loadu_ps(a.f), simde_mm_loadu_ps(b.f));
  Vec4 out;
  simde_mm_storeu_ps(out.f, r);
  return out;
#endif
}

[[gnu::always_inline]] inline Vec4 Clamp01(Vec4 v) {
#if defined(__aarch64__)
  return {vminnmq_f32(vmaxnmq_f32(v.v, vdupq_n_f32(0.0f)), vdupq_n_f32(1.0f))};
#else
  return VMinFp(VMaxFp(v, VZero()), VSplat(1.0f));
#endif
}

[[gnu::always_inline]] inline Vec4 VAndAbs(Vec4 a) {
#if defined(__aarch64__)
  return {vreinterpretq_f32_u32(
      vandq_u32(vreinterpretq_u32_f32(a.v), vdupq_n_u32(0x7FFFFFFFu)))};
#else
  Vec4 r;
  for (int i = 0; i < 4; ++i) {
    uint32_t u;
    std::memcpy(&u, &a.f[i], 4);
    u &= 0x7FFFFFFFu;
    std::memcpy(&r.f[i], &u, 4);
  }
  return r;
#endif
}

[[gnu::always_inline]] inline Vec4 VSelCmpGt(Vec4 lhs, Vec4 rhs, Vec4 a,
                                             Vec4 b) {
#if defined(__aarch64__)
  const uint32x4_t c = vcgtq_f32(lhs.v, rhs.v);
  return {vreinterpretq_f32_u32(
      vbslq_u32(c, vreinterpretq_u32_f32(b.v), vreinterpretq_u32_f32(a.v)))};
#else
  const simde__m128i c = simde_mm_castps_si128(
      simde_mm_cmpgt_ps(simde_mm_loadu_ps(lhs.f), simde_mm_loadu_ps(rhs.f)));
  const simde__m128i r =
      REX_VSEL(c, simde_mm_loadu_si128((const simde__m128i *)a.f),
               simde_mm_loadu_si128((const simde__m128i *)b.f));
  Vec4 out;
  simde_mm_storeu_si128((simde__m128i *)out.f, r);
  return out;
#endif
}

template <int kBELane> [[gnu::always_inline]] inline Vec4 SplatBE(Vec4 v) {
  constexpr int H = 3 - kBELane;
#if defined(__aarch64__)
  return {vdupq_laneq_f32(v.v, H)};
#else
  return {{v.f[H], v.f[H], v.f[H], v.f[H]}};
#endif
}

template <int B0, int B1, int B2, int B3>
[[gnu::always_inline]] inline Vec4 PermBE(Vec4 a, Vec4 b) {
  constexpr int H3 = (B0 < 4) ? (3 - B0) : (11 - B0);
  constexpr int H2 = (B1 < 4) ? (3 - B1) : (11 - B1);
  constexpr int H1 = (B2 < 4) ? (3 - B2) : (11 - B2);
  constexpr int H0 = (B3 < 4) ? (3 - B3) : (11 - B3);
#if defined(__aarch64__)
  const uint32x4_t au = vreinterpretq_u32_f32(a.v);
  const uint32x4_t bu = vreinterpretq_u32_f32(b.v);
  const uint32x4_t r = __builtin_shuffle(au, bu, (int32x4_t){H0, H1, H2, H3});
  return {vreinterpretq_f32_u32(r)};
#else
  auto pick = [&](int idx) -> float {
    return idx < 4 ? a.f[idx] : b.f[idx - 4];
  };
  return {{pick(H0), pick(H1), pick(H2), pick(H3)}};
#endif
}

[[gnu::always_inline]] inline float Lane0(Vec4 a) {
#if defined(__aarch64__)
  return vgetq_lane_f32(a.v, 0);
#else
  return a.f[0];
#endif
}

[[gnu::always_inline]] inline Vec4 Perm3012(Vec4 a) {
#if defined(__aarch64__)
  return {vextq_f32(a.v, a.v, 1)};
#else
  return PermBE<3, 0, 1, 2>(a, a);
#endif
}

[[gnu::always_inline]] inline Vec4 Perm0124(Vec4 a, Vec4 b) {
#if defined(__aarch64__)
  return {vcopyq_laneq_f32(a.v, 0, b.v, 3)};
#else
  return PermBE<0, 1, 2, 4>(a, b);
#endif
}

[[gnu::always_inline]] inline Vec4 Perm0125(Vec4 a, Vec4 b) {
#if defined(__aarch64__)
  return {vcopyq_laneq_f32(a.v, 0, b.v, 2)};
#else
  return PermBE<0, 1, 2, 5>(a, b);
#endif
}

[[gnu::always_inline]] inline Vec4 Perm0127(Vec4 a, Vec4 b) {
#if defined(__aarch64__)
  return {vcopyq_laneq_f32(a.v, 0, b.v, 0)};
#else
  return PermBE<0, 1, 2, 7>(a, b);
#endif
}

[[gnu::always_inline]] inline Vec4 Perm0606(Vec4 a, Vec4 b) {
#if defined(__aarch64__)
  return {vzip1q_f32(vdupq_laneq_f32(b.v, 1), vdupq_laneq_f32(a.v, 3))};
#else
  return PermBE<0, 6, 0, 6>(a, b);
#endif
}

[[gnu::always_inline]] inline Vec4 Perm5177(Vec4 a, Vec4 b) {
#if defined(__aarch64__)
  float32x4_t t = vdupq_laneq_f32(b.v, 0);
  t = vcopyq_laneq_f32(t, 2, a.v, 2);
  t = vcopyq_laneq_f32(t, 3, b.v, 2);
  return {t};
#else
  return PermBE<5, 1, 7, 7>(a, b);
#endif
}

[[gnu::always_inline]] inline Vec4 Perm0043(Vec4 a, Vec4 b) {
#if defined(__aarch64__)
  float32x4_t t = vdupq_laneq_f32(a.v, 3);
  t = vcopyq_laneq_f32(t, 1, b.v, 3);
  t = vcopyq_laneq_f32(t, 0, a.v, 0);
  return {t};
#else
  return PermBE<0, 0, 4, 3>(a, b);
#endif
}

[[gnu::always_inline]] inline Vec4 VRefp(Vec4 x) {
#if defined(__aarch64__) && defined(REX_VMX_FAST_ESTIMATES)
  float32x4_t e = vrecpeq_f32(x.v);
  e = vmulq_f32(e, vrecpsq_f32(x.v, e));
  e = vmulq_f32(e, vrecpsq_f32(x.v, e));
  return {e};
#else
  const simde__m128 r = REX_VREFP(simde_mm_loadu_ps(x.f));
  Vec4 out;
  simde_mm_storeu_ps(out.f, r);
  return out;
#endif
}

[[gnu::always_inline]] inline Vec4 VRsqrte(Vec4 x) {
#if defined(__aarch64__) && defined(REX_VMX_FAST_ESTIMATES)
  const float32x4_t e0 = vrsqrteq_f32(x.v);
  float32x4_t e = vmulq_f32(e0, vrsqrtsq_f32(vmulq_f32(x.v, e0), e0));
  e = vmulq_f32(e, vrsqrtsq_f32(vmulq_f32(x.v, e), e));
  const uint32x4_t special =
      vorrq_u32(vceqq_f32(e0, vdupq_n_f32(0.0f)),
                vceqq_f32(vabsq_f32(e0), vdupq_n_f32(__builtin_inff())));
  return {vbslq_f32(special, e0, e)};
#else
  const simde__m128 r = REX_VRSQRTEFP(simde_mm_loadu_ps(x.f));
  Vec4 out;
  simde_mm_storeu_ps(out.f, r);
  return out;
#endif
}

[[gnu::always_inline]] inline Vec4 Dp3_0xEF(Vec4 a, Vec4 b) {
#if defined(__aarch64__)
  float32x4_t p = vmulq_f32(a.v, b.v);
  const uint32x4_t m = {0u, ~0u, ~0u, ~0u};
  p = vreinterpretq_f32_u32(vandq_u32(vreinterpretq_u32_f32(p), m));
  p = vpaddq_f32(p, p);
  p = vpaddq_f32(p, p);
  return {p};
#else
  const simde__m128 r =
      simde_mm_dp_ps(simde_mm_loadu_ps(a.f), simde_mm_loadu_ps(b.f), 0xEF);
  Vec4 out;
  simde_mm_storeu_ps(out.f, r);
  return out;
#endif
}

[[gnu::always_inline]] inline Vec4 Exp2Poly(Vec4 x) {
#if defined(__aarch64__)
  const float32x4_t n = vrndmq_f32(x.v);
  const float32x4_t f = vsubq_f32(x.v, n);
  float32x4_t p = vdupq_n_f32(1.8775767e-3f);
  p = VMadd({p}, {f}, VSplat(8.9893397e-3f)).v;
  p = VMadd({p}, {f}, VSplat(5.5826318e-2f)).v;
  p = VMadd({p}, {f}, VSplat(2.4015361e-1f)).v;
  p = VMadd({p}, {f}, VSplat(6.9315308e-1f)).v;
  p = VMadd({p}, {f}, VSplat(1.0f)).v;
  const int32x4_t ni = vcvtq_s32_f32(n);
  const int32x4_t eb = vshlq_n_s32(vaddq_s32(ni, vdupq_n_s32(127)), 23);
  return {vmulq_f32(p, vreinterpretq_f32_s32(eb))};
#else
  const simde__m128 xv = simde_mm_loadu_ps(x.f);
  const simde__m128 n = simde_mm_round_ps(xv, SIMDE_MM_FROUND_TO_NEG_INF |
                                                  SIMDE_MM_FROUND_NO_EXC);
  const simde__m128 f = simde_mm_sub_ps(xv, n);
  simde__m128 p = simde_mm_set1_ps(1.8775767e-3f);
  p = REX_VMADDFP(p, f, simde_mm_set1_ps(8.9893397e-3f));
  p = REX_VMADDFP(p, f, simde_mm_set1_ps(5.5826318e-2f));
  p = REX_VMADDFP(p, f, simde_mm_set1_ps(2.4015361e-1f));
  p = REX_VMADDFP(p, f, simde_mm_set1_ps(6.9315308e-1f));
  p = REX_VMADDFP(p, f, simde_mm_set1_ps(1.0f));
  const simde__m128i eb = simde_mm_slli_epi32(
      simde_mm_add_epi32(simde_mm_cvttps_epi32(n), simde_mm_set1_epi32(127)),
      23);
  Vec4 out;
  simde_mm_storeu_ps(out.f, simde_mm_mul_ps(p, simde_mm_castsi128_ps(eb)));
  return out;
#endif
}

// Converts BE [W, X, Y, Z] (after Perm3012) scaled [0,255] to 4 guest BE bytes.
[[gnu::always_inline]] inline uint32_t PackARGB8Bytes(Vec4 rgba) {
  const Vec4 rotated = Perm3012(rgba);
#if defined(__aarch64__)
  const uint32x4_t u32 = vcvtq_u32_f32(rotated.v);
  const uint16x4_t u16 = vqmovn_u32(u32);
  const uint8x8_t u8 = vqmovn_u16(vcombine_u16(u16, u16));
  // rotated.f[3..0] = [A, R, G, B] -> u8[3, 2, 1, 0] -> guest bytes [A, R, G,
  // B]. Little-endian u32 word in memory with byte 0=u8[3], byte 1=u8[2], byte
  // 2=u8[1], byte 3=u8[0]:
  return vget_lane_u32(vreinterpret_u32_u8(vrev32_u8(u8)), 0);
#else
  const simde__m128i u32 =
      rex::ppc::simde_mm_vctuxs(simde_mm_loadu_ps(rotated.f));
  uint32_t tmp[4];
  simde_mm_storeu_si128((simde__m128i *)tmp, u32);
  auto c8 = [](uint32_t x) -> uint8_t { return x > 255u ? 255u : uint8_t(x); };
  // Guest memory bytes: [0]=BE0 (lane 3=A), [1]=BE1 (lane 2=R), [2]=BE2 (lane
  // 1=G), [3]=BE3 (lane 0=B)
  const uint32_t be_word = (uint32_t(c8(tmp[3])) << 24) |
                           (uint32_t(c8(tmp[2])) << 16) |
                           (uint32_t(c8(tmp[1])) << 8) | uint32_t(c8(tmp[0]));
  return __builtin_bswap32(be_word);
#endif
}

struct SliceConst {
  Vec4 c_sin;    // 0x82075E40
  Vec4 c_cos;    // 0x82075E30
  Vec4 c_5e50;   // 0x82075E50: (1, 1, -1, 1)
  Vec4 c_neg06;  // (-0.6, 0, -0.6, 0)
  Vec4 v111;     // p20 + 16
  Vec4 v112;     // jp + 0
  Vec4 v115;     // BE(f1_s, fb31, fb31, fb31)
  Vec4 v116;     // BE(f4_s, fb31, fb31, fb31)
  Vec4 v117;     // BE(fb7, fb6, f4_s, f1_s)
  Vec4 v122;     // p20 + 128 (BE3 = v119)
  Vec4 v124;     // v124_orig - v125
  Vec4 v125;     // p20 + 96
  Vec4 v62;      // slice==31 ? v62_400 : p20+112
  Vec4 v63;      // BE(f3_exp, f2_exp, f31, f31)
  Vec4 v61_p256; // BE(f8_neg, f11_neg, f29_init, f0_s) (BE3 = v4_s)
  Vec4 sp0;      // BE(v123_s, v91_s, f0_in, f4_c)
  Vec4 sp1;      // BE(f23_val, v2_s, fb3_s, fb2_s)
  Vec4 v118;     // slice==31 ? splat(f5_31) : splat(-1.0f)
};

[[gnu::always_inline]] inline uint32_t
EvalPixel(Vec4 ang, const SliceConst &__restrict sc) {
  const Vec4 v_zero = VZero();
  const Vec4 v_one = VSplat(1.0f);

  const Vec4 x2 = VMadd(ang, ang, v_zero);
  const Vec4 x3 = VMadd(x2, ang, v_zero);
  const Vec4 x4 = VMadd(x2, x2, v_zero);
  const Vec4 x5 = VMadd(x3, x2, v_zero);
  const Vec4 x6 = VMadd(x2, x4, v_zero);
  const Vec4 x7 = VMadd(x5, x2, v_zero);

  Vec4 sin_v = VMadd(SplatBE<1>(sc.c_sin), x3, ang);
  sin_v = VMadd(SplatBE<2>(sc.c_sin), x5, sin_v);
  sin_v = VMadd(SplatBE<3>(sc.c_sin), x7, sin_v);

  Vec4 cos_v = VMadd(SplatBE<1>(sc.c_cos), x2, SplatBE<0>(sc.c_cos));
  cos_v = VMadd(SplatBE<2>(sc.c_cos), x4, cos_v);
  cos_v = VMadd(SplatBE<3>(sc.c_cos), x6, cos_v);

  const Vec4 ax_sub = VSub(SplatBE<0>(ang), SplatBE<0>(sc.sp0));
  const Vec4 k = Clamp01(VMadd(ax_sub, SplatBE<1>(sc.sp0), v_zero));
  const Vec4 k2 = VMadd(k, k, v_zero);

  const Vec4 d6 = Perm5177(sin_v, cos_v);
  const Vec4 d0 = Perm0043(sin_v, cos_v);
  const Vec4 dir = VMadd(d6, d0, v_zero);

  const Vec4 dp = Dp3_0xEF(dir, sc.v111);
  const Vec4 dir_z = SplatBE<2>(dir);
  const Vec4 dp_neg = VMadd(SplatBE<2>(sc.sp1), dp, SplatBE<3>(sc.sp1));
  const Vec4 dp_sq = VMadd(dp_neg, VAndAbs(dp_neg), v_zero);

  const Vec4 r_vec =
      VSub(sc.v117, VMadd(dir, SplatBE<3>(sc.v61_p256), sc.v112));
  const Vec4 r_sq = VMadd(r_vec, r_vec, v_zero);
  const Vec4 r2_xy = VAdd(r_sq, SplatBE<1>(r_sq));
  const Vec4 r_dist = VMadd(r2_xy, VRsqrte(r2_xy), v_zero);

  const Vec4 sel = VSelCmpGt(sc.v118, dir_z, sc.v61_p256, v_zero);
  const Vec4 sel_min = VMinFp(SplatBE<3>(sel), SplatBE<2>(sel));
  const Vec4 sel_p = Perm0606(sel_min, sel);

  const Vec4 s0 = VMadd(sel_p, dir_z, v_zero);
  const Vec4 t_v =
      VMadd(VMadd(SplatBE<1>(sc.sp1), s0, sc.c_neg06), sc.c_5e50, v_zero);
  const Vec4 u_v = Clamp01(VMadd(SplatBE<0>(sc.sp1), s0, v_zero));
  const Vec4 w_v = Perm0124(t_v, u_v);
  const Vec4 w_c = Clamp01(w_v);

  const Vec4 v41 = VMadd(sc.v124, SplatBE<1>(w_v), sc.v125);
  const Vec4 c_lerp = VMadd(sc.v124, SplatBE<0>(w_c), sc.v125);
  Vec4 col = VMadd(VSub(sc.v62, c_lerp), SplatBE<2>(w_c), c_lerp);
  col = VMadd(VSub(v41, col), SplatBE<3>(w_v), col);
  col = VMadd(VSub(v41, col), v_zero, col);

  const Vec4 k_phase = Clamp01(VMadd(k2, dp_sq, v_zero));
  const Vec4 phase_weight = VMadd(VMadd(k_phase, SplatBE<3>(sc.v122), v_zero),
                                  SplatBE<3>(sc.sp0), v_zero);
  col = VMadd(VSub(sc.v122, col), phase_weight, col);

  const Vec4 e1 = Exp2Poly(VMadd(col, SplatBE<0>(sel), v_zero));
  const Vec4 e2 = Exp2Poly(VMadd(SplatBE<1>(sel), col, v_zero));
  const Vec4 a1 = Perm0124(VSub(v_one, e1), sc.v63);
  const Vec4 a2 = Perm0125(VSub(v_one, e2), sc.v63);
  const Vec4 fog = VMadd(VSub(a2, a1), SplatBE<3>(w_v), a1);

  const Vec4 r_alpha = VMinFp(
      VMaxFp(VMadd(r_dist, sc.v115, sc.v116), SplatBE<2>(sc.sp0)), v_one);
  const Vec4 alpha_scale = Perm0127(SplatBE<0>(r_alpha), v_one);
  const Vec4 res_vec = Perm0127(fog, VSub(v_one, fog));
  const Vec4 out_f = VMadd(Clamp01(VMadd(alpha_scale, res_vec, v_zero)),
                           VSplat(255.0f), v_zero);
  return PackARGB8Bytes(out_f);
}

template <int kBELane> [[gnu::always_inline]] inline float GetBE(Vec4 v) {
#if defined(__aarch64__)
  return vgetq_lane_f32(v.v, 3 - kBELane);
#else
  return v.f[3 - kBELane];
#endif
}

[[gnu::always_inline]] inline Vec4 VSet4(float a, float b, float c, float d) {
#if defined(__aarch64__)
  const float arr[4] = {a, b, c, d};
  return {vld1q_f32(arr)};
#else
  return {{a, b, c, d}};
#endif
}

[[gnu::always_inline]] inline Vec4 EvalSin4(Vec4 a,
                                            const SliceConst &__restrict sc) {
  const Vec4 x2 = VMul(a, a);
  const Vec4 x3 = VMul(x2, a);
  const Vec4 x5 = VMul(x3, x2);
  const Vec4 x7 = VMul(x5, x2);
  Vec4 s = VMadd(SplatBE<1>(sc.c_sin), x3, a);
  s = VMadd(SplatBE<2>(sc.c_sin), x5, s);
  return VMadd(SplatBE<3>(sc.c_sin), x7, s);
}

[[gnu::always_inline]] inline Vec4 EvalCos4(Vec4 a,
                                            const SliceConst &__restrict sc) {
  const Vec4 x2 = VMul(a, a);
  const Vec4 x4 = VMul(x2, x2);
  const Vec4 x6 = VMul(x2, x4);
  Vec4 c = VMadd(SplatBE<1>(sc.c_cos), x2, SplatBE<0>(sc.c_cos));
  c = VMadd(SplatBE<2>(sc.c_cos), x4, c);
  return VMadd(SplatBE<3>(sc.c_cos), x6, c);
}

struct TrigTable {
  Vec4 sin_phi_r0[8];
  Vec4 cos_phi_r0[8];
  Vec4 sin_phi_r1[8];
  Vec4 cos_phi_r1[8];
  float theta[32];
  float sin_th[32];
  float dir_z[32];
  bool same_phi;
};

[[gnu::always_inline]] inline void
BuildTrigTable(TrigTable &__restrict tt, Vec4 ang, Vec4 v109_step,
               Vec4 v89_row1, Vec4 v90_rowstep, Vec4 c_sin, Vec4 c_cos) {
  SliceConst sc{};
  sc.c_sin = c_sin;
  sc.c_cos = c_cos;

  const float step_phi = GetBE<1>(v109_step);
  const Vec4 step_phi4 = VSplat(step_phi * 4.0f);
  const float phi_r0_init = GetBE<1>(ang);
  const float phi_r1_init = GetBE<1>(v90_rowstep);
  const Vec4 ramp = VSet4(0.0f, step_phi, 2.0f * step_phi, 3.0f * step_phi);

  tt.same_phi = (phi_r0_init == phi_r1_init);
  Vec4 phi0 = VAdd(VSplat(phi_r0_init), ramp);
  Vec4 phi1 = VAdd(VSplat(phi_r1_init), ramp);
  for (int g = 0; g < 8; ++g) {
    tt.sin_phi_r0[g] = EvalSin4(phi0, sc);
    tt.cos_phi_r0[g] = EvalCos4(phi0, sc);
    phi0 = VAdd(phi0, step_phi4);
    if (!tt.same_phi) {
      tt.sin_phi_r1[g] = EvalSin4(phi1, sc);
      tt.cos_phi_r1[g] = EvalCos4(phi1, sc);
      phi1 = VAdd(phi1, step_phi4);
    }
  }

  float theta = GetBE<0>(ang);
  float ang3 = GetBE<3>(ang);
  const float row1_0 = GetBE<0>(v89_row1);
  const float rowstep_0 = GetBE<0>(v90_rowstep);
  for (uint32_t row = 0; row < 32u; ++row) {
    const Vec4 th_a3 = VSetBE(theta, 0.0f, 0.0f, ang3);
    const Vec4 sin_ta = EvalSin4(th_a3, sc);
    const Vec4 cos_ta = EvalCos4(th_a3, sc);
    tt.theta[row] = theta;
    tt.sin_th[row] = GetBE<0>(sin_ta);
    tt.dir_z[row] = GetBE<0>(cos_ta) * GetBE<3>(cos_ta);
    theta = theta * row1_0 + rowstep_0;
    ang3 = 0.0f;
  }
}

#if defined(__aarch64__)
[[gnu::always_inline]] inline float32x4_t
Exp2PolyQ(float32x4_t x, float32x4_t c0123, float32x4_t c45, int32x4_t c127) {
  const float32x4_t n = vrndmq_f32(x);
  const float32x4_t f = vsubq_f32(x, n);
  float32x4_t p = vdupq_laneq_f32(c0123, 0);
  p = vfmaq_f32(vdupq_laneq_f32(c0123, 1), p, f);
  p = vfmaq_f32(vdupq_laneq_f32(c0123, 2), p, f);
  p = vfmaq_f32(vdupq_laneq_f32(c0123, 3), p, f);
  p = vfmaq_f32(vdupq_laneq_f32(c45, 0), p, f);
  p = vfmaq_f32(vdupq_laneq_f32(c45, 1), p, f);
  const int32x4_t ni = vcvtq_s32_f32(n);
  const int32x4_t eb = vshlq_n_s32(vaddq_s32(ni, c127), 23);
  return vmulq_f32(p, vreinterpretq_f32_s32(eb));
}

template <bool kSingleExp>
[[gnu::noinline, gnu::noclone]] inline void
RenderRowNEON(uint8_t *__restrict p, const Vec4 *__restrict sp_arr,
              const Vec4 *__restrict cp_arr, float32x4_t kA, float32x4_t kB,
              float32x4_t kC, float32x4_t kD, float32x4_t v_base,
              float32x4_t v_diff, float32x4_t v_row, float32x4_t sel_src,
              uint32x4_t a_u32) {
  static constexpr float kExpC0123[4] = {1.8775767e-3f, 8.9893397e-3f,
                                         5.5826318e-2f, 2.4015361e-1f};
  static constexpr float kExpC45[4] = {6.9315308e-1f, 1.0f, 0.0f, 0.0f};
  const float32x4_t c0123 = vld1q_f32(kExpC0123);
  const float32x4_t c45 = vld1q_f32(kExpC45);
  const int32x4_t c127 = vdupq_n_s32(127);
  const float32x4_t v_zero = vdupq_n_f32(0.0f);
  const float32x4_t v_one = vdupq_laneq_f32(kB, 1);
  const float32x4_t v_eps = vdupq_n_f32(1e-20f);
  const float32x4_t dp_base = vdupq_laneq_f32(v_row, 1);
  const float32x4_t dp_bias = vdupq_laneq_f32(kA, 1);
  const float32x4_t r_off_x = vdupq_laneq_f32(kD, 0);
  const float32x4_t r_off_y = vdupq_laneq_f32(kD, 1);
  const float32x4_t ra_bias = vdupq_laneq_f32(kA, 3);
  const float32x4_t ra_min = vdupq_laneq_f32(kB, 0);

  for (int g = 0; g < 8; ++g) {
    const float32x4_t dx = vmulq_laneq_f32(cp_arr[g].v, v_row, 3);
    const float32x4_t dy = vmulq_laneq_f32(sp_arr[g].v, v_row, 3);
    float32x4_t dp = vfmaq_laneq_f32(dp_base, dy, kC, 1);
    dp = vfmaq_laneq_f32(dp, dx, kC, 0);
    const float32x4_t dp_neg = vfmaq_laneq_f32(dp_bias, dp, kA, 0);
    const float32x4_t dp_sq = vmulq_f32(dp_neg, vabsq_f32(dp_neg));

    const float32x4_t rx = vfmsq_laneq_f32(r_off_x, dx, kC, 2);
    const float32x4_t ry = vfmsq_laneq_f32(r_off_y, dy, kC, 2);
    const float32x4_t r2 = vfmaq_f32(vmulq_f32(ry, ry), rx, rx);
    const float32x4_t r2_nz = vmaxq_f32(r2, v_eps);
    float32x4_t ir = vrsqrteq_f32(r2_nz);
    ir = vmulq_f32(ir, vrsqrtsq_f32(vmulq_f32(r2_nz, ir), ir));
    const float32x4_t r_dist = vmulq_f32(r2, ir);
    const float32x4_t r_alpha = vminnmq_f32(
        vmaxnmq_f32(vfmaq_laneq_f32(ra_bias, r_dist, kA, 2), ra_min), v_one);

    const float32x4_t k_phase = vminnmq_f32(
        vmaxnmq_f32(vmulq_laneq_f32(dp_sq, v_row, 2), v_zero), v_one);
    const float32x4_t pw = vmulq_laneq_f32(k_phase, kC, 3);

    auto eval_ch = [&]<int Ch>() -> uint32x4_t {
      const float32x4_t col_v =
          vfmaq_laneq_f32(vdupq_laneq_f32(v_base, Ch), pw, v_diff, Ch);
      float32x4_t fog;
      if constexpr (kSingleExp) {
        fog = vsubq_f32(v_one, Exp2PolyQ(vmulq_laneq_f32(col_v, sel_src, 3),
                                         c0123, c45, c127));
      } else {
        const float32x4_t e1 =
            Exp2PolyQ(vmulq_laneq_f32(col_v, v_base, 3), c0123, c45, c127);
        const float32x4_t e2 =
            Exp2PolyQ(vmulq_laneq_f32(col_v, v_diff, 3), c0123, c45, c127);
        const float32x4_t a1 = vsubq_f32(v_one, e1);
        const float32x4_t a2 = vsubq_f32(v_one, e2);
        fog = vfmaq_laneq_f32(a1, vsubq_f32(a2, a1), v_row, 0);
      }
      const float32x4_t f_clamped =
          vminnmq_f32(vmaxnmq_f32(vmulq_f32(r_alpha, fog), v_zero), v_one);
      return vcvtq_u32_f32(vmulq_laneq_f32(f_clamped, kB, 2));
    };
    const uint32x4_t r32 = eval_ch.template operator()<0>();
    const uint32x4_t g32 = eval_ch.template operator()<1>();
    const uint32x4_t b32 = eval_ch.template operator()<2>();
    const uint32x4_t packed = vorrq_u32(
        a_u32, vorrq_u32(vshlq_n_u32(r32, 8), vorrq_u32(vshlq_n_u32(g32, 16),
                                                        vshlq_n_u32(b32, 24))));
    vst1q_u32(reinterpret_cast<uint32_t *>(p), packed);
    p += 16;
  }
}
#endif

[[gnu::noinline, gnu::noclone]] inline void
RenderSlice(uint8_t *__restrict row_ptr, const TrigTable &__restrict tt,
            const SliceConst &__restrict sc) {
  const float v_zero_s = 0.0f;
  const float sp0_0 = GetBE<0>(sc.sp0);
  const float sp0_1 = GetBE<1>(sc.sp0);
  const float sp0_2 = GetBE<2>(sc.sp0);
  const float sp0_3 = GetBE<3>(sc.sp0);
  const float sp1_0 = GetBE<0>(sc.sp1);
  const float sp1_1 = GetBE<1>(sc.sp1);
  const float v111_z = GetBE<2>(sc.v111);
  const float v118_s = GetBE<0>(sc.v118);
  const float sel0_base = GetBE<0>(sc.v61_p256);
  const float sel1_base = GetBE<1>(sc.v61_p256);
  const float sel2_base = GetBE<2>(sc.v61_p256);
  const float sel3_base = GetBE<3>(sc.v61_p256);
  const float v63_0 = GetBE<0>(sc.v63);
  const float v63_1 = GetBE<1>(sc.v63);
  const float c_neg06_0 = GetBE<0>(sc.c_neg06);
  const float c_neg06_1 = GetBE<1>(sc.c_neg06);
  const float c_neg06_2 = GetBE<2>(sc.c_neg06);
  const float c_5e50_0 = GetBE<0>(sc.c_5e50);
  const float c_5e50_1 = GetBE<1>(sc.c_5e50);
  const float c_5e50_2 = GetBE<2>(sc.c_5e50);

  const float v124_c[3] = {GetBE<0>(sc.v124), GetBE<1>(sc.v124),
                           GetBE<2>(sc.v124)};
  const float v125_c[3] = {GetBE<0>(sc.v125), GetBE<1>(sc.v125),
                           GetBE<2>(sc.v125)};
  const float v62_c[3] = {GetBE<0>(sc.v62), GetBE<1>(sc.v62), GetBE<2>(sc.v62)};
  const float v122_c[3] = {GetBE<0>(sc.v122), GetBE<1>(sc.v122),
                           GetBE<2>(sc.v122)};

#if defined(__aarch64__)
  // Compact 4 packed vectors for slice constants so inner loop has zero [sp]
  // spills.
  const float32x4_t kA = VSet4(GetBE<2>(sc.sp1), GetBE<3>(sc.sp1),
                               GetBE<0>(sc.v115), GetBE<0>(sc.v116))
                             .v;
  const float32x4_t kB = VSet4(sp0_2, 1.0f, 255.0f, v111_z).v;
  const float32x4_t kC = VSet4(GetBE<0>(sc.v111), GetBE<1>(sc.v111), sel3_base,
                               GetBE<3>(sc.v122) * sp0_3)
                             .v;
  const float32x4_t kD =
      VSet4(GetBE<0>(sc.v117) - GetBE<0>(sc.v112),
            GetBE<1>(sc.v117) - GetBE<1>(sc.v112), 0.0f, 0.0f)
          .v;
#else
  const Vec4 v_one = VSplat(1.0f);
  const Vec4 v_255 = VSplat(255.0f);
  const Vec4 sp1_2 = SplatBE<2>(sc.sp1);
  const Vec4 sp1_3 = SplatBE<3>(sc.sp1);
  const Vec4 v111_x = SplatBE<0>(sc.v111);
  const Vec4 v111_y = SplatBE<1>(sc.v111);
  const Vec4 v61_3 = VSplat(sel3_base);
  const Vec4 r_off_x = VSplat(GetBE<0>(sc.v117) - GetBE<0>(sc.v112));
  const Vec4 r_off_y = VSplat(GetBE<1>(sc.v117) - GetBE<1>(sc.v112));
  const Vec4 v115_0 = SplatBE<0>(sc.v115);
  const Vec4 v116_0 = SplatBE<0>(sc.v116);
  const Vec4 sp0_2v = VSplat(sp0_2);
  const Vec4 pw_scale = VSplat(GetBE<3>(sc.v122) * sp0_3);
#endif

  for (uint32_t row = 0; row < 32u; ++row) {
    const float sin_th_s = tt.sin_th[row];
    const float k = std::clamp((tt.theta[row] - sp0_0) * sp0_1, 0.0f, 1.0f);
    const float k2_s = k * k;
    const float dir_z_row = tt.dir_z[row];

    // Row-constant selection & unphased base color
    const bool active = !(v118_s > dir_z_row);
    const float sel0 = active ? sel0_base : v_zero_s;
    const float sel1 = active ? sel1_base : v_zero_s;
    const float sel2 = active ? sel2_base : v_zero_s;
    const float sel3 = active ? sel3_base : v_zero_s;
    const float sel_min = (sel3 < sel2) ? sel3 : sel2;
    const float s0_0 = sel_min * dir_z_row;
    const float s0_1 = sel2 * dir_z_row;
    const float w0 = (sp1_1 * s0_0 + c_neg06_0) * c_5e50_0;
    const float w1 = (sp1_1 * s0_1 + c_neg06_1) * c_5e50_1;
    const float w2 = (sp1_1 * s0_0 + c_neg06_2) * c_5e50_2;
    const float w3 = std::clamp(sp1_0 * s0_0, 0.0f, 1.0f);
    const float wc0 = std::clamp(w0, 0.0f, 1.0f);
    const float wc2 = std::clamp(w2, 0.0f, 1.0f);

    float base_col_s[3];
    float diff_v122_s[3];
    for (int ch = 0; ch < 3; ++ch) {
      const float v41 = v124_c[ch] * w1 + v125_c[ch];
      const float c_lerp = v124_c[ch] * wc0 + v125_c[ch];
      float bc = (v62_c[ch] - c_lerp) * wc2 + c_lerp;
      bc = (v41 - bc) * w3 + bc;
      base_col_s[ch] = bc;
      diff_v122_s[ch] = v122_c[ch] - bc;
    }
    const float fog_a = (v63_1 - v63_0) * w3 + v63_0;
    const float out_a_f = std::clamp(1.0f - fog_a, 0.0f, 1.0f) * 255.0f;

    const Vec4 *sp_arr =
        (row == 0u || tt.same_phi) ? tt.sin_phi_r0 : tt.sin_phi_r1;
    const Vec4 *cp_arr =
        (row == 0u || tt.same_phi) ? tt.cos_phi_r0 : tt.cos_phi_r1;

    uint8_t *p = row_ptr;
#if defined(__aarch64__)
    const uint32x4_t a_u32 = vdupq_n_u32(uint32_t(out_a_f));
#else
    const uint8_t a_u8 = uint8_t(out_a_f);
#endif
    if (sel0 == 0.0f && sel1 == 0.0f) {
      // Exp2Poly(0) == 1.0 -> fog == 0 -> all RGB channels == 0.
#if defined(__aarch64__)
      uint32_t *pu = reinterpret_cast<uint32_t *>(p);
      for (int g = 0; g < 8; ++g, pu += 4) {
        vst1q_u32(pu, a_u32);
      }
#else
      for (int i = 0; i < 32; ++i, p += 4) {
        p[0] = a_u8;
        p[1] = 0u;
        p[2] = 0u;
        p[3] = 0u;
      }
#endif
    } else {
      const bool single_exp = (w3 == 0.0f) || (w3 == 1.0f) || (sel0 == sel1);
#if defined(__aarch64__)
      const float32x4_t v_base =
          VSet4(base_col_s[0], base_col_s[1], base_col_s[2], sel0).v;
      const float32x4_t v_diff =
          VSet4(diff_v122_s[0], diff_v122_s[1], diff_v122_s[2], sel1).v;
      const float32x4_t v_row = VSet4(w3, dir_z_row * v111_z, k2_s, sin_th_s).v;
      const float32x4_t sel_src = (w3 == 1.0f) ? v_diff : v_base;
      if (single_exp) {
        RenderRowNEON<true>(p, sp_arr, cp_arr, kA, kB, kC, kD, v_base, v_diff,
                            v_row, sel_src, a_u32);
      } else {
        RenderRowNEON<false>(p, sp_arr, cp_arr, kA, kB, kC, kD, v_base, v_diff,
                             v_row, sel_src, a_u32);
      }
#else
      const Vec4 sin_th = VSplat(sin_th_s);
      const Vec4 k2 = VSplat(k2_s);
      const Vec4 v_dz_v111 = VSplat(dir_z_row * v111_z);
      const Vec4 w3_v = VSplat(w3);
      const Vec4 sel0_v = VSplat(sel0);
      const Vec4 sel1_v = VSplat(sel1);
      Vec4 base_col[3], diff_v122[3];
      for (int ch = 0; ch < 3; ++ch) {
        base_col[ch] = VSplat(base_col_s[ch]);
        diff_v122[ch] = VSplat(diff_v122_s[ch]);
      }
      const Vec4 sel_single = (w3 == 1.0f) ? sel1_v : sel0_v;
      for (int g = 0; g < 8; ++g) {
        const Vec4 dx = VMul(cp_arr[g], sin_th);
        const Vec4 dy = VMul(sp_arr[g], sin_th);
        const Vec4 dp = VMadd(dx, v111_x, VMadd(dy, v111_y, v_dz_v111));
        const Vec4 dp_neg = VMadd(sp1_2, dp, sp1_3);
        const Vec4 dp_sq = VMul(dp_neg, VAndAbs(dp_neg));

        const Vec4 rx = VSub(r_off_x, VMul(dx, v61_3));
        const Vec4 ry = VSub(r_off_y, VMul(dy, v61_3));
        const Vec4 r2 = VMadd(rx, rx, VMul(ry, ry));
        const Vec4 r_dist = VMul(r2, VRsqrte(r2));
        const Vec4 r_alpha =
            VMinFp(VMaxFp(VMadd(r_dist, v115_0, v116_0), sp0_2v), v_one);

        const Vec4 k_phase = Clamp01(VMul(k2, dp_sq));
        const Vec4 pw = VMul(k_phase, pw_scale);

        Vec4 out_c[3];
        if (single_exp) {
          for (int ch = 0; ch < 3; ++ch) {
            const Vec4 col_v = VMadd(diff_v122[ch], pw, base_col[ch]);
            const Vec4 fog = VSub(v_one, Exp2Poly(VMul(col_v, sel_single)));
            out_c[ch] = VMul(Clamp01(VMul(r_alpha, fog)), v_255);
          }
        } else {
          for (int ch = 0; ch < 3; ++ch) {
            const Vec4 col_v = VMadd(diff_v122[ch], pw, base_col[ch]);
            const Vec4 e1 = Exp2Poly(VMul(col_v, sel0_v));
            const Vec4 e2 = Exp2Poly(VMul(sel1_v, col_v));
            const Vec4 a1 = VSub(v_one, e1);
            const Vec4 a2 = VSub(v_one, e2);
            const Vec4 fog = VMadd(VSub(a2, a1), w3_v, a1);
            out_c[ch] = VMul(Clamp01(VMul(r_alpha, fog)), v_255);
          }
        }
        for (int i = 0; i < 4; ++i) {
          p[0] = a_u8;
          p[1] = uint8_t(out_c[0].f[i]);
          p[2] = uint8_t(out_c[1].f[i]);
          p[3] = uint8_t(out_c[2].f[i]);
          p += 4;
        }
      }
#endif
    }
    row_ptr += 256u;
  }
}

[[gnu::always_inline]] inline uint32_t
AtomicAddBE32(uint8_t *base, uint32_t guest_va, uint32_t add) {
  uint32_t *p = reinterpret_cast<uint32_t *>(::banjo::hot::Raw(base, guest_va));
  uint32_t cur_raw = __atomic_load_n(p, __ATOMIC_RELAXED);
  for (;;) {
    const uint32_t cur = __builtin_bswap32(cur_raw);
    const uint32_t next = cur + add;
    const uint32_t next_raw = __builtin_bswap32(next);
    if (__atomic_compare_exchange_n(p, &cur_raw, next_raw, true,
                                    __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) {
      ::banjo::hot::Card(base, guest_va, 4u);
      return next;
    }
  }
}

[[gnu::always_inline]] inline uint32_t AtomicIncBE32(uint8_t *base,
                                                     uint32_t guest_va) {
  return AtomicAddBE32(base, guest_va, 1u);
}

[[gnu::always_inline]] inline bool Overlap(uint32_t a, uint64_t n, uint32_t b,
                                           uint64_t m) {
  return uint64_t(a) < uint64_t(b) + m && uint64_t(b) < uint64_t(a) + n;
}

template <class S>
[[gnu::always_inline]] inline bool Run(PPCContext &__restrict ctx,
                                       uint8_t *base, [[maybe_unused]] S &s) {
  if (!On(kSdFogLut)) [[unlikely]]
    return false;
  if (s.Open()) [[unlikely]]
    return false;
  const uint32_t jp = ctx.r5.u32;
  if ((jp & 15u) != 0u || !detail::Straight(jp, 64u)) [[unlikely]]
    return false;

  const uint8_t *jptr = ::banjo::hot::Raw(base, jp);
  const uint32_t p16 = ReadBE32(jptr + 16u);
  const uint32_t p20 = ReadBE32(jptr + 20u);
  const uint32_t out_base0 = ReadBE32(jptr + 24u);
  const uint32_t atomic_ptr = ReadBE32(jptr + 32u);
  const uint32_t slice_limit = ReadBE32(jptr + 52u);
  if (slice_limit > 256u) [[unlikely]]
    return false;
  if ((atomic_ptr & 3u) != 0u || !detail::Straight(atomic_ptr, 4u) ||
      !detail::Straight(p16, 16u) || !detail::Straight(p20, 256u) ||
      !detail::Straight(0x82000CACu, 4u) ||
      !detail::Straight(0x82009624u, 4u) ||
      !detail::Straight(0x82078F40u, 32u) ||
      !detail::Straight(0x82078F60u, 16u) ||
      !detail::Straight(0x82078F90u, 16u)) [[unlikely]]
    return false;
  if (slice_limit > 0u) {
    const uint64_t out_total = uint64_t(slice_limit) * 8192ull;
    if ((out_base0 & 3u) != 0u || out_total > 0xFFFFFFFFull ||
        !detail::Straight(out_base0, uint32_t(out_total)) ||
        Overlap(out_base0, out_total, jp, 64ull) ||
        Overlap(out_base0, out_total, atomic_ptr, 4ull) ||
        Overlap(out_base0, out_total, p16, 16ull) ||
        Overlap(out_base0, out_total, p20, 256ull)) [[unlikely]]
      return false;
  }

  s.Hand(kSdFogLut, slice_limit);
  ctx.fpscr.disableFlushMode();

  const uint8_t *r7 = ::banjo::hot::Raw(base, p16);
  const uint8_t *r9 = ::banjo::hot::Raw(base, p20);

  const double f13_in = double(ReadBEF32(r7 + 12u));
  const double f12_in = double(ReadBEF32(r7 + 8u));
  const double f11_s = double(float(f13_in - f12_in));
  const double f25 = double(ReadBEF32(r9 + 160u));
  const double f10_in = double(ReadBEF32(r9 + 164u));
  const double f9_s = double(float(f10_in - f25));
  const double f8_s = double(float(double(-1.0f) / f13_in));
  const uint32_t fb7 = rex::ppc::QuietSingleBits(ReadBE32(r7 + 0u));
  const uint32_t fb6 = rex::ppc::QuietSingleBits(ReadBE32(r7 + 4u));
  const double f29_init = double(ReadBEF32(r9 + 168u));
  const double f4_s = double(float(f13_in / f11_s));
  const uint32_t fb31 =
      rex::ppc::QuietSingleBits(ReadBE32(::banjo::hot::Raw(base, 0x82000CACu)));
  const double f20 = double(float(f9_s * double(ScaleConst(0x3D000000u))));
  const float f5_31 =
      ScaleConst(rex::ppc::QuietSingleBits(ReadBE32(jptr + 44u)));
  const uint32_t fb3 = rex::ppc::QuietSingleBits(ReadBE32(r9 + 240u));
  const uint32_t fb2 = rex::ppc::QuietSingleBits(ReadBE32(r9 + 244u));
  const float f19_val = ReadBEF32(r9 + 68u);
  const float f18_val = ReadBEF32(r9 + 228u);
  const float f23_val = ReadBEF32(r9 + 76u);
  const double f1_s = double(float(f8_s * f4_s));
  const double f27 = double(ReadBEF32(r9 + 248u));
  const double f22 = double(ReadBEF32(r9 + 252u));
  const double f26 = double(ReadBEF32(r9 + 220u));
  const float f0_in =
      ScaleConst(rex::ppc::QuietSingleBits(ReadBE32(jptr + 40u)));
  const uint32_t fb13 = rex::ppc::QuietSingleBits(ReadBE32(r9 + 192u));
  const uint32_t fb12 = rex::ppc::QuietSingleBits(ReadBE32(r9 + 232u));
  const uint32_t fb11 = rex::ppc::QuietSingleBits(ReadBE32(r9 + 236u));
  const uint32_t fb28 =
      rex::ppc::QuietSingleBits(ReadBE32(::banjo::hot::Raw(base, 0x82009624u)));
  const double f30 = double(ReadBEF32(r9 + 64u));

  uint32_t slice = AtomicIncBE32(base, atomic_ptr) - 1u;
  if (slice >= slice_limit)
    return true;

  const Vec4 v59_halfpi = VSplat(ScaleConst(0x3FC90FDBu));
  const Vec4 v109_step = VSetBE(0.0f, ScaleConst(0x3E490FDBu), 0.0f, 0.0f);
  const Vec4 v89_row1 = VSetBE(1.0f, 0.0f, 0.0f, 0.0f);
  const Vec4 v90_rowstep =
      VSetBE(ScaleConst(0x3DC90FDBu), ScaleConst(0xC0490FDBu), 0.0f, 0.0f);
  const float f31_s = ScaleConst(fb31);
  const float f28_s = ScaleConst(fb28);
  const float fb3_s = ScaleConst(fb3);
  const float fb2_s = ScaleConst(fb2);
  const float f1_sf = float(f1_s);
  const float f4_sf = float(f4_s);
  const float f29_sf = float(f29_init);

  const double f0_pre = double(float(f29_init * f26));
  const float f11_neg = -float(f29_init * f30);
  const double f12_pre = double(float(f0_pre * f30));
  const double f24_exp = -f12_pre;
  const double f29_den = double(float(f22 - f27));

  ctx.fpscr.enableFlushModeUnconditional();
  const Vec4 v124_init = LoadBE4Rev(r9 + 80u);
  const float v123_s = Lane0(v124_init);
  const float v91_s = Lane0(VRefp(VSub(v59_halfpi, SplatBE<3>(v124_init))));

  const Vec4 ang0 = LoadBE4Rev(::banjo::hot::Raw(base, 0x82078F90u));
  const Vec4 c_sin_init = LoadBE4Rev(::banjo::hot::Raw(base, 0x82078F50u));
  const Vec4 c_cos_init = LoadBE4Rev(::banjo::hot::Raw(base, 0x82078F40u));
  const Vec4 c_5e50_init = LoadBE4Rev(::banjo::hot::Raw(base, 0x82078F60u));
  const Vec4 v111_init = LoadBE4Rev(r9 + 16u);
  const Vec4 v112_init = LoadBE4Rev(jptr + 0u);
  const Vec4 v122_init = LoadBE4Rev(r9 + 128u);
  const Vec4 v125_init = LoadBE4Rev(r9 + 96u);
  const Vec4 v124_sub = VSub(v124_init, v125_init);
  const Vec4 r9_112_init = LoadBE4Rev(r9 + 112u);

  static const TrigTable trig_table = [&]() {
    TrigTable t{};
    BuildTrigTable(t, ang0, v109_step, v89_row1, v90_rowstep, c_sin_init,
                   c_cos_init);
    return t;
  }();

  do {
    const bool is_last = (slice == 31u);

    ctx.fpscr.disableFlushMode();
    const uint32_t out_slice = ReadBE32(jptr + 24u) + (slice << 13);
    const double f0_d =
        is_last ? f29_init : double(float(double(int64_t(slice)) * f20));
    const float f0_s = float(f0_d);
    const float f8_neg = -float(f0_d * f30);
    const double f13_d = double(float(f0_d + f25));
    const double f12_d = double(float(f0_d * f26));
    const double f10_d = double(float(f13_d - f27));
    const double f9_d = double(float(f12_d * f30));
    const double f7_d = double(float(f10_d / f29_den));
    const double f6_d = (f7_d >= 0.0) ? f7_d : double(f31_s);
    const double f5_d = double(float(f6_d - double(f28_s)));
    const float f4_c = (f5_d >= 0.0) ? f28_s : float(f6_d);

    // exp(-f9_d) and exp(-f12_pre) using exact n_sd_exp semantics
    // (disableFlushMode active above)
    auto sd_exp_d = [](double x) -> float {
      if (x >= 709.782712893385)
        return INFINITY;
      if (x <= -708.396418532265)
        return 0.0f;
      return float(std::exp(x));
    };
    const float f3_exp = sd_exp_d(-f9_d);
    const float f2_exp = sd_exp_d(f24_exp);

    ctx.fpscr.enableFlushMode();
    uint8_t *row_ptr = ::banjo::hot::Raw(base, out_slice);
    ::banjo::hot::Card(base, out_slice, 8192u);

    // Populate SliceConst after exp / memset so no Vec4 lives across calls.
    SliceConst sc{};
    sc.c_sin = c_sin_init;
    sc.c_cos = c_cos_init;
    sc.c_5e50 = c_5e50_init;
    sc.c_neg06 =
        VSetBE(ScaleConst(0xBF19999Au), 0.0f, ScaleConst(0xBF19999Au), 0.0f);
    sc.v111 = v111_init;
    sc.v112 = v112_init;
    sc.v115 = VSetBE(f1_sf, f31_s, f31_s, f31_s);
    sc.v116 = VSetBE(f4_sf, f31_s, f31_s, f31_s);
    sc.v117 = VSetBE(ScaleConst(fb7), ScaleConst(fb6), f4_sf, f1_sf);
    sc.v122 = v122_init;
    sc.v125 = v125_init;
    sc.v124 = v124_sub;
    sc.v62 = is_last ? VSetBE(ScaleConst(fb13), ScaleConst(fb12),
                              ScaleConst(fb11), f28_s)
                     : r9_112_init;
    sc.v63 = VSetBE(f3_exp, f2_exp, f31_s, f31_s);
    sc.v61_p256 = VSetBE(f8_neg, f11_neg, f29_sf, f0_s);
    sc.sp0 = VSetBE(v123_s, v91_s, f0_in, f4_c);
    sc.sp1 = VSetBE(f23_val, is_last ? f18_val : f19_val, fb3_s, fb2_s);
    sc.v118 = is_last ? VSplat(f5_31) : VSplat(-1.0f);

    RenderSlice(row_ptr, trig_table, sc);

    slice = AtomicIncBE32(base, atomic_ptr) - 1u;
  } while (slice < slice_limit);

  return true;
}

} // namespace sd_fog_lut

namespace n_sd_fog_lut_82700BE0 {
template <class S>
[[gnu::always_inline]] inline bool
Native(PPCContext &__restrict ctx, uint8_t *base, [[maybe_unused]] S &s) {
  return sd_fog_lut::Run(ctx, base, s);
}
} // namespace n_sd_fog_lut_82700BE0

// ============================================================================
// Hand-written native for sub_826F5CF8 (32x32 tiled occlusion/ID buffer scan).
// Scans width x height from startY, computing global uint32 min/max + 256
// bucket bounding boxes for (raw >> 20) >= 3840 (raw >= 0xF0000000u), then
// calls sub_828579B8 and sub_82857658 cleanly through C.
// ============================================================================
namespace sd_tile_cull {

[[gnu::always_inline]] inline uint32_t LoadBE32(const uint8_t *p) {
  uint32_t v;
  std::memcpy(&v, p, 4);
#if defined(_MSC_VER)
  return _byteswap_ulong(v);
#else
  return __builtin_bswap32(v);
#endif
}

[[gnu::always_inline]] inline void StoreBE32(uint8_t *p, uint32_t v) {
#if defined(_MSC_VER)
  v = _byteswap_ulong(v);
#else
  v = __builtin_bswap32(v);
#endif
  std::memcpy(p, &v, 4);
}

[[gnu::always_inline]] inline void
UpdateBucketSpan(uint32_t local[257][4], const uint32_t *h, uint32_t count,
                 uint32_t base_x, uint32_t y) {
  uint32_t prev_idx = 0xFFFFFFFFu;
  uint32_t span_min_x = 0u, span_max_x = 0u;
  auto flush = [&]() {
    if (prev_idx != 0xFFFFFFFFu) {
      uint32_t *b = local[prev_idx + 1u];
      if (span_min_x < b[0])
        b[0] = span_min_x;
      if (span_max_x > b[1])
        b[1] = span_max_x;
      if (y < b[2])
        b[2] = y;
      if (y > b[3])
        b[3] = y;
    }
  };
  for (uint32_t c = 0; c < count; ++c) {
    const uint32_t v = h[c];
    if (v >= 0xF0000000u) {
      const uint32_t idx = (v >> 20) & 0xFFu;
      const uint32_t x = base_x + c;
      if (idx == prev_idx) {
        span_max_x = x;
      } else {
        flush();
        prev_idx = idx;
        span_min_x = x;
        span_max_x = x;
      }
    }
  }
  flush();
}

template <class C, class S>
[[gnu::noinline]] static bool Run(PPCContext &__restrict ctx, uint8_t *base,
                                  [[maybe_unused]] S &s) {
  if (!On(kSdTileCull)) [[unlikely]]
    return false;

  const uint32_t r1_orig = ctx.r1.u32;
  const uint32_t r4_in = ctx.r4.u32;
  const uint32_t job = ctx.r5.u32;

  const uint8_t *job_ptr = ::banjo::hot::Raw(base, job);
  const uint32_t arg7 = LoadBE32(job_ptr + 0u);
  const uint32_t width = LoadBE32(job_ptr + 4u);
  const uint32_t height = LoadBE32(job_ptr + 8u);
  const uint32_t startY = LoadBE32(job_ptr + 12u);
  const uint32_t pData = LoadBE32(job_ptr + 16u);
  const uint32_t atomicAddr = LoadBE32(job_ptr + 20u);

  const uint32_t frame = r1_orig - 4688u;
  const uint32_t buckets = (frame + 335u) & ~0x7Fu;
  if (!s.Note(frame, 4u) || !s.Note(buckets, 8u) ||
      !s.Note(buckets + 16u, 4096u)) [[unlikely]]
    return true;
  StoreBE32(::banjo::hot::Raw(base, frame), r1_orig);
  ::banjo::hot::Card(base, frame, 4u);
  ::banjo::hot::Card(base, buckets, 4112u);

  s.Hand(kSdTileCull, width);

  alignas(16) uint32_t local[257][4];
  local[0][0] = 0xFFFFFFFFu;
  local[0][1] = 0u;
  local[0][2] = 0u;
  local[0][3] = 0u;
  for (uint32_t i = 1u; i <= 256u; ++i) {
    local[i][0] = 0xFFFFFFFFu;
    local[i][1] = 0u;
    local[i][2] = 0xFFFFFFFFu;
    local[i][3] = 0u;
  }

  uint32_t gMin = 0xFFFFFFFFu;
  uint32_t gMax = 0u;

  auto process_tile = [&](uint32_t base_x, uint32_t base_y, uint32_t cols,
                          uint32_t rows, uint32_t tile_va) {
    const uint8_t *tile = ::banjo::hot::Raw(base, tile_va);
#if defined(__aarch64__)
    if (cols == 32u) {
      uint32x4_t tileMin = vdupq_n_u32(0xFFFFFFFFu);
      uint32x4_t tileMax = vdupq_n_u32(0u);
      for (uint32_t r = 0u; r < rows; ++r) {
        const uint8_t *row_u8 = tile + r * 128u;
        if (r + 2u < rows) {
          __builtin_prefetch(row_u8 + 256u, 0, 3);
          __builtin_prefetch(row_u8 + 320u, 0, 3);
        }
        for (uint32_t c = 0u; c < 32u; c += 16u) {
          const uint8_t *p = row_u8 + c * 4u;
          const uint32x4_t v0 = vreinterpretq_u32_u8(vrev32q_u8(vld1q_u8(p)));
          const uint32x4_t v1 =
              vreinterpretq_u32_u8(vrev32q_u8(vld1q_u8(p + 16u)));
          const uint32x4_t v2 =
              vreinterpretq_u32_u8(vrev32q_u8(vld1q_u8(p + 32u)));
          const uint32x4_t v3 =
              vreinterpretq_u32_u8(vrev32q_u8(vld1q_u8(p + 48u)));
          tileMin = vminq_u32(tileMin,
                              vminq_u32(vminq_u32(v0, v1), vminq_u32(v2, v3)));
          tileMax = vmaxq_u32(tileMax,
                              vmaxq_u32(vmaxq_u32(v0, v1), vmaxq_u32(v2, v3)));
        }
      }
      const uint32_t tMin = vminvq_u32(tileMin);
      const uint32_t tMax = vmaxvq_u32(tileMax);
      if (tMax >= 0xF0000000u) [[unlikely]] {
        for (uint32_t r = 0u; r < rows; ++r) {
          const uint8_t *row_u8 = tile + r * 128u;
          for (uint32_t c = 0u; c < 32u; c += 16u) {
            const uint8_t *p = row_u8 + c * 4u;
            const uint32x4_t v0 = vreinterpretq_u32_u8(vrev32q_u8(vld1q_u8(p)));
            const uint32x4_t v1 =
                vreinterpretq_u32_u8(vrev32q_u8(vld1q_u8(p + 16u)));
            const uint32x4_t v2 =
                vreinterpretq_u32_u8(vrev32q_u8(vld1q_u8(p + 32u)));
            const uint32x4_t v3 =
                vreinterpretq_u32_u8(vrev32q_u8(vld1q_u8(p + 48u)));
            const uint32x4_t chunkMax =
                vmaxq_u32(vmaxq_u32(v0, v1), vmaxq_u32(v2, v3));
            if (vmaxvq_u32(chunkMax) >= 0xF0000000u) {
              alignas(16) uint32_t tmp[16];
              vst1q_u32(tmp, v0);
              vst1q_u32(tmp + 4, v1);
              vst1q_u32(tmp + 8, v2);
              vst1q_u32(tmp + 12, v3);
              UpdateBucketSpan(local, tmp, 16u, base_x + c, base_y + r);
            }
          }
        }
      }
      if (tMin < gMin)
        gMin = tMin;
      if (tMax > gMax)
        gMax = tMax;
      return;
    }
#endif
    for (uint32_t r = 0u; r < rows; ++r) {
      const uint8_t *row_u8 = tile + r * 128u;
      const uint32_t y = base_y + r;
      uint32_t buf[32];
      uint32_t rMin = 0xFFFFFFFFu, rMax = 0u;
      for (uint32_t c = 0u; c < cols; ++c) {
        const uint32_t v = LoadBE32(row_u8 + c * 4u);
        buf[c] = v;
        if (v < rMin)
          rMin = v;
        if (v > rMax)
          rMax = v;
      }
      if (rMin < gMin)
        gMin = rMin;
      if (rMax > gMax)
        gMax = rMax;
      if (rMax >= 0xF0000000u)
        UpdateBucketSpan(local, buf, cols, base_x, y);
    }
  };

  const uint32_t stride_pixels = (width + 31u) & ~31u;
  uint32_t tile_va = pData + stride_pixels * startY * 4u;
  const uint32_t full_y = height >> 5;
  const uint32_t rem_y = height & 31u;
  const uint32_t full_x = width >> 5;
  const uint32_t rem_x = width & 31u;

  for (uint32_t ty = 0u; ty < full_y; ++ty) {
    const uint32_t base_y = startY + ty * 32u;
    for (uint32_t tx = 0u; tx < full_x; ++tx) {
      process_tile(tx * 32u, base_y, 32u, 32u, tile_va);
      tile_va += 4096u;
    }
    if (rem_x) {
      process_tile(full_x * 32u, base_y, rem_x, 32u, tile_va);
      tile_va += 4096u;
    }
  }
  if (rem_y) {
    const uint32_t base_y = startY + full_y * 32u;
    for (uint32_t tx = 0u; tx < full_x; ++tx) {
      process_tile(tx * 32u, base_y, 32u, rem_y, tile_va);
      tile_va += 4096u;
    }
    if (rem_x) {
      process_tile(full_x * 32u, base_y, rem_x, rem_y, tile_va);
      tile_va += 4096u;
    }
  }

  uint8_t *buckets_ptr = ::banjo::hot::Raw(base, buckets);
  StoreBE32(buckets_ptr + 0u, gMin);
  StoreBE32(buckets_ptr + 4u, gMax);
#if defined(__aarch64__)
  for (uint32_t i = 1u; i <= 256u; ++i) {
    const uint32x4_t v = vld1q_u32(local[i]);
    vst1q_u8(buckets_ptr + i * 16u, vrev32q_u8(vreinterpretq_u8_u32(v)));
  }
#else
  for (uint32_t i = 1u; i <= 256u; ++i) {
    uint8_t *dst = buckets_ptr + i * 16u;
    StoreBE32(dst + 0u, local[i][0]);
    StoreBE32(dst + 4u, local[i][1]);
    StoreBE32(dst + 8u, local[i][2]);
    StoreBE32(dst + 12u, local[i][3]);
  }
#endif

  ctx.r1.u32 = frame;
  ctx.r3.u64 = r4_in;
  ctx.r4.u64 = 0x8200DFA8u;
  ctx.r5.u64 = buckets;
  ctx.r6.u64 = 4112u;
  ctx.r7.u64 = arg7;
  ctx.r8.u64 = 4112u;
  C::sub_8286E9D8(ctx, base, s);

  ctx.r3.u64 = atomicAddr;
  ctx.r4.u64 = 1u;
  C::sub_8286E770(ctx, base, s);

  ctx.r1.u32 = r1_orig;
  return true;
}

} // namespace sd_tile_cull

namespace n_sd_tile_cull_82704B70 {
template <class C, class S>
[[gnu::always_inline]] inline bool
Native(PPCContext &__restrict ctx, uint8_t *base, [[maybe_unused]] S &s) {
  return sd_tile_cull::Run<C>(ctx, base, s);
}
} // namespace n_sd_tile_cull_82704B70

// ============================================================================
// Hand-written NEON native for sub_8232F3A0 (frustum, screen-size, and
// software Hi-Z occlusion culler, including inlined sub_82324248).
// Eliminates stack spills, unaligned VectorMaskL/R shuffles, 40 per-item
// guest-stack REX_CARD stores, and speculative 8-corner 1/w projection on
// frustum/size-culled items.
// ============================================================================
namespace sd_cull {

[[gnu::always_inline]] inline uint32_t LoadBE32(const uint8_t *p) {
  uint32_t v;
  std::memcpy(&v, p, 4);
#if defined(_MSC_VER)
  return _byteswap_ulong(v);
#else
  return __builtin_bswap32(v);
#endif
}

[[gnu::always_inline]] inline uint16_t LoadBE16(const uint8_t *p) {
  uint16_t v;
  std::memcpy(&v, p, 2);
#if defined(_MSC_VER)
  return _byteswap_ushort(v);
#else
  return __builtin_bswap16(v);
#endif
}

[[gnu::always_inline]] inline float LoadBEf32(const uint8_t *p) {
  const uint32_t u = LoadBE32(p);
  float f;
  std::memcpy(&f, &u, 4);
  return f;
}

[[gnu::always_inline]] inline void StoreBE32(uint8_t *p, uint32_t v) {
#if defined(_MSC_VER)
  v = _byteswap_ulong(v);
#else
  v = __builtin_bswap32(v);
#endif
  std::memcpy(p, &v, 4);
}

[[gnu::always_inline]] inline void StoreBEf32(uint8_t *p, float f) {
  uint32_t u;
  std::memcpy(&u, &f, 4);
  StoreBE32(p, u);
}

[[gnu::always_inline]] inline bool
TestHiZ(const uint8_t *z_fine, const uint8_t *z_coarse, uint32_t minX,
        uint32_t minY, uint32_t maxX, uint32_t maxY, uint32_t minZ_u) {
  if (minZ_u <= 128u) {
    return true;
  }
  const uint16_t testZ = uint16_t((minZ_u - 128u) & 0xFFFFu);
  if (minX > 127u)
    minX = 127u;
  if (minY > 127u)
    minY = 127u;
  if (maxX > 127u)
    maxX = 127u;
  if (maxY > 127u)
    maxY = 127u;
  if (minX > maxX || minY > maxY) {
    return false;
  }

  const uint32_t tx0 = minX >> 3u;
  const uint32_t tx1 = maxX >> 3u;
  const uint32_t lx0 = minX & 7u;
  const uint32_t lx1 = maxX & 7u;

#if defined(__aarch64__)
  static constexpr uint16_t kLaneIds0[8] = {0, 1, 2, 3, 4, 5, 6, 7};
  static constexpr uint16_t kLaneIds8[8] = {8, 9, 10, 11, 12, 13, 14, 15};
  const uint16x8_t lanes0 = vld1q_u16(kLaneIds0);
  const uint16x8_t lanes8 = vld1q_u16(kLaneIds8);
  const uint16x8_t vtestZ = vdupq_n_u16(testZ);
  const uint16x8_t left_mask = vcgeq_u16(lanes0, vdupq_n_u16(uint16_t(lx0)));
  const uint16x8_t right_mask = vcleq_u16(lanes0, vdupq_n_u16(uint16_t(lx1)));

  if (tx0 == tx1) {
    const uint16x8_t mask = vandq_u16(left_mask, right_mask);
    const uint8_t *p = z_fine + minY * 256u + tx0 * 16u;
    for (uint32_t y = minY; y <= maxY; ++y, p += 256u) {
      const uint16x8_t z = vreinterpretq_u16_u8(vrev16q_u8(vld1q_u8(p)));
      const uint16x8_t hit = vandq_u16(vcgtq_u16(z, vtestZ), mask);
      if (vmaxvq_u32(vreinterpretq_u32_u16(hit)) != 0u) {
        return true;
      }
    }
    return false;
  }

  if (tx1 == tx0 + 1u) {
    const uint8_t *p0 = z_fine + minY * 256u + tx0 * 16u;
    const uint8_t *p1 = p0 + 16u;
    for (uint32_t y = minY; y <= maxY; ++y, p0 += 256u, p1 += 256u) {
      const uint16x8_t z0 = vreinterpretq_u16_u8(vrev16q_u8(vld1q_u8(p0)));
      const uint16x8_t z1 = vreinterpretq_u16_u8(vrev16q_u8(vld1q_u8(p1)));
      const uint16x8_t h0 = vandq_u16(vcgtq_u16(z0, vtestZ), left_mask);
      const uint16x8_t h1 = vandq_u16(vcgtq_u16(z1, vtestZ), right_mask);
      if (vmaxvq_u32(vreinterpretq_u32_u16(vorrq_u16(h0, h1))) != 0u) {
        return true;
      }
    }
    return false;
  }

  const uint16x8_t vtx0 = vdupq_n_u16(uint16_t(tx0));
  const uint16x8_t vtx1 = vdupq_n_u16(uint16_t(tx1));
  const uint16x8_t coarse0_mask =
      vandq_u16(vcgtq_u16(lanes0, vtx0), vcltq_u16(lanes0, vtx1));
  const uint16x8_t coarse1_mask =
      vandq_u16(vcgtq_u16(lanes8, vtx0), vcltq_u16(lanes8, vtx1));
  const uint8_t *p0 = z_fine + minY * 256u + tx0 * 16u;
  const uint8_t *p1 = z_fine + minY * 256u + tx1 * 16u;
  const uint8_t *pc = z_coarse + minY * 32u;
  for (uint32_t y = minY; y <= maxY; ++y, p0 += 256u, p1 += 256u, pc += 32u) {
    const uint16x8_t z0 = vreinterpretq_u16_u8(vrev16q_u8(vld1q_u8(p0)));
    const uint16x8_t z1 = vreinterpretq_u16_u8(vrev16q_u8(vld1q_u8(p1)));
    const uint16x8_t c0 = vreinterpretq_u16_u8(vrev16q_u8(vld1q_u8(pc)));
    const uint16x8_t c1 = vreinterpretq_u16_u8(vrev16q_u8(vld1q_u8(pc + 16u)));
    const uint16x8_t h0 = vandq_u16(vcgtq_u16(z0, vtestZ), left_mask);
    const uint16x8_t h1 = vandq_u16(vcgtq_u16(z1, vtestZ), right_mask);
    const uint16x8_t h2 = vandq_u16(vcgtq_u16(c0, vtestZ), coarse0_mask);
    const uint16x8_t h3 = vandq_u16(vcgtq_u16(c1, vtestZ), coarse1_mask);
    const uint16x8_t any = vorrq_u16(vorrq_u16(h0, h1), vorrq_u16(h2, h3));
    if (vmaxvq_u32(vreinterpretq_u32_u16(any)) != 0u) {
      return true;
    }
  }
  return false;
#else
  for (uint32_t y = minY; y <= maxY; ++y) {
    const uint8_t *pf0 = z_fine + y * 256u + tx0 * 16u;
    const uint8_t *pf1 = z_fine + y * 256u + tx1 * 16u;
    const uint8_t *pc = z_coarse + y * 32u;
    if (tx0 == tx1) {
      for (uint32_t lx = lx0; lx <= lx1; ++lx) {
        if (LoadBE16(pf0 + lx * 2u) > testZ)
          return true;
      }
    } else {
      for (uint32_t lx = lx0; lx < 8u; ++lx) {
        if (LoadBE16(pf0 + lx * 2u) > testZ)
          return true;
      }
      for (uint32_t lx = 0u; lx <= lx1; ++lx) {
        if (LoadBE16(pf1 + lx * 2u) > testZ)
          return true;
      }
      for (uint32_t tx = tx0 + 1u; tx < tx1; ++tx) {
        if (LoadBE16(pc + tx * 2u) > testZ)
          return true;
      }
    }
  }
  return false;
#endif
}

#if defined(__aarch64__)
[[gnu::noinline]] static bool
TestBoxHiZ(float32x4_t center, float32x4_t hx, float32x4_t hy, float32x4_t hz,
           float occluder_dim, const uint8_t *z_fine, const uint8_t *z_coarse) {
  const float32x4_t ex = vaddq_f32(hx, hx);
  const float32x4_t ey = vaddq_f32(hy, hy);
  const float32x4_t ez = vaddq_f32(hz, hz);
  const float32x4_t exy = vaddq_f32(ex, ey);
  const float32x4_t c0 = vsubq_f32(vsubq_f32(vsubq_f32(center, hx), hy), hz);
  const float32x4_t c1 = vaddq_f32(c0, ex);
  const float32x4_t c2 = vaddq_f32(c0, ey);
  const float32x4_t c3 = vaddq_f32(c0, exy);
  const float32x4_t c4 = vaddq_f32(c0, ez);
  const float32x4_t c5 = vaddq_f32(c1, ez);
  const float32x4_t c6 = vaddq_f32(c2, ez);
  const float32x4_t c7 = vaddq_f32(c3, ez);

  const float32x4_t t01 = vtrn2q_f32(c0, c1);
  const float32x4_t t23 = vtrn2q_f32(c2, c3);
  const float32x4_t t45 = vtrn2q_f32(c4, c5);
  const float32x4_t t67 = vtrn2q_f32(c6, c7);
  const float32x4_t w0123 =
      vcombine_f32(vget_high_f32(t01), vget_high_f32(t23));
  const float32x4_t w4567 =
      vcombine_f32(vget_high_f32(t45), vget_high_f32(t67));
  const float32x4_t zero = vdupq_n_f32(0.0f);
  const float32x4_t one = vdupq_n_f32(1.0f);
  const float32x4_t neg_one = vdupq_n_f32(-1.0f);
  auto rcp4 = [&](float32x4_t w) -> float32x4_t {
    float32x4_t r = vrecpeq_f32(w);
    r = vmulq_f32(r, vrecpsq_f32(w, r));
    r = vmulq_f32(r, vrecpsq_f32(w, r));
    return vbslq_f32(vceqq_f32(w, zero), zero, r);
  };
  const float32x4_t iw0123 = rcp4(w0123);
  const float32x4_t iw4567 = rcp4(w4567);

  auto proj_q = [&](float32x4_t c, float32x4_t iw_splat) -> float32x4_t {
    return vmulq_f32(c, vsetq_lane_f32(1.0f, iw_splat, 3));
  };
  const float32x4_t p0 = proj_q(c0, vdupq_laneq_f32(iw0123, 0));
  const float32x4_t p1 = proj_q(c1, vdupq_laneq_f32(iw0123, 1));
  const float32x4_t p2 = proj_q(c2, vdupq_laneq_f32(iw0123, 2));
  const float32x4_t p3 = proj_q(c3, vdupq_laneq_f32(iw0123, 3));
  const float32x4_t p4 = proj_q(c4, vdupq_laneq_f32(iw4567, 0));
  const float32x4_t p5 = proj_q(c5, vdupq_laneq_f32(iw4567, 1));
  const float32x4_t p6 = proj_q(c6, vdupq_laneq_f32(iw4567, 2));
  const float32x4_t p7 = proj_q(c7, vdupq_laneq_f32(iw4567, 3));

  float32x4_t mn =
      vminnmq_f32(vminnmq_f32(vminnmq_f32(p0, p1), vminnmq_f32(p2, p3)),
                  vminnmq_f32(vminnmq_f32(p4, p5), vminnmq_f32(p6, p7)));
  float32x4_t mx =
      vmaxnmq_f32(vmaxnmq_f32(vmaxnmq_f32(p0, p1), vmaxnmq_f32(p2, p3)),
                  vmaxnmq_f32(vmaxnmq_f32(p4, p5), vmaxnmq_f32(p6, p7)));
  const float minW = std::max(vgetq_lane_f32(mn, 3), 1.0f);
  mn = vminnmq_f32(vmaxnmq_f32(mn, neg_one), one);
  mx = vminnmq_f32(vmaxnmq_f32(mx, neg_one), one);

  const float32x4_t xpair = vzip1q_f32(mn, mx);
  const float32x4_t ypair = vzip1q_f32(mx, mn);
  const float32x4_t xy4 =
      vcombine_f32(vget_low_f32(xpair), vget_high_f32(ypair));
  static constexpr float kSignOne[4] = {1.0f, 1.0f, -1.0f, -1.0f};
  const float32x4_t half_dim = vdupq_n_f32(occluder_dim * 0.5f);
  const float32x4_t coords_f =
      vfmaq_f32(half_dim, xy4, vmulq_f32(vld1q_f32(kSignOne), half_dim));
  const int32x4_t coords_i = vcvtq_s32_f32(coords_f);
  const uint32_t minX_px = uint32_t(vgetq_lane_s32(coords_i, 0));
  const uint32_t maxX_px = uint32_t(vgetq_lane_s32(coords_i, 1));
  const uint32_t minY_px = uint32_t(vgetq_lane_s32(coords_i, 2));
  const uint32_t maxY_px = uint32_t(vgetq_lane_s32(coords_i, 3));
  float inv_mw = vrecpes_f32(minW);
  inv_mw = inv_mw * vrecpss_f32(minW, inv_mw);
  inv_mw = inv_mw * vrecpss_f32(minW, inv_mw);
  const uint32_t minZ_u = uint32_t(int32_t((1.0f - inv_mw) * 65536.0f));
  return TestHiZ(z_fine, z_coarse, minX_px, minY_px, maxX_px, maxY_px, minZ_u);
}
#endif

template <class C, class S>
[[gnu::noinline]] static uint32_t
AllocBucket(PPCContext &__restrict ctx, uint8_t *base, S &s, uint32_t r1_orig,
            uint32_t alloc_ptr) {
  ctx.r1.u32 = r1_orig - 128u;
  ctx.r3.u64 = alloc_ptr;
  ctx.r4.u64 = 128u;
  ctx.r5.u64 = 128u;
  C::sub_82268730(ctx, base, s);
  ctx.r1.u32 = r1_orig;
  if (s.Stopped())
    return 0u;
  const uint32_t bucket_va = ctx.r3.u32;
  if (bucket_va == 0u)
    return 0u;
  if (!s.Note(bucket_va + 8u, 120u) || !s.Note(bucket_va + 4u, 4u))
    return 0u;
  return bucket_va;
}

template <class C, class S>
[[gnu::noinline]] static bool Run(PPCContext &__restrict ctx, uint8_t *base,
                                  [[maybe_unused]] S &s) {
  if (!On(kSdCull)) [[unlikely]]
    return false;

  const uint32_t r1_orig = ctx.r1.u32;
  const uint32_t params_va = ctx.r5.u32;
  const uint32_t outer_head = ctx.r6.u32;
  const uint32_t outer_end = ctx.r7.u32;

  const uint8_t *params = ::banjo::hot::Raw(base, params_va);
  const uint32_t zbuf_ptr = LoadBE32(params + 64u);
  const float occluder_dim =
      zbuf_ptr ? float(int32_t(uint16_t(LoadBE16(params + 68u)))) : 0.0f;
  const uint32_t view_index = LoadBE16(params + 70u);
  const uint32_t layer_bit =
      (view_index & 0x20u) ? 0u : (1u << (view_index & 0x1Fu));
  const float min_pixel_size = LoadBEf32(params + 76u);
  const float near_dist_offset = LoadBEf32(params + 80u);
  const float w_near_clamp = LoadBEf32(params + 88u);
  const uint32_t alloc_ptr = LoadBE32(params + 92u);
  const uint32_t atomic_counter_ptr = LoadBE32(params + 96u);

#if defined(__aarch64__)
  const float32x4_t vp0 = sd_skin::LoadBE4(params + 0u).v;
  const float32x4_t vp1 = sd_skin::LoadBE4(params + 16u).v;
  const float32x4_t vp2 = sd_skin::LoadBE4(params + 32u).v;
  const float32x4_t vp3 = sd_skin::LoadBE4(params + 48u).v;
#else
  const sd_skin::Vec4 vp0 = sd_skin::LoadBE4(params + 0u);
  const sd_skin::Vec4 vp1 = sd_skin::LoadBE4(params + 16u);
  const sd_skin::Vec4 vp2 = sd_skin::LoadBE4(params + 32u);
  const sd_skin::Vec4 vp3 = sd_skin::LoadBE4(params + 48u);
#endif
  const uint8_t *z_fine =
      zbuf_ptr ? ::banjo::hot::Raw(base, zbuf_ptr) : nullptr;
  const uint8_t *z_coarse =
      zbuf_ptr ? ::banjo::hot::Raw(base, zbuf_ptr + 32768u) : nullptr;

  s.Hand(kSdCull, 1u);
  ctx.fpscr.enableFlushMode();

  auto claim_batch_idx = [&]() -> uint32_t {
    if (!s.Open() && (atomic_counter_ptr & 3u) == 0u &&
        detail::Straight(atomic_counter_ptr, 4u)) {
      return sd_fog_lut::AtomicAddBE32(base, atomic_counter_ptr, 1u);
    }
    ctx.r3.u64 = atomic_counter_ptr;
    ctx.r4.u64 = 1u;
    C::sub_8286E770(ctx, base, s);
    return ctx.r3.u32;
  };

  uint32_t claimed_idx = claim_batch_idx();
  if (s.Stopped())
    return true;
  uint32_t batch_idx = 0u;

  uint32_t bucket_va = 0u;
  uint32_t bucket_slot = 7u;

  auto flush_bucket = [&](uint32_t cur_outer) {
    if (bucket_va == 0u || bucket_slot == 0u)
      return;
    const uint32_t head_ea = cur_outer + ((view_index + 16u) << 2u);
    if (s.Open())
      return;
    uint32_t *head_ptr =
        reinterpret_cast<uint32_t *>(::banjo::hot::Raw(base, head_ea));
    uint32_t cur_be = __atomic_load_n(head_ptr, __ATOMIC_RELAXED);
    const uint32_t new_be = __builtin_bswap32(bucket_va);
    while (!__atomic_compare_exchange_n(head_ptr, &cur_be, new_be, false,
                                        __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)) {
    }
    ::banjo::hot::Card(base, head_ea, 4u);
    const uint32_t old_head = __builtin_bswap32(cur_be);
    if (s.Note(bucket_va, 4u)) {
      StoreBE32(::banjo::hot::Raw(base, bucket_va), old_head);
      ::banjo::hot::Card(base, bucket_va, 4u);
    }
  };

#if defined(__aarch64__)
  static constexpr uint32_t kSignMask[4] = {0u, 0x80000000u, 0u, 0x80000000u};
  const uint32x4_t sign_mask = vld1q_u32(kSignMask);
  const float32x4_t v_zero = vdupq_n_f32(0.0f);
#else
  const sd_skin::Vec4 v_one = sd_skin::VSplat(1.0f);
#endif

  for (uint32_t cur_outer = (outer_head == outer_end) ? 0u : outer_head;
       cur_outer != 0u && cur_outer != outer_end;) {
    const uint32_t next_outer =
        LoadBE32(::banjo::hot::Raw(base, cur_outer + 4u));
    if (next_outer)
      __builtin_prefetch(::banjo::hot::Raw(base, next_outer), 0, 3);

    for (uint32_t pass = 0u; pass < 2u; ++pass) {
      const uint32_t list_head = cur_outer + (pass == 0u ? 32u : 48u);
      for (uint32_t batch_va =
               LoadBE32(::banjo::hot::Raw(base, list_head + 4u));
           batch_va != list_head;) {
        const uint8_t *bp = ::banjo::hot::Raw(base, batch_va);
        const uint32_t next_batch = LoadBE32(bp + 4u);
        if (next_batch && next_batch != list_head) {
          __builtin_prefetch(::banjo::hot::Raw(base, next_batch), 0, 3);
        }

        if (batch_idx != claimed_idx) {
          ++batch_idx;
          batch_va = next_batch;
          continue;
        }

        const uint32_t items_va = LoadBE32(bp + 8u);
        const uint32_t results_va = LoadBE32(bp + 16u);
        const uint32_t item_count = LoadBE32(bp + 28u);

        if (item_count > 0u) {
#if defined(__aarch64__)
          uint32_t prev_mat_va = 0u;
          float32x4_t w0 = vp0, w1 = vp1, w2 = vp2, w3 = vp3;
#endif
          for (uint32_t i = 0u; i < item_count;) {
            const uint8_t *item = ::banjo::hot::Raw(base, items_va + i * 48u);
            if (i + 1u < item_count) {
              __builtin_prefetch(item + 48u, 0, 3);
              if (i + 2u < item_count) {
                __builtin_prefetch(item + 96u, 0, 3);
              }
            }
            const uint32_t res_ea = results_va ? (results_va + i * 64u) : 0u;
            const uint32_t skip_children = LoadBE16(item + 14u);
            const uint32_t item_layer_mask = LoadBE16(item + 30u);

            if (item_layer_mask & layer_bit) {
              if (res_ea && view_index <= 16u) {
                const uint32_t st_ea = res_ea + view_index;
                if (!s.Note(st_ea, 1u))
                  return true;
                *::banjo::hot::Raw(base, st_ea) = 2u;
                ::banjo::hot::Card(base, st_ea, 1u);
              }
              i += skip_children + 1u;
              continue;
            }

            const uint32_t mat_va = LoadBE32(item + 44u);
            if (i + 1u < item_count) {
              const uint8_t *next_item = item + 48u;
              if ((LoadBE16(next_item + 30u) & layer_bit) == 0u) {
                const uint32_t next_mat = LoadBE32(next_item + 44u);
                if (next_mat != 0u && next_mat != mat_va) {
                  __builtin_prefetch(::banjo::hot::Raw(base, next_mat), 0, 3);
                }
              }
            }
            const float lod_scale =
                std::max(float(uint32_t(LoadBE16(item + 28u))), 1.0f);

#if defined(__aarch64__)
            if (mat_va != prev_mat_va) {
              if (mat_va == 0u) {
                w0 = vp0;
                w1 = vp1;
                w2 = vp2;
                w3 = vp3;
              } else {
                const uint8_t *mp = ::banjo::hot::Raw(base, mat_va);
                const float32x4_t m0 = sd_skin::LoadBE4(mp + 0u).v;
                const float32x4_t m1 = sd_skin::LoadBE4(mp + 16u).v;
                const float32x4_t m2 = sd_skin::LoadBE4(mp + 32u).v;
                const float32x4_t m3 = sd_skin::LoadBE4(mp + 48u).v;
                auto mul_row = [&](float32x4_t m) -> float32x4_t {
                  float32x4_t acc = vmulq_laneq_f32(vp0, m, 0);
                  acc = vfmaq_laneq_f32(acc, vp1, m, 1);
                  acc = vfmaq_laneq_f32(acc, vp2, m, 2);
                  return vfmaq_laneq_f32(acc, vp3, m, 3);
                };
                w0 = mul_row(m0);
                w1 = mul_row(m1);
                w2 = mul_row(m2);
                w3 = mul_row(m3);
              }
              prev_mat_va = mat_va;
            }

            const float32x4_t bmin = sd_skin::LoadBE4(item + 0u).v;
            const float32x4_t bmax = sd_skin::LoadBE4(item + 16u).v;
            const float32x4_t mid = vmulq_n_f32(vaddq_f32(bmin, bmax), 0.5f);
            const float32x4_t half = vmulq_n_f32(vsubq_f32(bmax, bmin), 0.5f);

            const float32x4_t hx = vmulq_laneq_f32(w0, half, 0);
            const float32x4_t hy = vmulq_laneq_f32(w1, half, 1);
            const float32x4_t hz = vmulq_laneq_f32(w2, half, 2);

            float32x4_t center = vfmaq_laneq_f32(w3, w0, mid, 0);
            center = vfmaq_laneq_f32(center, w1, mid, 1);
            center = vfmaq_laneq_f32(center, w2, mid, 2);

            auto l_xy = [&](float32x4_t v) -> float32x4_t {
              const float32x4_t xxyy = vzip1q_f32(v, v);
              const float32x4_t sxy = vreinterpretq_f32_u32(
                  veorq_u32(vreinterpretq_u32_f32(xxyy), sign_mask));
              return vsubq_f32(sxy, vdupq_laneq_f32(v, 3));
            };
            const float32x4_t c_xy = l_xy(center);
            const float32x4_t r_xy =
                vaddq_f32(vaddq_f32(vabsq_f32(l_xy(hx)), vabsq_f32(l_xy(hy))),
                          vabsq_f32(l_xy(hz)));
            const float cz = vgetq_lane_f32(center, 2);
            const float rz = std::fabs(vgetq_lane_f32(hx, 2)) +
                             std::fabs(vgetq_lane_f32(hy, 2)) +
                             std::fabs(vgetq_lane_f32(hz, 2));
            const bool xy_culled = vmaxvq_u32(vcgtq_f32(c_xy, r_xy)) != 0u;
            const bool z_culled = (cz + rz < 0.0f) || (cz - rz > w_near_clamp);
            const bool frustum_culled = xy_culled || z_culled;

            if (frustum_culled && (!res_ea || view_index >= 6u)) {
              if (res_ea && view_index <= 16u) {
                const uint32_t st_ea = res_ea + view_index;
                if (!s.Note(st_ea, 1u))
                  return true;
                *::banjo::hot::Raw(base, st_ea) = 3u;
                ::banjo::hot::Card(base, st_ea, 1u);
              }
              i += skip_children + 1u;
              continue;
            }

            const float32x4_t diag =
                vmulq_n_f32(vaddq_f32(vaddq_f32(hx, hy), hz), 2.0f);
            const float d2 = sd_skin::Dp3Scalar({diag}, {diag});
            const float c2_len = sd_skin::Dp3Scalar({center}, {center});
            const float32x2_t dc2 = vset_lane_f32(c2_len, vdup_n_f32(d2), 1);
            const float32x2_t dc_nz = vmax_f32(dc2, vdup_n_f32(1e-20f));
            float32x2_t dc_ir = vrsqrte_f32(dc_nz);
            dc_ir = vmul_f32(dc_ir, vrsqrts_f32(vmul_f32(dc_nz, dc_ir), dc_ir));
            const float32x2_t dc_len =
                vbsl_f32(vcgt_f32(dc2, vdup_n_f32(0.0f)), vmul_f32(dc2, dc_ir),
                         vdup_n_f32(0.0f));
            const float diag_len = vget_lane_f32(dc_len, 0);
            const float center_dist = vget_lane_f32(dc_len, 1);
            const float dist_to_box =
                std::max(center_dist - diag_len * 0.5f, 0.0001f);
            const float denom = std::max(dist_to_box - near_dist_offset, 1.0f);
            const float screen_size = (diag_len * lod_scale) / denom;

            uint8_t status;
            if (frustum_culled) {
              status = 3u;
            } else if (screen_size < min_pixel_size) {
              status = 4u;
            } else {
              const bool z_crossed =
                  (cz - rz < 0.0f) || (cz + rz > w_near_clamp);
              const bool xy_any_out =
                  vmaxvq_u32(vcgtq_f32(vaddq_f32(c_xy, r_xy), v_zero)) != 0u;
              status = (!z_crossed && !xy_any_out) ? 1u : 0u;
              if (zbuf_ptr != 0u && !z_crossed) {
                if (!TestBoxHiZ(center, hx, hy, hz, occluder_dim, z_fine,
                                z_coarse)) {
                  status = 5u;
                }
              }
            }
#else
            sd_skin::Vec4 w0 = vp0, w1 = vp1, w2 = vp2, w3 = vp3;
            if (mat_va != 0u) {
              const uint8_t *mp = ::banjo::hot::Raw(base, mat_va);
              auto mul_row = [&](const sd_skin::Vec4 &m) {
                sd_skin::Vec4 acc = sd_skin::VMulLaneFirst<0>(vp0, m);
                acc = sd_skin::VMulLane<1>(acc, vp1, m);
                acc = sd_skin::VMulLane<2>(acc, vp2, m);
                return sd_skin::VMulLane<3>(acc, vp3, m);
              };
              w0 = mul_row(sd_skin::LoadBE4(mp + 0u));
              w1 = mul_row(sd_skin::LoadBE4(mp + 16u));
              w2 = mul_row(sd_skin::LoadBE4(mp + 32u));
              w3 = mul_row(sd_skin::LoadBE4(mp + 48u));
            }
            const sd_skin::Vec4 bmin = sd_skin::LoadBE4(item + 0u);
            const sd_skin::Vec4 bmax = sd_skin::LoadBE4(item + 16u);
            const sd_skin::Vec4 ext = sd_skin::VSub(bmax, bmin);
            const sd_skin::Vec4 ex = sd_skin::VMulLaneFirst<0>(w0, ext);
            const sd_skin::Vec4 ey = sd_skin::VMulLaneFirst<1>(w1, ext);
            const sd_skin::Vec4 ez = sd_skin::VMulLaneFirst<2>(w2, ext);
            const sd_skin::Vec4 exy = sd_skin::VAdd(ex, ey);
            sd_skin::Vec4 c[8];
            c[0] = sd_skin::VMadd(w0, sd_skin::VSplat(bmin.f[0]), w3);
            c[0] = sd_skin::VMadd(w1, sd_skin::VSplat(bmin.f[1]), c[0]);
            c[0] = sd_skin::VMadd(w2, sd_skin::VSplat(bmin.f[2]), c[0]);
            c[1] = sd_skin::VAdd(c[0], ex);
            c[2] = sd_skin::VAdd(c[0], ey);
            c[3] = sd_skin::VAdd(c[0], exy);
            c[4] = sd_skin::VAdd(c[0], ez);
            c[5] = sd_skin::VAdd(c[1], ez);
            c[6] = sd_skin::VAdd(c[2], ez);
            c[7] = sd_skin::VAdd(c[3], ez);

            uint32_t or_all[4] = {0u, 0u, 0u, 0u};
            uint32_t and_all[4] = {0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu,
                                   0xFFFFFFFFu};
            for (int k = 0; k < 8; ++k) {
              uint32_t m0 = ((c[k].f[0] > c[k].f[3]) ? 0x80000000u : 0u) |
                            ((c[k].f[0] < -c[k].f[3]) ? 0x40000000u : 0u);
              uint32_t m1 = ((c[k].f[1] > c[k].f[3]) ? 0x80000000u : 0u) |
                            ((c[k].f[1] < -c[k].f[3]) ? 0x40000000u : 0u);
              uint32_t m2 = (c[k].f[2] < 0.0f) ? 0x40000000u : 0u;
              uint32_t m3 = (c[k].f[2] > w_near_clamp) ? 0x80000000u : 0u;
              or_all[0] |= m0;
              or_all[1] |= m1;
              or_all[2] |= m2;
              or_all[3] |= m3;
              and_all[0] &= m0;
              and_all[1] &= m1;
              and_all[2] &= m2;
              and_all[3] &= m3;
            }
            const bool frustum_culled =
                (and_all[0] | and_all[1] | and_all[2] | and_all[3]) != 0u;
            const bool fully_inside =
                !frustum_culled &&
                (or_all[0] | or_all[1] | or_all[2] | or_all[3]) == 0u;
            const bool z_crossed = (or_all[2] | or_all[3]) != 0u;

            const sd_skin::Vec4 center =
                sd_skin::VMul(sd_skin::VAdd(c[0], c[7]), sd_skin::VSplat(0.5f));
            const sd_skin::Vec4 diag = sd_skin::VSub(c[7], c[0]);
            const float d2 = sd_skin::Dp3Scalar(diag, diag);
            const float c2_len = sd_skin::Dp3Scalar(center, center);
#if defined(__aarch64__)
            const float32x2_t dc2 = vset_lane_f32(c2_len, vdup_n_f32(d2), 1);
            const float32x2_t dc_len =
                vsqrt_f32(vmax_f32(dc2, vdup_n_f32(0.0f)));
            const float diag_len = vget_lane_f32(dc_len, 0);
            const float center_dist = vget_lane_f32(dc_len, 1);
#else
            const float diag_len = (d2 > 0.0f) ? std::sqrt(d2) : 0.0f;
            const float center_dist =
                (c2_len > 0.0f) ? std::sqrt(c2_len) : 0.0f;
#endif
            const float dist_to_box =
                std::max(center_dist - diag_len * 0.5f, 0.0001f);
            const float denom = std::max(dist_to_box - near_dist_offset, 1.0f);
            const float screen_size = (diag_len * lod_scale) / denom;
            (void)v_one;

            uint8_t status;
            if (frustum_culled) {
              status = 3u;
            } else if (screen_size < min_pixel_size) {
              status = 4u;
            } else {
              status = fully_inside ? 1u : 0u;
              if (zbuf_ptr != 0u && !z_crossed) {
                float minX = 1.0f, minY = 1.0f, maxX = -1.0f, maxY = -1.0f;
                float minW = 1.0e30f;
                for (int k = 0; k < 8; ++k) {
                  const float w = c[k].f[3];
                  const float iw = (w != 0.0f) ? (1.0f / w) : 0.0f;
                  const float px = c[k].f[0] * iw;
                  const float py = c[k].f[1] * iw;
                  minX = std::min(minX, px);
                  maxX = std::max(maxX, px);
                  minY = std::min(minY, py);
                  maxY = std::max(maxY, py);
                  minW = std::min(minW, w);
                }
                minX = std::clamp(minX, -1.0f, 1.0f);
                maxX = std::clamp(maxX, -1.0f, 1.0f);
                minY = std::clamp(minY, -1.0f, 1.0f);
                maxY = std::clamp(maxY, -1.0f, 1.0f);
                minW = std::max(minW, 1.0f);
                const uint32_t minX_px =
                    uint32_t(int32_t(((minX + 1.0f) * occluder_dim) * 0.5f));
                const uint32_t maxX_px =
                    uint32_t(int32_t(((maxX + 1.0f) * occluder_dim) * 0.5f));
                const uint32_t minY_px = uint32_t(
                    int32_t((1.0f - (maxY + 1.0f) * 0.5f) * occluder_dim));
                const uint32_t maxY_px = uint32_t(
                    int32_t((1.0f - (minY + 1.0f) * 0.5f) * occluder_dim));
                const uint32_t minZ_u =
                    uint32_t(int32_t((1.0f - 1.0f / minW) * 65536.0f));
                if (!TestHiZ(z_fine, z_coarse, minX_px, minY_px, maxX_px,
                             maxY_px, minZ_u)) {
                  status = 5u;
                }
              }
            }
#endif

            if (res_ea) {
              if (view_index < 6u) {
                const uint32_t dist_ea = res_ea + ((view_index + 4u) << 2u);
                const uint32_t sz_ea = res_ea + ((view_index + 10u) << 2u);
                if (!s.Note(dist_ea, 4u) || !s.Note(sz_ea, 4u))
                  return true;
                StoreBEf32(::banjo::hot::Raw(base, dist_ea), dist_to_box);
                StoreBEf32(::banjo::hot::Raw(base, sz_ea), screen_size);
                ::banjo::hot::Card(base, dist_ea, 4u);
                ::banjo::hot::Card(base, sz_ea, 4u);
              }
              if (view_index <= 16u) {
                const uint32_t st_ea = res_ea + view_index;
                if (!s.Note(st_ea, 1u))
                  return true;
                *::banjo::hot::Raw(base, st_ea) = status;
                ::banjo::hot::Card(base, st_ea, 1u);
              }
            }

            if (status > 1u) {
              i += skip_children + 1u;
              continue;
            }

            const uint32_t h0 = LoadBE32(item + 36u);
            const uint32_t h1 = LoadBE32(item + 40u);
            if ((h0 | h1) != 0u) {
              if (bucket_slot == 7u) {
                flush_bucket(cur_outer);
                if (s.Stopped())
                  return true;
                bucket_va = AllocBucket<C>(ctx, base, s, r1_orig, alloc_ptr);
                if (bucket_va == 0u)
                  return true;
                bucket_slot = 0u;
              }

              uint8_t *bp_out = ::banjo::hot::Raw(base, bucket_va);
              StoreBE32(bp_out + ((bucket_slot + 4u) << 2u), h0);
              StoreBE32(bp_out + ((bucket_slot + 11u) << 2u), h1);
              bp_out[bucket_slot + 8u] = 0u;
              StoreBEf32(bp_out + ((bucket_slot + 25u) << 2u), dist_to_box);
              StoreBEf32(bp_out + ((bucket_slot + 18u) << 2u), screen_size);
              ++bucket_slot;
              StoreBE32(bp_out + 4u, bucket_slot);
              ::banjo::hot::Card(base, bucket_va + 4u, 124u);
            }
            ++i;
          }
        }

        claimed_idx = claim_batch_idx();
        if (s.Stopped()) {
          ctx.r1.u32 = r1_orig;
          return true;
        }
        ++batch_idx;
        batch_va = next_batch;
      }
    }

    flush_bucket(cur_outer);
    if (s.Stopped()) {
      ctx.r1.u32 = r1_orig;
      return true;
    }
    bucket_va = 0u;
    bucket_slot = 7u;
    cur_outer = next_outer;
  }

  ctx.r1.u32 = r1_orig;
  return true;
}

} // namespace sd_cull

namespace n_sd_cull_8233EB80 {
template <class C, class S>
[[gnu::always_inline]] inline bool
Native(PPCContext &__restrict ctx, uint8_t *base, [[maybe_unused]] S &s) {
  return sd_cull::Run<C>(ctx, base, s);
}
} // namespace n_sd_cull_8233EB80

// ============================================================================
// Hand-written NEON native for sub_82859D38 (128x128 Hi-Z triangle rasterizer).
// Rasterizes one homogeneous triangle (v0=r4, v1=r5, v2=r6) into the 128x128
// 8x8-block / 4x4-quad tiled big-endian int32 depth buffer **(uint32_t**)r3.
// ============================================================================
namespace sd_hiz_rast {

[[gnu::always_inline]] inline uint32_t LoadBE32(const uint8_t *p) {
  uint32_t v;
  std::memcpy(&v, p, 4);
#if defined(_MSC_VER)
  return _byteswap_ulong(v);
#else
  return __builtin_bswap32(v);
#endif
}

[[gnu::always_inline]] inline float LoadBEf32(const uint8_t *p) {
  const uint32_t u = LoadBE32(p);
  float f;
  std::memcpy(&f, &u, 4);
  return f;
}

[[gnu::always_inline]] inline void StoreBE32(uint8_t *p, uint32_t v) {
#if defined(_MSC_VER)
  const uint32_t be = _byteswap_ulong(v);
#else
  const uint32_t be = __builtin_bswap32(v);
#endif
  std::memcpy(p, &be, 4);
}

[[gnu::always_inline]] inline float ScaleConst(uint32_t bits) {
  float f;
  std::memcpy(&f, &bits, 4);
  return f;
}

[[gnu::always_inline]] inline double FMulS(double a, double b) {
  return double(float(a * b));
}
[[gnu::always_inline]] inline double FAddS(double a, double b) {
  return double(float(a + b));
}
[[gnu::always_inline]] inline double FSubS(double a, double b) {
  return double(float(a - b));
}
[[gnu::always_inline]] inline double FDivS(double a, double b) {
  return double(float(a / b));
}
[[gnu::always_inline]] inline double FMaddS(double a, double b, double c) {
  return double(float(std::fma(a, b, c)));
}

[[gnu::always_inline]] inline int32_t TopLeftBias(int32_t dx, int32_t dy) {
  const int32_t adx = (dx < 0) ? -dx : dx;
  const uint32_t ca = uint32_t(adx) >= 256u ? 1u : 0u;
  const uint32_t t1 = (~(256u ^ uint32_t(adx))) >> 31;
  const uint32_t c_edge =
      ((t1 + ca) & 1u) & ((uint32_t(-dy) & ~uint32_t(dy)) >> 31);
  return int32_t(c_edge | (uint32_t(dx) >> 31));
}

template <class S>
[[gnu::noinline]] static bool Run(PPCContext &__restrict ctx, uint8_t *base,
                                  [[maybe_unused]] S &s) {
  if (!On(kSdHizRast)) [[unlikely]]
    return false;
  if (s.Open()) [[unlikely]]
    return false;

  const uint32_t obj_va = ctx.r3.u32;
  const uint32_t v0_va = ctx.r4.u32;
  const uint32_t v1_va = ctx.r5.u32;
  const uint32_t v2_va = ctx.r6.u32;
  if (!detail::Straight(v0_va, 16u) || !detail::Straight(v1_va, 16u) ||
      !detail::Straight(v2_va, 16u) || !detail::Straight(obj_va, 4u))
      [[unlikely]]
    return false;

  const uint8_t *p0 = ::banjo::hot::Raw(base, v0_va);
  const uint8_t *p1 = ::banjo::hot::Raw(base, v1_va);
  const uint8_t *p2 = ::banjo::hot::Raw(base, v2_va);

  const float x0 = LoadBEf32(p0 + 0u);
  const float y0 = LoadBEf32(p0 + 4u);
  const float w0 = LoadBEf32(p0 + 12u);
  const float x1 = LoadBEf32(p1 + 0u);
  const float y1 = LoadBEf32(p1 + 4u);
  const float w1 = LoadBEf32(p1 + 12u);
  const float x2 = LoadBEf32(p2 + 0u);
  const float y2 = LoadBEf32(p2 + 4u);
  const float w2 = LoadBEf32(p2 + 12u);

  float f12 = x2 * y1;
  float f8 = y1 * w0;
  float f7 = x0 * y2;
  float f4 = x1 * y0;
  float f6 = w2 * y0;
  float f27 = y2 * w1;
  float f26 = x0 * w1;
  float f25 = x1 * w2;

  float f2 = std::fmaf(x1, y2, -f12);
  f8 = std::fmaf(w1, y0, -f8);
  f12 = x2 * w0;
  float f31 = std::fmaf(x2, y0, -f7);
  float f1 = std::fmaf(x0, y1, -f4);
  f7 = std::fmaf(y2, w0, -f6);
  f6 = std::fmaf(w2, y1, -f27);
  float s5 = std::fmaf(x1, w0, -f26);
  float s4 = std::fmaf(x2, w1, -f25);
  float t11 = w0 * f2;
  float s3 = std::fmaf(x0, w2, -f12);
  float s9 = std::fmaf(w2, f1, t11);
  float det = std::fmaf(w1, f31, s9);
  if (det < 1.0f)
    return true;

  const uint32_t buf_va = LoadBE32(::banjo::hot::Raw(base, obj_va));
  if (!detail::Straight(buf_va, 65536u)) [[unlikely]]
    return false;
  s.Hand(kSdHizRast, 1u);

  const float c_1_64 = ScaleConst(0x3C800000u);     // 0.015625f = 1/64
  const float c_65536 = ScaleConst(0x47800000u);    // 65536.0f
  const float c_neg16m = ScaleConst(0xCB800000u);   // -16777216.0f
  const float c_pos16m = ScaleConst(0x4B800000u);   // +16777216.0f
  const float c_neg65536 = ScaleConst(0xC7800000u); // -65536.0f

  float d29 = f7 + f6;
  float inv_det = 1.0f / det;
  float d28 = s3 + s4;
  float d27 = f31 + f2;

  float e_dy0 = s5 * c_1_64;
  float e_dx0 = f8 * c_1_64;
  float e_dx1 = f6 * c_1_64;
  float e_dx2 = f7 * c_1_64;
  float e_dy1 = s4 * c_1_64;
  float e_dy2 = s3 * c_1_64;

  float n6 = f6 * -1.0f;
  float n7 = f7 * -1.0f;
  float f22 = f8 * -1.0f;
  float n8 = d29 + f8;

  float l1_0 = std::fabs(e_dx0) + std::fabs(e_dy0);
  float l1_1 = std::fabs(e_dx1) + std::fabs(e_dy1);
  float l1_2 = std::fabs(e_dx2) + std::fabs(e_dy2);

  n6 = std::fmaf(s4, -1.0f, n6) + f2;
  s3 = std::fmaf(s3, -1.0f, n7) + f31;
  n7 = d28 + s5;
  f22 = std::fmaf(s5, -1.0f, f22) + f1;
  float a5 = d27 + f1;

  n8 *= inv_det;
  float m2 = n7 * inv_det;
  float m7 = a5 * inv_det;

  float inv0 = (1.0f / l1_0) * c_65536;
  float inv1 = (1.0f / l1_1) * c_65536;
  float inv2 = (1.0f / l1_2) * c_65536;

  auto clamp_ec = [&](float e) -> int32_t {
    float sl = e - c_neg16m;
    float a = rex::ppc::GeZeroAnyMode(double(sl)) ? e : c_neg16m;
    float sh = a - c_pos16m;
    float b = rex::ppc::GeZeroAnyMode(double(sh)) ? c_pos16m : a;
    return int32_t(rex::ppc::fctiwz(double(b)));
  };

  const int32_t dx[4] = {
      int32_t(rex::ppc::fctiwz(double(inv0 * e_dx0))),
      int32_t(rex::ppc::fctiwz(double(inv1 * e_dx1))),
      int32_t(rex::ppc::fctiwz(double(inv2 * e_dx2))),
      int32_t(rex::ppc::fctiwz(double((n8 * c_1_64) * c_neg65536))),
  };
  const int32_t dy[4] = {
      int32_t(rex::ppc::fctiwz(double(inv0 * e_dy0))),
      int32_t(rex::ppc::fctiwz(double(inv1 * e_dy1))),
      int32_t(rex::ppc::fctiwz(double(inv2 * e_dy2))),
      int32_t(rex::ppc::fctiwz(double((m2 * c_1_64) * c_neg65536))),
  };

  float t10 = n8 * -1.0f;
  float wc = std::fmaf(m2, -1.0f, t10) + m7;
  float zc = wc * c_65536;

  int32_t c_val[4] = {
      int32_t(uint32_t(clamp_ec(inv0 * f22)) +
              uint32_t(TopLeftBias(dx[0], dy[0]))),
      int32_t(uint32_t(clamp_ec(inv1 * n6)) +
              uint32_t(TopLeftBias(dx[1], dy[1]))),
      int32_t(uint32_t(clamp_ec(inv2 * s3)) +
              uint32_t(TopLeftBias(dx[2], dy[2]))),
      int32_t(65536u - uint32_t(int32_t(rex::ppc::fctiwz(double(zc)))) +
              uint32_t(TopLeftBias(dx[3], dy[3]))),
  };

  int32_t tie[4];
  for (int i = 0; i < 4; ++i)
    tie[i] = (dy[i] < 0 ? -dy[i] : 0) + (dx[i] > 0 ? dx[i] : 0);

  const int32_t base0[4] = {
      int32_t((uint32_t(dy[0]) << 7) - uint32_t(dy[0]) + uint32_t(c_val[0])),
      int32_t((uint32_t(dy[1]) << 7) - uint32_t(dy[1]) + uint32_t(c_val[1])),
      int32_t((uint32_t(dy[2]) << 7) - uint32_t(dy[2]) + uint32_t(c_val[2])),
      int32_t((uint32_t(dy[3]) << 7) - uint32_t(dy[3]) + uint32_t(c_val[3])),
  };

  uint8_t *hiz = ::banjo::hot::Raw(base, buf_va);
  const int32_t tie32[4] = {
      int32_t(uint32_t(tie[0]) << 5), int32_t(uint32_t(tie[1]) << 5),
      int32_t(uint32_t(tie[2]) << 5), int32_t(uint32_t(tie[3]) << 5)};
  const int32_t tie8[4] = {
      int32_t(uint32_t(tie[0]) << 3), int32_t(uint32_t(tie[1]) << 3),
      int32_t(uint32_t(tie[2]) << 3), int32_t(uint32_t(tie[3]) << 3)};
  const int32_t tie4[4] = {
      int32_t(uint32_t(tie[0]) << 2), int32_t(uint32_t(tie[1]) << 2),
      int32_t(uint32_t(tie[2]) << 2), int32_t(uint32_t(tie[3]) << 2)};
  bool wrote = false;

#if defined(__aarch64__)
  static constexpr int32_t k0123[4] = {0, 1, 2, 3};
  static constexpr int32_t kCols32[4] = {0, 32, 64, 96};
  static constexpr int32_t kCols8[4] = {0, 8, 16, 24};
  static constexpr uint32_t kBit1248[4] = {1u, 2u, 4u, 8u};
  const int32x4_t v0123 = vld1q_s32(k0123);
  const int32x4_t v_cols32 = vld1q_s32(kCols32);
  const int32x4_t v_cols8 = vld1q_s32(kCols8);
  const uint32x4_t v_bit1248 = vld1q_u32(kBit1248);
  const int32x4_t v_dx0_cols32 = vmulq_n_s32(v_cols32, dx[0]);
  const int32x4_t v_dx1_cols32 = vmulq_n_s32(v_cols32, dx[1]);
  const int32x4_t v_dx2_cols32 = vmulq_n_s32(v_cols32, dx[2]);
  const int32x4_t v_dx3_cols32 = vmulq_n_s32(v_cols32, dx[3]);
  const int32x4_t v_dx0_cols8 = vmulq_n_s32(v_cols8, dx[0]);
  const int32x4_t v_dx1_cols8 = vmulq_n_s32(v_cols8, dx[1]);
  const int32x4_t v_dx2_cols8 = vmulq_n_s32(v_cols8, dx[2]);
  const int32x4_t v_dx3_cols8 = vmulq_n_s32(v_cols8, dx[3]);
  const int32x4_t v_dy0 = vdupq_n_s32(dy[0]);
  const int32x4_t v_dy1 = vdupq_n_s32(dy[1]);
  const int32x4_t v_dy2 = vdupq_n_s32(dy[2]);
  const int32x4_t v_dy3 = vdupq_n_s32(dy[3]);
  const int32x4_t v_lx_dx0 = vmulq_n_s32(v0123, dx[0]);
  const int32x4_t v_lx_dx1 = vmulq_n_s32(v0123, dx[1]);
  const int32x4_t v_lx_dx2 = vmulq_n_s32(v0123, dx[2]);
  const int32x4_t v_lx_dx3 = vmulq_n_s32(v0123, dx[3]);
#endif

  for (int by = 0; by < 4; ++by) {
    const int py_b = by * 32;
    const int32_t row_b0 = int32_t(uint32_t(base0[0]) - uint32_t(py_b * dy[0]) +
                                   uint32_t(tie32[0]));
    const int32_t row_b1 = int32_t(uint32_t(base0[1]) - uint32_t(py_b * dy[1]) +
                                   uint32_t(tie32[1]));
    const int32_t row_b2 = int32_t(uint32_t(base0[2]) - uint32_t(py_b * dy[2]) +
                                   uint32_t(tie32[2]));
    const int32_t row_b3 = int32_t(uint32_t(base0[3]) - uint32_t(py_b * dy[3]) +
                                   uint32_t(tie32[3]));
#if defined(__aarch64__)
    const int32x4_t or_b =
        vorrq_s32(vorrq_s32(vaddq_s32(vdupq_n_s32(row_b0), v_dx0_cols32),
                            vaddq_s32(vdupq_n_s32(row_b1), v_dx1_cols32)),
                  vorrq_s32(vaddq_s32(vdupq_n_s32(row_b2), v_dx2_cols32),
                            vaddq_s32(vdupq_n_s32(row_b3), v_dx3_cols32)));
    uint32_t mask_b = vaddvq_u32(vandq_u32(vcgezq_s32(or_b), v_bit1248));
    for (; mask_b; mask_b &= mask_b - 1u) {
      const int bx = __builtin_ctz(mask_b);
#else
    for (int bx = 0; bx < 4; ++bx) {
      const int px_b = bx * 32;
      if ((int32_t(uint32_t(row_b0) + uint32_t(px_b * dx[0])) |
           int32_t(uint32_t(row_b1) + uint32_t(px_b * dx[1])) |
           int32_t(uint32_t(row_b2) + uint32_t(px_b * dx[2])) |
           int32_t(uint32_t(row_b3) + uint32_t(px_b * dx[3]))) < 0)
        continue;
#endif
      const int gx_base = bx * 4;
      const int gy_base = by * 4;
      for (int my = 0; my < 4; ++my) {
        const int gy = gy_base + my;
        const int py_m = gy * 8;
        const int32_t row_m0 =
            int32_t(uint32_t(base0[0]) + uint32_t(gx_base * 8 * dx[0]) -
                    uint32_t(py_m * dy[0]) + uint32_t(tie8[0]));
        const int32_t row_m1 =
            int32_t(uint32_t(base0[1]) + uint32_t(gx_base * 8 * dx[1]) -
                    uint32_t(py_m * dy[1]) + uint32_t(tie8[1]));
        const int32_t row_m2 =
            int32_t(uint32_t(base0[2]) + uint32_t(gx_base * 8 * dx[2]) -
                    uint32_t(py_m * dy[2]) + uint32_t(tie8[2]));
        const int32_t row_m3 =
            int32_t(uint32_t(base0[3]) + uint32_t(gx_base * 8 * dx[3]) -
                    uint32_t(py_m * dy[3]) + uint32_t(tie8[3]));
#if defined(__aarch64__)
        const int32x4_t or_m =
            vorrq_s32(vorrq_s32(vaddq_s32(vdupq_n_s32(row_m0), v_dx0_cols8),
                                vaddq_s32(vdupq_n_s32(row_m1), v_dx1_cols8)),
                      vorrq_s32(vaddq_s32(vdupq_n_s32(row_m2), v_dx2_cols8),
                                vaddq_s32(vdupq_n_s32(row_m3), v_dx3_cols8)));
        uint32_t mask_m = vaddvq_u32(vandq_u32(vcgezq_s32(or_m), v_bit1248));
        for (; mask_m; mask_m &= mask_m - 1u) {
          const int mx = __builtin_ctz(mask_m);
#else
        for (int mx = 0; mx < 4; ++mx) {
          if ((int32_t(uint32_t(row_m0) + uint32_t(mx * 8 * dx[0])) |
               int32_t(uint32_t(row_m1) + uint32_t(mx * 8 * dx[1])) |
               int32_t(uint32_t(row_m2) + uint32_t(mx * 8 * dx[2])) |
               int32_t(uint32_t(row_m3) + uint32_t(mx * 8 * dx[3]))) < 0)
            continue;
#endif
          const int gx = gx_base + mx;
          const uint32_t blk_off = uint32_t((gy * 64 + gx * 2) * 64);
          for (int qy = 0; qy < 2; ++qy) {
            const int py0 = gy * 8 + qy * 4;
            for (int qx = 0; qx < 2; ++qx) {
              const int px0 = gx * 8 + qx * 4;
              const int32_t q0 =
                  int32_t(uint32_t(base0[0]) + uint32_t(px0 * dx[0]) -
                          uint32_t(py0 * dy[0]));
              const int32_t q1 =
                  int32_t(uint32_t(base0[1]) + uint32_t(px0 * dx[1]) -
                          uint32_t(py0 * dy[1]));
              const int32_t q2 =
                  int32_t(uint32_t(base0[2]) + uint32_t(px0 * dx[2]) -
                          uint32_t(py0 * dy[2]));
              const int32_t q3 =
                  int32_t(uint32_t(base0[3]) + uint32_t(px0 * dx[3]) -
                          uint32_t(py0 * dy[3]));
              if ((int32_t(uint32_t(q0) + uint32_t(tie4[0])) |
                   int32_t(uint32_t(q1) + uint32_t(tie4[1])) |
                   int32_t(uint32_t(q2) + uint32_t(tie4[2])) |
                   int32_t(uint32_t(q3) + uint32_t(tie4[3]))) < 0)
                continue;
              const uint32_t quad_off = blk_off + uint32_t(qy * 2048 + qx * 64);
#if defined(__aarch64__)
              __builtin_prefetch(hiz + quad_off, 1, 3);
              int32x4_t eA = vaddq_s32(vdupq_n_s32(q0), v_lx_dx0);
              int32x4_t eB = vaddq_s32(vdupq_n_s32(q1), v_lx_dx1);
              int32x4_t eC = vaddq_s32(vdupq_n_s32(q2), v_lx_dx2);
              int32x4_t zV = vaddq_s32(vdupq_n_s32(q3), v_lx_dx3);
              uint8_t *const qp = hiz + quad_off;
              const int32x4_t old0 =
                  vreinterpretq_s32_u8(vrev32q_u8(vld1q_u8(qp + 0u)));
              const int32x4_t old1 =
                  vreinterpretq_s32_u8(vrev32q_u8(vld1q_u8(qp + 16u)));
              const int32x4_t old2 =
                  vreinterpretq_s32_u8(vrev32q_u8(vld1q_u8(qp + 32u)));
              const int32x4_t old3 =
                  vreinterpretq_s32_u8(vrev32q_u8(vld1q_u8(qp + 48u)));

              const uint32x4_t in0 =
                  vcgezq_s32(vorrq_s32(vorrq_s32(eA, eB), vorrq_s32(eC, zV)));
              const uint32x4_t pass0 = vandq_u32(in0, vcleq_s32(zV, old0));
              const int32x4_t out0 = vbslq_s32(pass0, zV, old0);

              eA = vsubq_s32(eA, v_dy0);
              eB = vsubq_s32(eB, v_dy1);
              eC = vsubq_s32(eC, v_dy2);
              zV = vsubq_s32(zV, v_dy3);
              const uint32x4_t in1 =
                  vcgezq_s32(vorrq_s32(vorrq_s32(eA, eB), vorrq_s32(eC, zV)));
              const uint32x4_t pass1 = vandq_u32(in1, vcleq_s32(zV, old1));
              const int32x4_t out1 = vbslq_s32(pass1, zV, old1);

              eA = vsubq_s32(eA, v_dy0);
              eB = vsubq_s32(eB, v_dy1);
              eC = vsubq_s32(eC, v_dy2);
              zV = vsubq_s32(zV, v_dy3);
              const uint32x4_t in2 =
                  vcgezq_s32(vorrq_s32(vorrq_s32(eA, eB), vorrq_s32(eC, zV)));
              const uint32x4_t pass2 = vandq_u32(in2, vcleq_s32(zV, old2));
              const int32x4_t out2 = vbslq_s32(pass2, zV, old2);

              eA = vsubq_s32(eA, v_dy0);
              eB = vsubq_s32(eB, v_dy1);
              eC = vsubq_s32(eC, v_dy2);
              zV = vsubq_s32(zV, v_dy3);
              const uint32x4_t in3 =
                  vcgezq_s32(vorrq_s32(vorrq_s32(eA, eB), vorrq_s32(eC, zV)));
              const uint32x4_t pass3 = vandq_u32(in3, vcleq_s32(zV, old3));
              const int32x4_t out3 = vbslq_s32(pass3, zV, old3);

              const uint32x4_t any_pass =
                  vorrq_u32(vorrq_u32(pass0, pass1), vorrq_u32(pass2, pass3));
              if (vmaxvq_u32(any_pass) != 0u) {
                if (vmaxvq_u32(pass0) != 0u)
                  vst1q_u8(qp + 0u, vrev32q_u8(vreinterpretq_u8_s32(out0)));
                if (vmaxvq_u32(pass1) != 0u)
                  vst1q_u8(qp + 16u, vrev32q_u8(vreinterpretq_u8_s32(out1)));
                if (vmaxvq_u32(pass2) != 0u)
                  vst1q_u8(qp + 32u, vrev32q_u8(vreinterpretq_u8_s32(out2)));
                if (vmaxvq_u32(pass3) != 0u)
                  vst1q_u8(qp + 48u, vrev32q_u8(vreinterpretq_u8_s32(out3)));
                wrote = true;
              }
#else
              for (int ly = 0; ly < 4; ++ly) {
                const uint32_t row_off = quad_off + uint32_t(ly * 16);
                int32_t r0 = int32_t(uint32_t(q0) - uint32_t(ly * dy[0]));
                int32_t r1 = int32_t(uint32_t(q1) - uint32_t(ly * dy[1]));
                int32_t r2 = int32_t(uint32_t(q2) - uint32_t(ly * dy[2]));
                int32_t r3 = int32_t(uint32_t(q3) - uint32_t(ly * dy[3]));
                for (int lx = 0; lx < 4; ++lx) {
                  if ((r0 | r1 | r2 | r3) >= 0) {
                    const int32_t old_z =
                        int32_t(LoadBE32(hiz + row_off + uint32_t(lx * 4)));
                    if (r3 <= old_z) {
                      StoreBE32(hiz + row_off + uint32_t(lx * 4), uint32_t(r3));
                      wrote = true;
                    }
                  }
                  r0 = int32_t(uint32_t(r0) + uint32_t(dx[0]));
                  r1 = int32_t(uint32_t(r1) + uint32_t(dx[1]));
                  r2 = int32_t(uint32_t(r2) + uint32_t(dx[2]));
                  r3 = int32_t(uint32_t(r3) + uint32_t(dx[3]));
                }
              }
#endif
            }
          }
        }
      }
    }
  }
  if (wrote)
    ::banjo::hot::Card(base, buf_va, 65536u);
  return true;
}

} // namespace sd_hiz_rast

namespace n_sd_hiz_rast_82870D58 {
template <class S>
[[gnu::always_inline]] inline bool
Native(PPCContext &__restrict ctx, uint8_t *base, [[maybe_unused]] S &s) {
  return sd_hiz_rast::Run(ctx, base, s);
}
} // namespace n_sd_hiz_rast_82870D58

// ============================================================================
// Sleeping Dogs TU1 Wave 6A: Wwise/Vorbis & TransformNode hand natives
// ============================================================================

namespace sd_audio_lap {

[[gnu::always_inline]] inline int16_t Quant16(float x, float f_max,
                                              float f_min) {
  const float a = ((x - f_max) >= 0.0f) ? f_max : x;
  const float b = ((a - f_min) >= 0.0f) ? a : f_min;
  return int16_t(int32_t(rex::ppc::fctiwz(double(b))));
}

[[gnu::always_inline]] inline void StoreBE16(uint8_t *p, int16_t v) {
#if defined(_MSC_VER)
  const uint16_t be = _byteswap_ushort(uint16_t(v));
#else
  const uint16_t be = __builtin_bswap16(uint16_t(v));
#endif
  std::memcpy(p, &be, 2);
}

#if defined(__aarch64__)
[[gnu::always_inline]] inline float32x4_t LoadBE4Fwd(const uint8_t *p) {
  return vreinterpretq_f32_u8(vrev32q_u8(vld1q_u8(p)));
}

[[gnu::always_inline]] inline float32x4_t LoadBE4Rev(const uint8_t *p) {
  const float32x4_t v = vreinterpretq_f32_u8(vrev32q_u8(vld1q_u8(p)));
  const float32x4_t sw = vrev64q_f32(v);
  return vextq_f32(sw, sw, 2);
}

[[gnu::always_inline]] inline float32x4_t LoadBE4Stride8Fwd(const uint8_t *p) {
  const uint32x4_t a = vreinterpretq_u32_u8(vld1q_u8(p));
  const uint32x4_t b = vreinterpretq_u32_u8(vld1q_u8(p + 16));
  const uint32x4_t even = vuzp1q_u32(a, b);
  return vreinterpretq_f32_u8(vrev32q_u8(vreinterpretq_u8_u32(even)));
}

[[gnu::always_inline]] inline float32x4_t LoadBE4Stride8Rev(const uint8_t *p) {
  const float32x4_t v = LoadBE4Stride8Fwd(p);
  const float32x4_t sw = vrev64q_f32(v);
  return vextq_f32(sw, sw, 2);
}

[[gnu::always_inline]] inline void
StoreQuant4BE16(uint8_t *pcm, int32_t byte_stride, float32x4_t val,
                float32x4_t v_max, float32x4_t v_min) {
  const float32x4_t clamped = vminnmq_f32(vmaxnmq_f32(val, v_min), v_max);
  const int16x4_t q16 = vmovn_s32(vcvtq_s32_f32(clamped));
  const uint8x8_t be16 = vrev16_u8(vreinterpret_u8_s16(q16));
  if (byte_stride == 2) {
    vst1_u8(pcm, be16);
  } else {
    uint16_t tmp[4];
    vst1_u16(tmp, vreinterpret_u16_u8(be16));
    std::memcpy(pcm, &tmp[0], 2);
    std::memcpy(pcm + byte_stride, &tmp[1], 2);
    std::memcpy(pcm + byte_stride * 2, &tmp[2], 2);
    std::memcpy(pcm + byte_stride * 3, &tmp[3], 2);
  }
}
#endif

template <class S>
[[gnu::noinline]] static bool Run(PPCContext &__restrict ctx, uint8_t *base,
                                  [[maybe_unused]] S &s) {
  if (!On(kSdAudioLap)) [[unlikely]]
    return false;

  const uint32_t r1_orig = ctx.r1.u32;
  if (!detail::Straight(r1_orig + 84u, 28u)) [[unlikely]]
    return false;

  const int32_t n0 = ctx.r3.s32;
  const int32_t n1 = ctx.r4.s32;
  const int32_t hs = ctx.r5.s32;
  const int32_t hw = ctx.r6.s32;
  const uint32_t in_va = ctx.r7.u32;
  const uint32_t out_va = ctx.r8.u32;
  const uint32_t w0_va = ctx.r9.u32;
  const uint32_t w1_va = ctx.r10.u32;

  const uint8_t *sp = ::banjo::hot::Raw(base, r1_orig);
  const uint32_t pcm_va = sd_cull::LoadBE32(sp + 84u);
  const int32_t ch_step = int32_t(sd_cull::LoadBE32(sp + 92u));
  const int32_t off_start = int32_t(sd_cull::LoadBE32(sp + 100u));
  const int32_t off_end = int32_t(sd_cull::LoadBE32(sp + 108u));

  if (n0 < 0 || n1 < 0 || ch_step <= 0 || ch_step > 16 || off_start < 0 ||
      off_end < off_start) [[unlikely]]
    return false;

  const int32_t n = (hw && hs) ? n1 : n0;
  const uint32_t r26 = in_va + uint32_t((n >> 1) * 4);
  const uint32_t r30_init = out_va + uint32_t(((hs ? n1 : n0) >> 2) * 4);
  const uint32_t r27 = (hw && hs) ? (w1_va + uint32_t((n1 >> 1) * 4))
                                  : (w0_va + uint32_t((n0 >> 1) * 4));
  const uint32_t r28 = (hw && hs) ? w1_va : w0_va;
  const int32_t nA = (hs && !hw) ? ((n1 >> 2) - (n0 >> 2)) : 0;
  const int32_t nB = (hs && hw) ? (n1 >> 2) : (n0 >> 2);
  const int32_t nC = (!hs && hw) ? ((n1 >> 2) - (n0 >> 2)) : 0;

  // Compute exact counts per phase and verify straight guest memory up front.
  int32_t rem_start = off_start;
  int32_t rem_end = off_end;

  int32_t cnt1 = 0;
  uint32_t p1_start = r30_init;
  uint32_t r30_after1 = r30_init;
  if (nA != 0) {
    const int32_t c_end = (rem_end < nA) ? rem_end : nA;
    const int32_t c_start = (rem_start < nA) ? rem_start : nA;
    p1_start = r30_init - uint32_t(c_start) * 4u;
    const uint32_t p1_end = r30_init - uint32_t(c_end) * 4u;
    rem_start -= c_start;
    rem_end -= c_end;
    r30_after1 = (p1_start > p1_end) ? p1_end : p1_start;
    if (p1_start > p1_end) {
      cnt1 = int32_t((p1_start - p1_end) >> 2);
      if (!detail::Straight(p1_end, uint32_t(cnt1) * 4u)) [[unlikely]]
        return false;
    }
  }

  const int32_t s_end = (rem_end < nB) ? rem_end : nB;
  const int32_t s_start = (rem_start < nB) ? rem_start : nB;
  const uint32_t p2a_out_init = r30_after1 - uint32_t(s_start) * 4u;
  const uint32_t p2a_out_end = r30_after1 - uint32_t(s_end) * 4u;
  const uint32_t p2a_in_init = r26 - uint32_t(s_start) * 8u;
  const uint32_t p2a_w1hi_init = r27 - uint32_t(s_start) * 4u;
  const uint32_t p2a_w1lo_init = r28 + uint32_t(s_start) * 4u;
  int32_t rem_start2 = rem_start - s_start;
  int32_t rem_end2 = rem_end - s_end;
  int32_t cnt2a = 0;
  if (p2a_out_init > p2a_out_end) {
    cnt2a = int32_t(((p2a_out_init - p2a_out_end - 1u) >> 2) + 1u);
    const uint32_t c2a = uint32_t(cnt2a);
    if (!detail::Straight(p2a_out_init - c2a * 4u, c2a * 4u) ||
        !detail::Straight(p2a_in_init - c2a * 8u, c2a * 8u) ||
        !detail::Straight(p2a_w1hi_init - c2a * 4u, c2a * 4u) ||
        !detail::Straight(p2a_w1lo_init, c2a * 4u)) [[unlikely]]
      return false;
  }
  const uint32_t p2a_out_after = p2a_out_init - uint32_t(cnt2a) * 4u;
  const uint32_t p2a_in_after = p2a_in_init - uint32_t(cnt2a) * 8u;
  const uint32_t p2a_w1hi_after = p2a_w1hi_init - uint32_t(cnt2a) * 4u;
  const uint32_t p2a_w1lo_after = p2a_w1lo_init + uint32_t(cnt2a) * 4u;

  const int32_t t_end = (rem_end2 < nB) ? rem_end2 : nB;
  const int32_t t_start = (rem_start2 < nB) ? rem_start2 : nB;
  const uint32_t p2b_out_init = p2a_out_after + uint32_t(t_start) * 4u;
  const uint32_t p2b_out_end = p2a_out_after + uint32_t(t_end) * 4u;
  const uint32_t p2b_in_init = p2a_in_after + uint32_t(t_start) * 8u;
  const uint32_t p2b_whi_init = p2a_w1hi_after - uint32_t(t_start) * 4u;
  const uint32_t p2b_wlo_init = p2a_w1lo_after + uint32_t(t_start) * 4u;
  int32_t rem_start3 = rem_start2 - t_start;
  int32_t rem_end3 = rem_end2 - t_end;
  int32_t cnt2b = 0;
  if (p2b_out_init < p2b_out_end) {
    cnt2b = int32_t((p2b_out_end - p2b_out_init) >> 2);
    const uint32_t c2b = uint32_t(cnt2b);
    if (!detail::Straight(p2b_out_init, c2b * 4u) ||
        !detail::Straight(p2b_in_init, c2b * 8u) ||
        !detail::Straight(p2b_whi_init - c2b * 4u, c2b * 4u) ||
        !detail::Straight(p2b_wlo_init, c2b * 4u)) [[unlikely]]
      return false;
  }
  const uint32_t p2b_in_after = p2b_in_init + uint32_t(cnt2b) * 8u;

  int32_t cnt3 = 0;
  uint32_t p3_in_init = 0u;
  if (nC != 0) {
    const int32_t u_end = (rem_end3 < nC) ? rem_end3 : nC;
    const int32_t u_start = (rem_start3 < nC) ? rem_start3 : nC;
    p3_in_init = p2b_in_after + uint32_t(u_start) * 8u;
    const uint32_t p3_in_end = p2b_in_after + uint32_t(u_end) * 8u;
    if (p3_in_init < p3_in_end) {
      cnt3 = int32_t((p3_in_end - p3_in_init) >> 3);
      if (!detail::Straight(p3_in_init, uint32_t(cnt3) * 8u)) [[unlikely]]
        return false;
    }
  }

  const uint32_t total_samples = uint32_t(cnt1 + cnt2a + cnt2b + cnt3);
  s.Hand(kSdAudioLap, total_samples);
  if (total_samples == 0u)
    return true;

  const uint32_t byte_stride = uint32_t(ch_step) * 2u;
  const uint64_t out_span =
      uint64_t(total_samples - 1u) * uint64_t(byte_stride) + 2ull;
  if (out_span > 0xFFFFFFFFull || !detail::Straight(pcm_va, uint32_t(out_span)))
      [[unlikely]]
    return false;
  if (!s.Note(pcm_va, uint32_t(out_span))) [[unlikely]]
    return true;

  ctx.fpscr.disableFlushMode();
  const float f_pos = sd_skin::ScaleConst(0x3B000000u);
  const float f_neg = sd_skin::ScaleConst(0xBB000000u);
  const float f_max = sd_skin::ScaleConst(0x46FFFE00u);
  const float f_min = sd_skin::ScaleConst(0xC7000000u);
  uint8_t *pcm = ::banjo::hot::Raw(base, pcm_va);
#if defined(__aarch64__)
  const float32x4_t v_pos = vdupq_n_f32(f_pos);
  const float32x4_t v_neg = vdupq_n_f32(f_neg);
  const float32x4_t v_max = vdupq_n_f32(f_max);
  const float32x4_t v_min = vdupq_n_f32(f_min);
#endif

  if (cnt1 > 0) {
    const uint8_t *p = ::banjo::hot::Raw(base, p1_start);
    int32_t i = 0;
#if defined(__aarch64__)
    for (; i + 4 <= cnt1; i += 4) {
      p -= 16;
      const float32x4_t val = vmulq_f32(LoadBE4Rev(p), v_pos);
      StoreQuant4BE16(pcm, byte_stride, val, v_max, v_min);
      pcm += byte_stride * 4;
    }
#endif
    for (; i < cnt1; ++i) {
      p -= 4;
      const float val = sd_cull::LoadBEf32(p) * f_pos;
      StoreBE16(pcm, Quant16(val, f_max, f_min));
      pcm += byte_stride;
    }
  }

  if (cnt2a > 0) {
    const uint8_t *p_out = ::banjo::hot::Raw(base, p2a_out_init);
    const uint8_t *p_in = ::banjo::hot::Raw(base, p2a_in_init);
    const uint8_t *p_whi = ::banjo::hot::Raw(base, p2a_w1hi_init);
    const uint8_t *p_wlo = ::banjo::hot::Raw(base, p2a_w1lo_init);
    int32_t i = 0;
#if defined(__aarch64__)
    for (; i + 4 <= cnt2a; i += 4) {
      p_whi -= 16;
      p_out -= 16;
      p_in -= 32;
      const float32x4_t v_whi = LoadBE4Rev(p_whi);
      const float32x4_t v_out = LoadBE4Rev(p_out);
      const float32x4_t v_in = LoadBE4Stride8Rev(p_in);
      const float32x4_t v_wlo = LoadBE4Fwd(p_wlo);
      p_wlo += 16;
      const float32x4_t f6 = vfmaq_f32(vmulq_f32(v_whi, v_out), v_in, v_wlo);
      StoreQuant4BE16(pcm, byte_stride, vmulq_f32(f6, v_pos), v_max, v_min);
      pcm += byte_stride * 4;
    }
#endif
    for (; i < cnt2a; ++i) {
      p_whi -= 4;
      p_out -= 4;
      p_in -= 8;
      const float f11 = sd_cull::LoadBEf32(p_whi);
      const float f10 = sd_cull::LoadBEf32(p_out);
      const float f8 = sd_cull::LoadBEf32(p_wlo);
      const float f7 = sd_cull::LoadBEf32(p_in);
      p_wlo += 4;
      const float f6 = std::fmaf(f7, f8, f11 * f10);
      StoreBE16(pcm, Quant16(f6 * f_pos, f_max, f_min));
      pcm += byte_stride;
    }
  }

  if (cnt2b > 0) {
    const uint8_t *p_out = ::banjo::hot::Raw(base, p2b_out_init);
    const uint8_t *p_in = ::banjo::hot::Raw(base, p2b_in_init);
    const uint8_t *p_whi = ::banjo::hot::Raw(base, p2b_whi_init);
    const uint8_t *p_wlo = ::banjo::hot::Raw(base, p2b_wlo_init);
    int32_t i = 0;
#if defined(__aarch64__)
    for (; i + 4 <= cnt2b; i += 4) {
      p_whi -= 16;
      const float32x4_t v_whi = LoadBE4Rev(p_whi);
      const float32x4_t v_in = LoadBE4Stride8Fwd(p_in);
      const float32x4_t v_wlo = LoadBE4Fwd(p_wlo);
      const float32x4_t v_out = LoadBE4Fwd(p_out);
      p_in += 32;
      p_wlo += 16;
      p_out += 16;
      const float32x4_t f6 =
          vfmaq_f32(vnegq_f32(vmulq_f32(v_in, v_wlo)), v_whi, v_out);
      StoreQuant4BE16(pcm, byte_stride, vmulq_f32(f6, v_pos), v_max, v_min);
      pcm += byte_stride * 4;
    }
#endif
    for (; i < cnt2b; ++i) {
      p_whi -= 4;
      const float f11 = sd_cull::LoadBEf32(p_in);
      const float f10 = sd_cull::LoadBEf32(p_wlo);
      const float f8 = sd_cull::LoadBEf32(p_whi);
      const float f7 = sd_cull::LoadBEf32(p_out);
      p_in += 8;
      p_wlo += 4;
      p_out += 4;
      const float f6 = std::fmaf(f8, f7, -(f11 * f10));
      StoreBE16(pcm, Quant16(f6 * f_pos, f_max, f_min));
      pcm += byte_stride;
    }
  }

  if (cnt3 > 0) {
    const uint8_t *p_in = ::banjo::hot::Raw(base, p3_in_init);
    int32_t i = 0;
#if defined(__aarch64__)
    for (; i + 4 <= cnt3; i += 4) {
      const float32x4_t val = vmulq_f32(LoadBE4Stride8Fwd(p_in), v_neg);
      p_in += 32;
      StoreQuant4BE16(pcm, byte_stride, val, v_max, v_min);
      pcm += byte_stride * 4;
    }
#endif
    for (; i < cnt3; ++i) {
      const float val = sd_cull::LoadBEf32(p_in) * f_neg;
      p_in += 8;
      StoreBE16(pcm, Quant16(val, f_max, f_min));
      pcm += byte_stride;
    }
  }

  ::banjo::hot::Card(base, pcm_va, uint32_t(out_span));
  return true;
}

} // namespace sd_audio_lap

namespace n_sd_audio_lap_82B40278 {
template <class S>
[[gnu::always_inline]] inline bool
Native(PPCContext &__restrict ctx, uint8_t *base, [[maybe_unused]] S &s) {
  return sd_audio_lap::Run(ctx, base, s);
}
} // namespace n_sd_audio_lap_82B40278

namespace sd_audio_pitch {

template <class S>
[[gnu::noinline]] static bool Run(PPCContext &__restrict ctx, uint8_t *base,
                                  [[maybe_unused]] S &s) {
  if (!On(kSdAudioPitch)) [[unlikely]]
    return false;

  const uint32_t st_va = ctx.r3.u32;
  const uint32_t out_va = ctx.r4.u32;
  const uint32_t uOutSamples = ctx.r5.u32;
  const uint32_t pitch_va = ctx.r6.u32;

  if (!detail::Straight(st_va, 16u) || !detail::Straight(out_va, 16u) ||
      !detail::Straight(pitch_va, 40u)) [[unlikely]]
    return false;

  const uint8_t *st = ::banjo::hot::Raw(base, st_va);
  const uint8_t *out_s = ::banjo::hot::Raw(base, out_va);
  const uint8_t *pitch = ::banjo::hot::Raw(base, pitch_va);

  const uint32_t in_buf_va = sd_cull::LoadBE32(st + 0u);
  const uint16_t nFramesLeft = sd_cull::LoadBE16(st + 14u);
  const uint32_t out_buf_va = sd_cull::LoadBE32(out_s + 0u);
  const int16_t prevSample = int16_t(sd_cull::LoadBE16(pitch + 0u));
  const uint32_t idxIn = sd_cull::LoadBE32(pitch + 24u);
  const uint32_t idxOut = sd_cull::LoadBE32(pitch + 28u);
  uint32_t fracQ16 = sd_cull::LoadBE32(pitch + 32u);
  const uint32_t stepQ16 = sd_cull::LoadBE32(pitch + 36u);

  if (stepQ16 == 0u || (fracQ16 >> 16) != 0u || uOutSamples < idxOut)
      [[unlikely]]
    return false;

  const uint32_t rem_cap = uOutSamples - idxOut;
  const uint32_t n1 = std::min(rem_cap, (stepQ16 - fracQ16 + 65535u) / stepQ16);
  const uint32_t out_ptr_va = out_buf_va + (idxOut << 2);
  const uint32_t in_start_va = in_buf_va + (idxIn << 1);

  if (nFramesLeft > 0u &&
      !detail::Straight(in_start_va, uint32_t(nFramesLeft) * 2u)) [[unlikely]]
    return false;
  if (rem_cap > 0u && !detail::Straight(out_ptr_va, rem_cap * 4u)) [[unlikely]]
    return false;
  if (!s.Note(st_va + 14u, 2u) || !s.Note(out_va + 14u, 2u) ||
      !s.Note(pitch_va, 2u) || !s.Note(pitch_va + 24u, 12u)) [[unlikely]]
    return false;
  if (rem_cap > 0u && !s.Note(out_ptr_va, rem_cap * 4u)) [[unlikely]]
    return false;

  s.Hand(kSdAudioPitch, rem_cap);

  const float scale_q31 = sd_skin::ScaleConst(0x30000000u); // 2^-31
  uint8_t *dst = rem_cap ? ::banjo::hot::Raw(base, out_ptr_va) : nullptr;
  const uint8_t *in_p =
      nFramesLeft ? ::banjo::hot::Raw(base, in_start_va) : nullptr;

  if (n1 > 0u) {
    if (nFramesLeft == 0u) [[unlikely]]
      return false;
    const int32_t first_s = int16_t(sd_cull::LoadBE16(in_p));
    const int32_t prev_s = int32_t(prevSample);
    const int32_t diff = first_s - prev_s;
    const uint32_t base_q16 = uint32_t(prev_s) << 16;
    ctx.fpscr.disableFlushMode();
    for (uint32_t i = 0; i < n1; ++i) {
      const uint32_t t = fracQ16 & 0xFFFFu;
      const int32_t sample = int32_t(int64_t(diff) * int64_t(t) + base_q16);
      const float val = float(double(sample)) * scale_q31;
      sd_cull::StoreBEf32(dst, val);
      dst += 4;
      fracQ16 += stepQ16;
    }
  }

  const uint32_t target_q16 = uint32_t(nFramesLeft) << 16;
  const uint32_t avail_q16 =
      (target_q16 > fracQ16) ? (target_q16 - fracQ16) : 0u;
  const uint32_t n_avail = (avail_q16 + stepQ16 - 1u) / stepQ16;
  const uint32_t n_rem = std::min(rem_cap - n1, n_avail);

  const uint32_t vec_cnt = (n_rem >= 4u) ? (n_rem & ~3u) : 0u;
  if (vec_cnt > 0u) {
    ctx.fpscr.enableFlushMode();
    const float inv32768 = 1.0f / 32768.0f;
    const float inv65536 = 1.0f / 65536.0f;
#if defined(__aarch64__)
    const float32x4_t v_inv32768 = vdupq_n_f32(inv32768);
    const float32x4_t v_inv65536 = vdupq_n_f32(inv65536);
    for (uint32_t i = 0; i < vec_cnt; i += 4u) {
      const uint32_t f0 = fracQ16;
      const uint32_t f1 = f0 + stepQ16;
      const uint32_t f2 = f1 + stepQ16;
      const uint32_t f3 = f2 + stepQ16;
      fracQ16 = f3 + stepQ16;
      const int32_t s0[4] = {
          int16_t(sd_cull::LoadBE16(in_p + ((f0 >> 16) - 1u) * 2u)),
          int16_t(sd_cull::LoadBE16(in_p + ((f1 >> 16) - 1u) * 2u)),
          int16_t(sd_cull::LoadBE16(in_p + ((f2 >> 16) - 1u) * 2u)),
          int16_t(sd_cull::LoadBE16(in_p + ((f3 >> 16) - 1u) * 2u)),
      };
      const int32_t s1[4] = {
          int16_t(sd_cull::LoadBE16(in_p + (f0 >> 16) * 2u)),
          int16_t(sd_cull::LoadBE16(in_p + (f1 >> 16) * 2u)),
          int16_t(sd_cull::LoadBE16(in_p + (f2 >> 16) * 2u)),
          int16_t(sd_cull::LoadBE16(in_p + (f3 >> 16) * 2u)),
      };
      const uint32_t t_u[4] = {f0 & 0xFFFFu, f1 & 0xFFFFu, f2 & 0xFFFFu,
                               f3 & 0xFFFFu};
      const float32x4_t v0 =
          vmulq_f32(vcvtq_f32_s32(vld1q_s32(s0)), v_inv32768);
      const float32x4_t v1 =
          vmulq_f32(vcvtq_f32_s32(vld1q_s32(s1)), v_inv32768);
      const float32x4_t vt =
          vmulq_f32(vcvtq_f32_u32(vld1q_u32(t_u)), v_inv65536);
      const float32x4_t vo = vfmaq_f32(v0, vsubq_f32(v1, v0), vt);
      vst1q_u8(dst, vrev32q_u8(vreinterpretq_u8_f32(vo)));
      dst += 16;
    }
#else
    for (uint32_t i = 0; i < vec_cnt; ++i) {
      const uint32_t idx = fracQ16 >> 16;
      const float t = float(fracQ16 & 0xFFFFu) * inv65536;
      const float s0 =
          float(int16_t(sd_cull::LoadBE16(in_p + (idx - 1u) * 2u))) * inv32768;
      const float s1 =
          float(int16_t(sd_cull::LoadBE16(in_p + idx * 2u))) * inv32768;
      sd_cull::StoreBEf32(dst, s0 + (s1 - s0) * t);
      dst += 4;
      fracQ16 += stepQ16;
    }
#endif
  }

  const uint32_t tail_cnt = n_rem & 3u;
  if (tail_cnt > 0u) {
    ctx.fpscr.disableFlushMode();
    for (uint32_t i = 0; i < tail_cnt; ++i) {
      const uint32_t idx = fracQ16 >> 16;
      const uint32_t t = fracQ16 & 0xFFFFu;
      const int32_t s0 = int16_t(sd_cull::LoadBE16(in_p + (idx - 1u) * 2u));
      const int32_t s1 = int16_t(sd_cull::LoadBE16(in_p + idx * 2u));
      const int32_t sample =
          int32_t(int64_t(s1 - s0) * int64_t(t) + (uint32_t(s0) << 16));
      sd_cull::StoreBEf32(dst, float(double(sample)) * scale_q31);
      dst += 4;
      fracQ16 += stepQ16;
    }
  }

  uint32_t frames_consumed = fracQ16 >> 16;
  if (frames_consumed >= nFramesLeft)
    frames_consumed = nFramesLeft;
  if (frames_consumed != 0u) {
    sd_audio_lap::StoreBE16(
        ::banjo::hot::Raw(base, pitch_va),
        int16_t(sd_cull::LoadBE16(in_p + (frames_consumed - 1u) * 2u)));
  }

  const uint32_t total_produced = n1 + n_rem;
  const uint32_t new_frac = fracQ16 - (frames_consumed << 16);
  const uint16_t rem_in = uint16_t(nFramesLeft - frames_consumed);
  sd_cull::StoreBE32(::banjo::hot::Raw(base, pitch_va + 32u), new_frac);
  sd_audio_lap::StoreBE16(::banjo::hot::Raw(base, st_va + 14u),
                          int16_t(rem_in));
  sd_audio_lap::StoreBE16(::banjo::hot::Raw(base, out_va + 14u),
                          int16_t(uint16_t(idxOut + total_produced)));
  sd_cull::StoreBE32(
      ::banjo::hot::Raw(base, pitch_va + 24u),
      (frames_consumed == nFramesLeft) ? 0u : (idxIn + frames_consumed));

  ::banjo::hot::Card(base, st_va + 14u, 2u);
  ::banjo::hot::Card(base, out_va + 14u, 2u);
  ::banjo::hot::Card(base, pitch_va, 2u);
  ::banjo::hot::Card(base, pitch_va + 24u, 12u);
  if (total_produced > 0u)
    ::banjo::hot::Card(base, out_ptr_va, total_produced * 4u);

  if (total_produced == rem_cap) {
    ctx.r3.s64 = 45;
  } else {
    sd_cull::StoreBE32(::banjo::hot::Raw(base, pitch_va + 28u),
                       idxOut + total_produced);
    ctx.r3.s64 = 43;
  }
  return true;
}

} // namespace sd_audio_pitch

namespace n_sd_audio_pitch_82B0F300 {
template <class S>
[[gnu::always_inline]] inline bool
Native(PPCContext &__restrict ctx, uint8_t *base, [[maybe_unused]] S &s) {
  return sd_audio_pitch::Run(ctx, base, s);
}
} // namespace n_sd_audio_pitch_82B0F300

namespace sd_audio_huff {

template <class S>
static inline bool Run(PPCContext &__restrict ctx, uint8_t *base,
                       [[maybe_unused]] S &s) {
  if (!On(kSdAudioHuff)) [[unlikely]]
    return false;

  const uint32_t cb_va = ctx.r3.u32;
  const uint32_t br_va = ctx.r4.u32;
  if (!detail::Straight(cb_va, 28u) || !detail::Straight(br_va, 12u))
      [[unlikely]]
    return false;

  const uint8_t *cb = ::banjo::hot::Raw(base, cb_va);
  uint8_t *br = ::banjo::hot::Raw(base, br_va);
  const uint32_t endbit = sd_cull::LoadBE32(br + 0u);
  const uint32_t ptr_va = sd_cull::LoadBE32(br + 4u);
  const uint32_t storage = sd_cull::LoadBE32(br + 8u);
  const int32_t dim = int32_t(sd_cull::LoadBE32(cb + 12u));
  const uint32_t table_va = sd_cull::LoadBE32(cb + 16u);
  const uint32_t dec_type = sd_cull::LoadBE32(cb + 20u);
  const uint32_t flag = sd_cull::LoadBE32(cb + 24u);

  if (endbit > 7u || uint32_t(dim) > 32u || int32_t(storage) < 5 ||
      !detail::Straight(ptr_va, 8u) || !detail::Straight(table_va, 4u))
      [[unlikely]]
    return false;
  if (!s.Note(br_va, 12u)) [[unlikely]]
    return true;

  // Inline sub_82B40F40 bit peek (up to 32 bits LE bit-packed).
  const uint8_t *bp = ::banjo::hot::Raw(base, ptr_va);
  uint64_t raw64 = 0;
  std::memcpy(&raw64, bp, sizeof(raw64));
  const uint32_t bits = uint32_t(raw64 >> endbit);
  const uint32_t mask = (dim == 32) ? 0xFFFFFFFFu : ((1u << dim) - 1u);
  uint32_t v = bits & mask;
  uint32_t bit = v & 1u;

  s.Hand(kSdAudioHuff, uint32_t(dim));
  const uint8_t *tbl = ::banjo::hot::Raw(base, table_va);
  int32_t steps = 0;
  uint32_t res = 0u;

  if (dec_type == 1u) {
    if (flag == 1u) {
      uint32_t node = 0u;
      if (dim > 0) {
        while (true) {
          node = tbl[(node << 1) + bit];
          if (node & 0x80u)
            break;
          v = uint32_t(int32_t(v) >> 1);
          ++steps;
          bit = v & 1u;
          if (steps >= dim)
            break;
        }
      }
      res = node & 0x7Fu;
    } else {
      uint32_t node = 0u;
      bool hit = false;
      uint32_t val_b = 0u;
      if (dim > 0) {
        while (true) {
          val_b = tbl[node + bit];
          if (val_b & 0x80u) {
            hit = true;
            break;
          }
          v = uint32_t(int32_t(v) >> 1);
          ++steps;
          bit = v & 1u;
          node = val_b;
          if (steps >= dim)
            break;
        }
      }
      if (hit) {
        const uint32_t extra =
            (bit != 0u && (tbl[node] & 0x80u) == 0u) ? 0u : 1u;
        const uint32_t lo = tbl[node + bit + extra + 1u];
        res = ((val_b << 8) | lo) & 0x7FFFu;
      } else {
        res = node & 0x7FFFu;
      }
    }
  } else if (dec_type == 2u) {
    if (flag == 1u) {
      uint32_t node = 0u;
      if (dim > 0) {
        while (true) {
          node = sd_cull::LoadBE16(tbl + (((node << 1) + bit) << 1));
          if (node & 0x8000u)
            break;
          v = uint32_t(int32_t(v) >> 1);
          ++steps;
          bit = v & 1u;
          if (steps >= dim)
            break;
        }
      }
      res = node & 0x7FFFu;
    } else {
      uint32_t node = 0u;
      bool hit = false;
      uint32_t val_h = 0u;
      if (dim > 0) {
        while (true) {
          val_h = sd_cull::LoadBE16(tbl + ((node + bit) << 1));
          if (val_h & 0x8000u) {
            hit = true;
            break;
          }
          v = uint32_t(int32_t(v) >> 1);
          ++steps;
          bit = v & 1u;
          node = val_h;
          if (steps >= dim)
            break;
        }
      }
      if (hit) {
        const uint32_t extra =
            (bit != 0u &&
             (sd_cull::LoadBE16(tbl + (node << 1)) & 0x8000u) == 0u)
                ? 0u
                : 1u;
        const uint32_t lo =
            sd_cull::LoadBE16(tbl + ((node + bit + extra + 1u) << 1));
        res = ((val_h << 16) | lo) & 0x7FFFFFFFu;
      } else {
        res = node & 0x7FFFFFFFu;
      }
    }
  } else {
    uint32_t node = 0u;
    if (dim > 0) {
      while (true) {
        node = sd_cull::LoadBE32(tbl + (((node << 1) + bit) << 2));
        if (node & 0x80000000u)
          break;
        v = uint32_t(int32_t(v) >> 1);
        ++steps;
        bit = v & 1u;
        if (steps >= dim)
          break;
      }
    }
    res = node & 0x7FFFFFFFu;
  }

  // Inline sub_82B40FE8 bit advance.
  const int32_t new_bits = int32_t(endbit) + (steps + 1);
  const int32_t adv_bytes = new_bits >> 3;
  sd_cull::StoreBE32(br + 0u, uint32_t(new_bits) & 7u);
  sd_cull::StoreBE32(br + 4u, uint32_t(int32_t(ptr_va) + adv_bytes));
  sd_cull::StoreBE32(br + 8u, uint32_t(int32_t(storage) - adv_bytes));
  ::banjo::hot::Card(base, br_va, 12u);

  ctx.r3.u64 = uint64_t(res);
  return true;
}

} // namespace sd_audio_huff

namespace n_sd_audio_huff_82B43B40 {
template <class S>
[[gnu::always_inline]] inline bool
Native(PPCContext &__restrict ctx, uint8_t *base, [[maybe_unused]] S &s) {
  return sd_audio_huff::Run(ctx, base, s);
}
} // namespace n_sd_audio_huff_82B43B40

namespace sd_xform {

[[gnu::always_inline]] inline void LoadMat4BE(const uint8_t *p,
                                              sd_skin::Vec4 out[4]) {
  out[0] = sd_skin::LoadBE4(p + 0u);
  out[1] = sd_skin::LoadBE4(p + 16u);
  out[2] = sd_skin::LoadBE4(p + 32u);
  out[3] = sd_skin::LoadBE4(p + 48u);
}

[[gnu::always_inline]] inline void StoreMat4BE(uint8_t *p,
                                               const sd_skin::Vec4 m[4]) {
#if defined(__aarch64__)
  vst1q_u8(p + 0u, vrev32q_u8(vreinterpretq_u8_f32(m[0].v)));
  vst1q_u8(p + 16u, vrev32q_u8(vreinterpretq_u8_f32(m[1].v)));
  vst1q_u8(p + 32u, vrev32q_u8(vreinterpretq_u8_f32(m[2].v)));
  vst1q_u8(p + 48u, vrev32q_u8(vreinterpretq_u8_f32(m[3].v)));
#else
  for (int r = 0; r < 4; ++r)
    for (int c = 0; c < 4; ++c)
      sd_cull::StoreBEf32(p + r * 16 + c * 4, m[r].f[c]);
#endif
}

[[gnu::always_inline]] inline void MulMat4(const sd_skin::Vec4 a[4],
                                           const sd_skin::Vec4 b[4],
                                           sd_skin::Vec4 out[4]) {
  for (int r = 0; r < 4; ++r) {
    sd_skin::Vec4 acc = sd_skin::VMulLaneFirst<0>(b[0], a[r]);
    acc = sd_skin::VMulLane<1>(acc, b[1], a[r]);
    acc = sd_skin::VMulLane<2>(acc, b[2], a[r]);
    out[r] = sd_skin::VMulLane<3>(acc, b[3], a[r]);
  }
}

template <class S>
[[gnu::noinline]] static bool Run(PPCContext &__restrict ctx, uint8_t *base,
                                  [[maybe_unused]] S &s) {
  if (!On(kSdXform)) [[unlikely]]
    return false;
  if (s.Open()) [[unlikely]]
    return false;

  const uint32_t node_va = ctx.r3.u32;
  if (!detail::Straight(node_va, 208u)) [[unlikely]]
    return false;

  uint8_t *node_p = ::banjo::hot::Raw(base, node_va);
  const uint32_t parent0 = sd_cull::LoadBE32(node_p + 56u);
  if (parent0 == 0u) {
    if (sd_cull::LoadBE32(node_p + 60u) == 0u) {
      s.Hand(kSdXform, 0u);
      return true;
    }
    if (!s.Note(node_va + 60u, 68u)) [[unlikely]]
      return true;
    s.Hand(kSdXform, 1u);
    sd_skin::Vec4 local_m[4];
    LoadMat4BE(node_p + 128u, local_m);
    StoreMat4BE(node_p + 64u, local_m);
    sd_cull::StoreBE32(node_p + 60u, 0u);
    ::banjo::hot::Card(base, node_va + 60u, 68u);
    return true;
  }

  constexpr uint32_t kMaxDepth = 96u;
  uint32_t chain[kMaxDepth + 1u];
  uint32_t depth = 0u;
  int32_t r6 = -1;
  for (uint32_t cur = parent0; cur != 0u;) {
    if (depth >= kMaxDepth || !detail::Straight(cur, 192u)) [[unlikely]]
      return false;
    const uint8_t *cp = ::banjo::hot::Raw(base, cur);
    const uint32_t d = sd_cull::LoadBE32(cp + 60u);
    if (d != 0u && d != 0xFFFFFFFFu) [[unlikely]]
      return false;
    chain[depth] = cur;
    if (d != 0u)
      r6 = int32_t(depth);
    ++depth;
    cur = sd_cull::LoadBE32(cp + 56u);
  }
  chain[depth] = 0u;

  if (r6 >= 0) {
    for (int32_t i = r6; i >= 0; --i) {
      if (!s.Note(chain[i] + 60u, 68u)) [[unlikely]]
        return true;
    }
  }
  const uint32_t leaf_mode = sd_cull::LoadBE32(node_p + 204u);
  if (leaf_mode == 1u) {
    if (!s.Note(node_va + 60u, 4u) || !s.Note(node_va + 112u, 16u)) [[unlikely]]
      return true;
  } else if (leaf_mode == 0u) {
    if (!s.Note(node_va + 60u, 68u)) [[unlikely]]
      return true;
  } else {
    if (!s.Note(node_va + 60u, 4u)) [[unlikely]]
      return true;
  }

  s.Hand(kSdXform, uint32_t(r6 + 2));
  ctx.fpscr.enableFlushMode();

  sd_skin::Vec4 parent_m[4];
  const uint32_t top_clean = chain[uint32_t(r6 + 1)];
  if (top_clean != 0u) {
    LoadMat4BE(::banjo::hot::Raw(base, top_clean) + 64u, parent_m);
  } else {
    const uint32_t root_va = chain[r6];
    uint8_t *rp = ::banjo::hot::Raw(base, root_va);
    LoadMat4BE(rp + 128u, parent_m);
    StoreMat4BE(rp + 64u, parent_m);
    sd_cull::StoreBE32(rp + 60u, 0u);
    ::banjo::hot::Card(base, root_va + 60u, 68u);
    --r6;
  }

  for (int32_t i = r6; i >= 0; --i) {
    const uint32_t cur = chain[i];
    uint8_t *cp = ::banjo::hot::Raw(base, cur);
    sd_skin::Vec4 lm[4], wm[4];
    LoadMat4BE(cp + 128u, lm);
    MulMat4(lm, parent_m, wm);
    StoreMat4BE(cp + 64u, wm);
    sd_cull::StoreBE32(cp + 60u, 0u);
    ::banjo::hot::Card(base, cur + 60u, 68u);
    for (int r = 0; r < 4; ++r)
      parent_m[r] = wm[r];
  }

  if (leaf_mode == 1u) {
    const float lx = sd_cull::LoadBEf32(node_p + 176u);
    const float ly = sd_cull::LoadBEf32(node_p + 180u);
    const float lz = sd_cull::LoadBEf32(node_p + 184u);
#if defined(__aarch64__)
    const float px = vgetq_lane_f32(parent_m[3].v, 0);
    const float py = vgetq_lane_f32(parent_m[3].v, 1);
    const float pz = vgetq_lane_f32(parent_m[3].v, 2);
#else
    const float px = parent_m[3].f[0];
    const float py = parent_m[3].f[1];
    const float pz = parent_m[3].f[2];
#endif
    sd_cull::StoreBEf32(node_p + 112u, lx + px);
    sd_cull::StoreBEf32(node_p + 116u, ly + py);
    sd_cull::StoreBEf32(node_p + 120u, lz + pz);
    sd_cull::StoreBEf32(node_p + 124u, 1.0f);
    sd_cull::StoreBE32(node_p + 60u, 0u);
    ::banjo::hot::Card(base, node_va + 60u, 4u);
    ::banjo::hot::Card(base, node_va + 112u, 16u);
  } else if (leaf_mode == 0u) {
    sd_skin::Vec4 lm[4], wm[4];
    LoadMat4BE(node_p + 128u, lm);
    MulMat4(lm, parent_m, wm);
    StoreMat4BE(node_p + 64u, wm);
    sd_cull::StoreBE32(node_p + 60u, 0u);
    ::banjo::hot::Card(base, node_va + 60u, 68u);
  } else {
    sd_cull::StoreBE32(node_p + 60u, 0u);
    ::banjo::hot::Card(base, node_va + 60u, 4u);
  }
  return true;
}

} // namespace sd_xform

namespace n_sd_xform_8226D480 {
template <class S>
[[gnu::always_inline]] inline bool
Native(PPCContext &__restrict ctx, uint8_t *base, [[maybe_unused]] S &s) {
  return sd_xform::Run(ctx, base, s);
}
} // namespace n_sd_xform_8226D480

// Sleeping Dogs: 40-bit smallest-three quaternion unpacker (sub_828AD3A0,
// 2.41% of active XThreads). Eliminates 67 VMX statements and VectorMaskL/R
// unaligned table shuffles; computes the 3 unpacked lanes + exact omitted-slot
// magnitude directly with NEON.
namespace sd_quat40 {

[[gnu::always_inline]] inline float RsqrtFast2(float x) {
#if defined(__aarch64__) && defined(REX_VMX_FAST_ESTIMATES)
  const float e0 = vrsqrtes_f32(x);
  float e = e0 * vrsqrtss_f32(x * e0, e0);
  e = e * vrsqrtss_f32(x * e, e);
  const uint32x2_t e0v = vreinterpret_u32_f32(vdup_n_f32(e0));
  const uint32x2_t absv = vreinterpret_u32_f32(vabs_f32(vdup_n_f32(e0)));
  const uint32x2_t special = vorr_u32(vceq_u32(e0v, vdup_n_u32(0u)),
                                      vceq_u32(absv, vdup_n_u32(0x7F800000u)));
  return vget_lane_f32(vbsl_f32(special, vdup_n_f32(e0), vdup_n_f32(e)), 0);
#else
  return 1.0f / std::sqrt(x);
#endif
}

template <class S>
[[gnu::always_inline]] inline bool Run(PPCContext &__restrict ctx,
                                       uint8_t *base, [[maybe_unused]] S &s) {
  if (!On(kSdQuat40)) [[unlikely]]
    return false;
  const uint32_t src_va = ctx.r3.u32;
  const uint32_t dst_va = ctx.r4.u32 & ~0xFu;
  if (!detail::Straight(src_va, 5u) || !detail::Straight(dst_va, 16u))
      [[unlikely]]
    return false;
  s.Hand(kSdQuat40, 1u);
  ctx.fpscr.enableFlushMode();

  const uint8_t *p = ::banjo::hot::Raw(base, src_va);
  const uint32_t b0 = p[0], b1 = p[1], b2 = p[2], b3 = p[3], b4 = p[4];
  const uint32_t u0 = b0 | ((b1 & 0xFu) << 8);
  const uint32_t u1 = (b1 >> 4) | (b2 << 4);
  const uint32_t u2 = b3 | ((b4 & 0xFu) << 8);
  const uint32_t omit = (b4 >> 4) & 3u;
  const uint32_t neg = (b4 >> 6) & 1u;

  const float kScale = sd_skin::ScaleConst(0x39B51B97u); // sqrt(2)/4095
  const float kBias = sd_skin::ScaleConst(0xBF3504F3u);  // -sqrt(2)/2
#if defined(__aarch64__)
  const uint32_t ua[4] = {u0, u1, u2, 0u};
  const float32x4_t uf = vcvtq_f32_u32(vld1q_u32(ua));
#if defined(REX_VMX_FUSED_MADD)
  const float32x4_t av = vfmaq_n_f32(vdupq_n_f32(kBias), uf, kScale);
#else
  const float32x4_t av = vaddq_f32(vmulq_n_f32(uf, kScale), vdupq_n_f32(kBias));
#endif
  const float32x4_t sq = vmulq_f32(av, av);
  const float a0 = vgetq_lane_f32(av, 0);
  const float a1 = vgetq_lane_f32(av, 1);
  const float a2 = vgetq_lane_f32(av, 2);
  const float dot =
      vgetq_lane_f32(sq, 2) + (vgetq_lane_f32(sq, 1) + vgetq_lane_f32(sq, 0));
#else
  const float a0 = float(u0) * kScale + kBias;
  const float a1 = float(u1) * kScale + kBias;
  const float a2 = float(u2) * kScale + kBias;
  const float dot = (a2 * a2) + (a1 * a1 + a0 * a0);
#endif
  const float rem = 1.0f - dot;
  float w = (rem > 0.0f) ? (rem * RsqrtFast2(rem)) : 0.0f;
  if (neg) {
    uint32_t wu;
    std::memcpy(&wu, &w, 4);
    wu ^= 0x80000000u;
    std::memcpy(&w, &wu, 4);
  }

  float q[4];
  if (omit == 0u) {
    q[0] = w;
    q[1] = a0;
    q[2] = a1;
    q[3] = a2;
  } else if (omit == 1u) {
    q[0] = a0;
    q[1] = w;
    q[2] = a1;
    q[3] = a2;
  } else if (omit == 2u) {
    q[0] = a0;
    q[1] = a1;
    q[2] = w;
    q[3] = a2;
  } else {
    q[0] = a0;
    q[1] = a1;
    q[2] = a2;
    q[3] = w;
  }

  if (!s.Note(dst_va, 16u)) [[unlikely]]
    return true;
  ::banjo::hot::Card(base, dst_va, 16u);
  uint8_t *dst = ::banjo::hot::Raw(base, dst_va);
#if defined(__aarch64__)
  vst1q_u8(dst, vrev32q_u8(vreinterpretq_u8_f32(vld1q_f32(q))));
#else
  sd_cull::StoreBEf32(dst + 0u, q[0]);
  sd_cull::StoreBEf32(dst + 4u, q[1]);
  sd_cull::StoreBEf32(dst + 8u, q[2]);
  sd_cull::StoreBEf32(dst + 12u, q[3]);
#endif
  return true;
}

} // namespace sd_quat40

namespace n_sd_quat40_828AD3A0 {
template <class S>
[[gnu::always_inline]] inline bool
Native(PPCContext &__restrict ctx, uint8_t *base, [[maybe_unused]] S &s) {
  return sd_quat40::Run(ctx, base, s);
}
} // namespace n_sd_quat40_828AD3A0

// Sleeping Dogs: 8-corner AABB frustum test + distance/LOD screen-size
// projection (sub_822730E8, #3 hottest function on Main XThread). Eliminates
// 56 spilled VMX registers and 24 VectorMaskL/R unaligned loads.
namespace sd_frustum_lod {

[[gnu::always_inline]] inline float RcpFast(float x) {
#if defined(__aarch64__) && defined(REX_VMX_FAST_ESTIMATES)
  float e = vrecpes_f32(x);
  e = e * vrecpss_f32(x, e);
  e = e * vrecpss_f32(x, e);
  return e;
#else
  return 1.0f / x;
#endif
}

[[gnu::always_inline]] inline float MaxNum(float a, float b) {
#if defined(__aarch64__)
  return vget_lane_f32(vmaxnm_f32(vdup_n_f32(a), vdup_n_f32(b)), 0);
#else
  return (a == a) ? ((a > b || b != b) ? a : b) : b;
#endif
}

template <class S>
[[gnu::always_inline]] inline bool Run(PPCContext &__restrict ctx,
                                       uint8_t *base, [[maybe_unused]] S &s) {
  if (!On(kSdFrustumLod)) [[unlikely]]
    return false;
  const uint32_t vp_va = ctx.r3.u32;
  const uint32_t obj_va = ctx.r7.u32;
  const uint32_t out_va = ctx.r8.u32;
  if (!detail::Straight(vp_va, 64u) || !detail::Straight(obj_va, 48u) ||
      !detail::Straight(out_va, 8u)) [[unlikely]]
    return false;
  const uint8_t *obj = ::banjo::hot::Raw(base, obj_va);
  const uint32_t world_va = sd_skin::ReadBE32(obj + 44u);
  if (!detail::Straight(world_va, 64u)) [[unlikely]]
    return false;

  s.Hand(kSdFrustumLod, 1u);
  ctx.fpscr.enableFlushMode();

  const float far_z = float(ctx.f1.f64);
  const double min_proj = ctx.f2.f64;
  const float dist_bias = float(ctx.f3.f64);
  const float lod_scale = float(uint16_t(sd_skin::ReadBE16(obj + 28u)));

  const uint8_t *vpp = ::banjo::hot::Raw(base, vp_va);
  const uint8_t *wp = ::banjo::hot::Raw(base, world_va);
  const sd_skin::Vec4 vp0 = sd_skin::LoadBE4(vpp + 0u);
  const sd_skin::Vec4 vp1 = sd_skin::LoadBE4(vpp + 16u);
  const sd_skin::Vec4 vp2 = sd_skin::LoadBE4(vpp + 32u);
  const sd_skin::Vec4 vp3 = sd_skin::LoadBE4(vpp + 48u);

  auto mul_row = [&](const sd_skin::Vec4 &w) {
    sd_skin::Vec4 acc = sd_skin::VMulLaneFirst<0>(vp0, w);
    acc = sd_skin::VMulLane<1>(acc, vp1, w);
    acc = sd_skin::VMulLane<2>(acc, vp2, w);
    return sd_skin::VMulLane<3>(acc, vp3, w);
  };
  const sd_skin::Vec4 m0 = mul_row(sd_skin::LoadBE4(wp + 0u));
  const sd_skin::Vec4 m1 = mul_row(sd_skin::LoadBE4(wp + 16u));
  const sd_skin::Vec4 m2 = mul_row(sd_skin::LoadBE4(wp + 32u));
  const sd_skin::Vec4 m3 = mul_row(sd_skin::LoadBE4(wp + 48u));

  const sd_skin::Vec4 bmin = sd_skin::LoadBE4(obj + 0u);
  const sd_skin::Vec4 bmax = sd_skin::LoadBE4(obj + 16u);
  const sd_skin::Vec4 ext = sd_skin::VSub(bmax, bmin);

#if defined(__aarch64__)
  const sd_skin::Vec4 b0s = {vdupq_laneq_f32(bmin.v, 0)};
  const sd_skin::Vec4 b1s = {vdupq_laneq_f32(bmin.v, 1)};
  const sd_skin::Vec4 b2s = {vdupq_laneq_f32(bmin.v, 2)};
  sd_skin::Vec4 c0 = sd_skin::VMadd(m0, b0s, m3);
  c0 = sd_skin::VMadd(m1, b1s, c0);
  c0 = sd_skin::VMadd(m2, b2s, c0);
  const sd_skin::Vec4 ex = sd_skin::VMulLaneFirst<0>(m0, ext);
  const sd_skin::Vec4 ey = sd_skin::VMulLaneFirst<1>(m1, ext);
  const sd_skin::Vec4 ez = sd_skin::VMulLaneFirst<2>(m2, ext);
#else
  sd_skin::Vec4 c0 = sd_skin::VMadd(m0, sd_skin::VSplat(bmin.f[0]), m3);
  c0 = sd_skin::VMadd(m1, sd_skin::VSplat(bmin.f[1]), c0);
  c0 = sd_skin::VMadd(m2, sd_skin::VSplat(bmin.f[2]), c0);
  const sd_skin::Vec4 ex = sd_skin::VMul(m0, sd_skin::VSplat(ext.f[0]));
  const sd_skin::Vec4 ey = sd_skin::VMul(m1, sd_skin::VSplat(ext.f[1]));
  const sd_skin::Vec4 ez = sd_skin::VMul(m2, sd_skin::VSplat(ext.f[2]));
#endif
  const sd_skin::Vec4 exy = sd_skin::VAdd(ex, ey);
  sd_skin::Vec4 c[8];
  c[0] = c0;
  c[1] = sd_skin::VAdd(c0, ex);
  c[2] = sd_skin::VAdd(c0, ey);
  c[3] = sd_skin::VAdd(c0, exy);
  c[4] = sd_skin::VAdd(c0, ez);
  c[5] = sd_skin::VAdd(c[1], ez);
  c[6] = sd_skin::VAdd(c[2], ez);
  c[7] = sd_skin::VAdd(c[3], ez);

#if defined(__aarch64__)
  static constexpr uint32_t kMaskU[4] = {0xC0000000u, 0xC0000000u, 0x40000000u,
                                         0x80000000u};
  static constexpr uint8_t kPermXXZZ[16] = {0, 1, 2,  3,  4, 5, 6,  7,
                                            8, 9, 10, 11, 8, 9, 10, 11};
  const uint32x4_t clip_mask = vld1q_u32(kMaskU);
  const uint8x16_t tbl_xyzz = vld1q_u8(kPermXXZZ);
  const uint32x4_t bit_hi = vdupq_n_u32(0x80000000u);
  const uint32x4_t bit_lo = vdupq_n_u32(0x40000000u);
  const float32x2_t z_pair = vset_lane_f32(far_z, vdup_n_f32(0.0f), 1);

  uint32x4_t all_out = vdupq_n_u32(0xFFFFFFFFu);
  uint32x4_t any_out = vdupq_n_u32(0u);
  for (int i = 0; i < 8; ++i) {
    const float32x4_t lhs = vreinterpretq_f32_u8(
        vqtbl1q_u8(vreinterpretq_u8_f32(c[i].v), tbl_xyzz));
    const float32x2_t w_pair = vdup_laneq_f32(c[i].v, 3);
    const float32x4_t rhs = vcombine_f32(w_pair, z_pair);
    const uint32x4_t gt = vandq_u32(vcgtq_f32(lhs, rhs), bit_hi);
    const uint32x4_t lt = vandq_u32(vcltq_f32(lhs, vnegq_f32(rhs)), bit_lo);
    const uint32x4_t code = vorrq_u32(gt, lt);
    all_out = vandq_u32(all_out, code);
    any_out = vorrq_u32(any_out, code);
  }
  const bool outside = vmaxvq_u32(vandq_u32(all_out, clip_mask)) != 0u;
  const bool inside = vmaxvq_u32(vandq_u32(any_out, clip_mask)) == 0u;
#else
  uint32_t all_out[4] = {0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu};
  uint32_t any_out[4] = {0u, 0u, 0u, 0u};
  for (int i = 0; i < 8; ++i) {
    const float lhs[4] = {c[i].f[0], c[i].f[1], c[i].f[2], c[i].f[2]};
    const float rhs[4] = {c[i].f[3], c[i].f[3], 0.0f, far_z};
    for (int l = 0; l < 4; ++l) {
      uint32_t code = 0u;
      if (lhs[l] > rhs[l])
        code |= 0x80000000u;
      if (lhs[l] < -rhs[l])
        code |= 0x40000000u;
      all_out[l] &= code;
      any_out[l] |= code;
    }
  }
  const uint32_t cm[4] = {0xC0000000u, 0xC0000000u, 0x40000000u, 0x80000000u};
  bool outside = false;
  bool inside = true;
  for (int l = 0; l < 4; ++l) {
    if (all_out[l] & cm[l])
      outside = true;
    if (any_out[l] & cm[l])
      inside = false;
  }
#endif

  const sd_skin::Vec4 diag = sd_skin::VSub(c[7], c[0]);
  const sd_skin::Vec4 center =
      sd_skin::VMul(sd_skin::VAdd(c[0], c[7]), sd_skin::VSplat(0.5f));
  const float d2 = sd_skin::Dp3Scalar(diag, diag);
  const float c2 = sd_skin::Dp3Scalar(center, center);
#if defined(__aarch64__) && defined(REX_VMX_FAST_ESTIMATES)
  const float32x2_t dc2 = vset_lane_f32(c2, vdup_n_f32(d2), 1);
  const float32x2_t dc_nz = vmax_f32(dc2, vdup_n_f32(1e-20f));
  float32x2_t ir = vrsqrte_f32(dc_nz);
  ir = vmul_f32(ir, vrsqrts_f32(vmul_f32(dc_nz, ir), ir));
  ir = vmul_f32(ir, vrsqrts_f32(vmul_f32(dc_nz, ir), ir));
  const float32x2_t dclen = vmul_f32(dc2, ir);
  const float dlen = vget_lane_f32(dclen, 0);
  const float clen = vget_lane_f32(dclen, 1);
#else
  const float dlen = (d2 > 0.0f) ? (d2 / std::sqrt(d2)) : 0.0f;
  const float clen = (c2 > 0.0f) ? (c2 / std::sqrt(c2)) : 0.0f;
#endif
  const float radius = dlen * 0.5f;
  const float dist =
      MaxNum(clen - radius, sd_skin::ScaleConst(0x38D1B717u)); // 1e-4f
  const float denom = MaxNum(1.0f, dist - dist_bias);
  const float proj = (dlen * lod_scale) * RcpFast(denom);

  if (!s.Note(out_va, 8u)) [[unlikely]]
    return true;
  ::banjo::hot::Card(base, out_va, 8u);
  uint8_t *out_p = ::banjo::hot::Raw(base, out_va);
  sd_cull::StoreBEf32(out_p + 0u, dist);
  sd_cull::StoreBEf32(out_p + 4u, proj);

  const uint32_t ret =
      outside ? 3u : ((double(proj) < min_proj) ? 4u : (inside ? 1u : 0u));
  ctx.r3.u64 = ret;
  ctx.f0.f64 = double(proj);
  ctx.f11.f64 = double(dist);
  return true;
}

} // namespace sd_frustum_lod

namespace n_sd_frustum_lod_822730E8 {
template <class S>
[[gnu::always_inline]] inline bool
Native(PPCContext &__restrict ctx, uint8_t *base, [[maybe_unused]] S &s) {
  return sd_frustum_lod::Run(ctx, base, s);
}
} // namespace n_sd_frustum_lod_822730E8

// sub_82B3F3F8 - Wwise Vorbis mdct_backward(int n, float* in).
// Exact native of Sleeping Dogs TU1's paired-layout Vorbis IMDCT using the
// constant tables at 0x82FC2F00 (sincos0[513], sincos1[512], cPI2/3/1, bitrev).
// Expects n to be a power of 2 in [64, 4096] and [in, in + n/2 * 4) straight.
namespace sd_audio_imdct {

constexpr uint32_t kTableVA = 0x82FC2F00u;

struct Tables {
  float sincos0[1026]; // 513 pairs (+0..+4103)
  float sincos1[1024]; // 512 pairs (+4104..+8199)
  float cPI2_8;        // +8208
  float cPI3_8;        // +8224
  float cPI1_8;        // +8240
  uint8_t bitrev[16];  // +8256
};

[[gnu::always_inline]] inline float LoadBEf32(const uint8_t *p) {
  uint32_t u;
  std::memcpy(&u, p, 4);
  u = __builtin_bswap32(u);
  float f;
  std::memcpy(&f, &u, 4);
  return f;
}

[[gnu::always_inline]] inline void StoreBEf32(uint8_t *p, float f) {
  uint32_t u;
  std::memcpy(&u, &f, 4);
  u = __builtin_bswap32(u);
  std::memcpy(p, &u, 4);
}

inline const Tables &GetTables(uint8_t *base) {
  static Tables tbl{};
  static std::atomic<uint8_t> state{0};
  if (state.load(std::memory_order_acquire) != 2u) [[unlikely]] {
    uint8_t expected = 0u;
    if (state.compare_exchange_strong(expected, 1u,
                                      std::memory_order_acq_rel)) {
      const uint8_t *tp = ::banjo::hot::Raw(base, kTableVA);
      for (int i = 0; i < 1026; ++i)
        tbl.sincos0[i] = LoadBEf32(tp + i * 4);
      for (int i = 0; i < 1024; ++i)
        tbl.sincos1[i] = LoadBEf32(tp + 4104u + i * 4);
      tbl.cPI2_8 = LoadBEf32(tp + 8208u);
      tbl.cPI3_8 = LoadBEf32(tp + 8224u);
      tbl.cPI1_8 = LoadBEf32(tp + 8240u);
      std::memcpy(tbl.bitrev, tp + 8256u, 16u);
      state.store(2u, std::memory_order_release);
    } else {
      while (state.load(std::memory_order_acquire) != 2u) {
#if defined(__aarch64__)
        asm volatile("yield" ::: "memory");
#endif
      }
    }
  }
  return tbl;
}

[[gnu::always_inline]] inline void Butterfly8(float *__restrict x) {
  const float s0 = x[0] + x[1], d0 = x[0] - x[1];
  const float s1 = x[2] + x[3], d1 = x[2] - x[3];
  const float s2 = x[4] + x[5], d2 = x[4] - x[5];
  const float s3 = x[6] + x[7], d3 = x[6] - x[7];
  x[0] = d2 + d1;
  x[1] = d3 - d0;
  x[2] = d2 - d1;
  x[3] = d3 + d0;
  x[4] = s2 - s0;
  x[5] = s3 - s1;
  x[6] = s2 + s0;
  x[7] = s3 + s1;
}

inline void Butterfly16(float *__restrict x, float cPI2_8) {
  float sa[4], sb[4], da[4], db[4];
  for (int k = 0; k < 4; ++k) {
    const float a0 = x[8 + 2 * k], a1 = x[8 + 2 * k + 1];
    const float b0 = x[2 * k], b1 = x[2 * k + 1];
    da[k] = a0 - a1;
    sa[k] = a0 + a1;
    db[k] = b0 - b1;
    sb[k] = b0 + b1;
  }
  x[0] = cPI2_8 * (da[0] - da[1]);
  x[1] = -cPI2_8 * (db[0] + db[1]);
  x[2] = cPI2_8 * (da[0] + da[1]);
  x[3] = cPI2_8 * (db[0] - db[1]);
  x[4] = da[2];
  x[5] = -db[3];
  x[6] = da[3];
  x[7] = db[2];
  for (int k = 0; k < 4; ++k) {
    x[8 + 2 * k] = sa[k];
    x[8 + 2 * k + 1] = sb[k];
  }
  Butterfly8(x);
  Butterfly8(x + 8);
}

inline void Butterfly32(float *__restrict x, float cPI1_8, float cPI2_8,
                        float cPI3_8) {
  float sa[8], sb[8], da[8], db[8];
  for (int k = 0; k < 8; ++k) {
    const float a0 = x[16 + 2 * k], a1 = x[16 + 2 * k + 1];
    const float b0 = x[2 * k], b1 = x[2 * k + 1];
    da[k] = a0 - a1;
    sa[k] = a0 + a1;
    db[k] = b0 - b1;
    sb[k] = b0 + b1;
  }
  x[0] = cPI3_8 * da[0] - cPI1_8 * da[1];
  x[1] = -cPI1_8 * db[0] - cPI3_8 * db[1];
  x[2] = cPI1_8 * da[0] + cPI3_8 * da[1];
  x[3] = cPI3_8 * db[0] - cPI1_8 * db[1];
  x[4] = cPI2_8 * (da[2] - da[3]);
  x[5] = -cPI2_8 * (db[2] + db[3]);
  x[6] = cPI2_8 * (da[2] + da[3]);
  x[7] = cPI2_8 * (db[2] - db[3]);
  x[8] = cPI1_8 * da[4] - cPI3_8 * da[5];
  x[9] = -cPI3_8 * db[4] - cPI1_8 * db[5];
  x[10] = cPI3_8 * da[4] + cPI1_8 * da[5];
  x[11] = cPI1_8 * db[4] - cPI3_8 * db[5];
  x[12] = da[6];
  x[13] = -db[7];
  x[14] = da[7];
  x[15] = db[6];
  for (int k = 0; k < 8; ++k) {
    x[16 + 2 * k] = sa[k];
    x[16 + 2 * k + 1] = sb[k];
  }
  Butterfly16(x, cPI2_8);
  Butterfly16(x + 16, cPI2_8);
}

inline void ButterflyGeneric(const float *__restrict sincos0,
                             float *__restrict x, int points, int trigint) {
  const float *T = sincos0;
  float *x1 = x + points - 4;
  float *x2 = x + (points >> 1) - 4;
  while (T < sincos0 + 1024) {
    const float t0 = T[0], t1 = T[1];
    const float a0 = x1[0], a1 = x1[1], a2 = x1[2], a3 = x1[3];
    const float b0 = x2[0], b1 = x2[1], b2 = x2[2], b3 = x2[3];
    const float da0 = a0 - a1, da1 = a2 - a3;
    const float db0 = b0 - b1, db1 = b2 - b3;
    x1[0] = a0 + a1;
    x1[1] = b0 + b1;
    x1[2] = a2 + a3;
    x1[3] = b2 + b3;
    x2[0] = -da1 * t0 + da0 * t1;
    x2[1] = -db0 * t0 - db1 * t1;
    x2[2] = da0 * t0 + da1 * t1;
    x2[3] = -db1 * t0 + db0 * t1;
    T += trigint;
    x1 -= 4;
    x2 -= 4;
  }
  do {
    const float t0 = T[0], t1 = T[1];
    const float a0 = x1[0], a1 = x1[1], a2 = x1[2], a3 = x1[3];
    const float b0 = x2[0], b1 = x2[1], b2 = x2[2], b3 = x2[3];
    const float da0 = a0 - a1, da1 = a2 - a3;
    const float db0 = b0 - b1, db1 = b2 - b3;
    x1[0] = a0 + a1;
    x1[1] = b0 + b1;
    x1[2] = a2 + a3;
    x1[3] = b2 + b3;
    x2[0] = da0 * t0 - da1 * t1;
    x2[1] = -db1 * t0 - db0 * t1;
    x2[2] = da1 * t0 + da0 * t1;
    x2[3] = db0 * t0 - db1 * t1;
    T -= trigint;
    x1 -= 4;
    x2 -= 4;
  } while (T > sincos0);
}

template <class S>
[[gnu::always_inline]] inline bool Run(PPCContext &__restrict ctx,
                                       uint8_t *base, [[maybe_unused]] S &s) {
  if (!On(kSdAudioImdct)) [[unlikely]]
    return false;
  const int32_t n = ctx.r3.s32;
  const uint32_t in_va = ctx.r4.u32;
  if (n < 64 || n > 4096 || (n & (n - 1)) != 0) [[unlikely]]
    return false;
  const uint32_t n2 = uint32_t(n) >> 1;
  const uint32_t bytes = n2 * 4u;
  if (!detail::Straight(in_va, bytes)) [[unlikely]]
    return false;

  s.Hand(kSdAudioImdct, uint32_t(n));
  ctx.fpscr.enableFlushMode();
  const Tables &tbl = GetTables(base);

  alignas(16) float buf[2048];
  const uint8_t *in_p = ::banjo::hot::Raw(base, in_va);
#if defined(__aarch64__)
  for (uint32_t i = 0; i < n2; i += 4u) {
    uint8x16_t v = vld1q_u8(in_p + i * 4u);
    vst1q_u8(reinterpret_cast<uint8_t *>(buf + i), vrev32q_u8(v));
  }
#else
  for (uint32_t i = 0; i < n2; ++i)
    buf[i] = LoadBEf32(in_p + i * 4u);
#endif

  int ld = 4;
  uint32_t m = 16u;
  while ((m & uint32_t(n)) == 0u) {
    m <<= 1;
    ++ld;
  }
  const int shift = 13 - ld;
  const int step = 2 << shift;
  const int in2 = int(n2);
  const int in4 = n >> 2;

  // Stage 1: prescale
  {
    const float *T = tbl.sincos0;
    float *x = buf + in2 - 3;
    while (x >= buf + in4) {
      const float t0 = T[0], t1 = T[1];
      const float a = x[0], b = x[2];
      x[0] = t1 * b + t0 * a;
      x[2] = t0 * b - t1 * a;
      T += step;
      x -= 4;
    }
    while (x >= buf) {
      const float t0 = T[0], t1 = T[1];
      const float a = x[0], b = x[2];
      x[0] = t0 * b + t1 * a;
      x[2] = t1 * b - t0 * a;
      T -= step;
      x -= 4;
    }
  }

  // Stage 2: step 2
  {
    const float *T = tbl.sincos0;
    float *x0 = buf + in2 - 4;
    float *x1 = buf;
    while (x0 >= buf + in4) {
      const float t0 = T[0], t1 = T[1];
      T += step;
      const float u0 = T[0], u1 = T[1];
      const float x1_0 = x1[0], x1_2 = x1[2];
      const float x0_0 = x0[0], x0_2 = x0[2];
      x0[0] = t1 * x1_2 - t0 * x1_0;
      x0[2] = t0 * x1_2 + t1 * x1_0;
      x1[0] = u0 * x0_2 - u1 * x0_0;
      x1[2] = u1 * x0_2 + u0 * x0_0;
      x0 -= 4;
      x1 += 4;
    }
  }

  // Stage 3: generic butterflies
  for (int i = 0; i < 7 - shift; ++i) {
    const int s0 = 1 << i;
    const int s1 = in2 >> i;
    const int s2 = (4 << shift) << i;
    for (int j = 0; j < s0; ++j) {
      ButterflyGeneric(tbl.sincos0, buf + j * s1, s1, s2);
    }
  }

  // Stage 4: 32 -> 16 -> 8 butterflies
  for (int j = 0; j < in2; j += 32) {
    Butterfly32(buf + j, tbl.cPI1_8, tbl.cPI2_8, tbl.cPI3_8);
  }

  // Stage 5: bitreverse pairs
  {
    int k = 0;
    float *x = buf + in2 - 2;
    while (x > buf) {
      const uint32_t rev = (uint32_t(tbl.bitrev[k & 0xF]) << 8) |
                           (uint32_t(tbl.bitrev[(k >> 4) & 0xF]) << 4) |
                           uint32_t(tbl.bitrev[k >> 8]);
      float *rptr = buf + (int32_t(rev) >> shift);
      if (x > rptr) {
        std::swap(x[0], rptr[0]);
        std::swap(x[1], rptr[1]);
      }
      x -= 2;
      ++k;
    }
  }

  // Stage 6: step 7 (reflects at T_start + 1024)
  {
    const float *T_start =
        (step >= 4) ? (tbl.sincos0 + (step >> 1)) : tbl.sincos1;
    const float *T = T_start;
    float *w0 = buf;
    float *w1 = buf + in2;
    while (w0 < w1 && T < T_start + 1024) {
      w1 -= 2;
      float r0 = w0[0] + w1[0];
      float r1 = w1[1] - w0[1];
      const float r2 = T[1] * r0 + T[0] * r1;
      const float r3 = T[0] * r0 - T[1] * r1;
      r0 = (w0[1] + w1[1]) * 0.5f;
      r1 = (w0[0] - w1[0]) * 0.5f;
      w0[0] = r0 + r2 * 0.5f;
      w0[1] = r1 - r3 * 0.5f;
      w1[0] = r0 - r2 * 0.5f;
      w1[1] = -r1 - r3 * 0.5f;
      w0 += 2;
      T += step;
    }
    while (w0 < w1) {
      T -= step;
      w1 -= 2;
      float r0 = w0[0] + w1[0];
      float r1 = w1[1] - w0[1];
      const float r2 = T[0] * r0 + T[1] * r1;
      const float r3 = T[1] * r0 - T[0] * r1;
      r0 = (w0[1] + w1[1]) * 0.5f;
      r1 = (w0[0] - w1[0]) * 0.5f;
      w0[0] = r0 + r2 * 0.5f;
      w0[1] = r1 - r3 * 0.5f;
      w1[0] = r0 - r2 * 0.5f;
      w1[1] = -r1 - r3 * 0.5f;
      w0 += 2;
    }
  }

  // Stage 7: step 8
  {
    const int step4 = step >> 2;
    if (step4 > 1) {
      const float *T =
          (step4 >= 4) ? (tbl.sincos0 + (step4 >> 1)) : tbl.sincos1;
      float *w = buf;
      while (w < buf + in2) {
        const float w0 = w[0], w1 = w[1];
        w[0] = w0 * T[0] - w1 * T[1];
        w[1] = -(w0 * T[1] + w1 * T[0]);
        T += step4;
        w += 2;
      }
    } else if (step4 == 1) {
      const float *T0 = tbl.sincos0;
      const float *T1 = tbl.sincos1;
      float *w = buf;
      for (int k = 0; k < 512 && w < buf + in2; ++k) {
        const float cA = 0.5f * (T0[2 * k] + T1[2 * k]);
        const float sA = 0.5f * (T0[2 * k + 1] + T1[2 * k + 1]);
        const float cB = 0.5f * (T1[2 * k] + T0[2 * k + 2]);
        const float sB = 0.5f * (T1[2 * k + 1] + T0[2 * k + 3]);
        const float w0 = w[0], w1 = w[1], w2 = w[2], w3 = w[3];
        w[0] = w0 * cA - w1 * sA;
        w[1] = -(w0 * sA + w1 * cA);
        w[2] = w2 * cB - w3 * sB;
        w[3] = -(w2 * sB + w3 * cB);
        w += 4;
      }
    }
  }

  if (!s.Note(in_va, bytes)) [[unlikely]]
    return true;
  ::banjo::hot::Card(base, in_va, bytes);
  uint8_t *out_p = ::banjo::hot::Raw(base, in_va);
#if defined(__aarch64__)
  for (uint32_t i = 0; i < n2; i += 4u) {
    uint8x16_t v = vld1q_u8(reinterpret_cast<const uint8_t *>(buf + i));
    vst1q_u8(out_p + i * 4u, vrev32q_u8(v));
  }
#else
  for (uint32_t i = 0; i < n2; ++i)
    StoreBEf32(out_p + i * 4u, buf[i]);
#endif
  return true;
}

} // namespace sd_audio_imdct

namespace n_sd_audio_imdct_82B3F3F8 {
template <class S>
[[gnu::always_inline]] inline bool
Native(PPCContext &__restrict ctx, uint8_t *base, [[maybe_unused]] S &s) {
  return sd_audio_imdct::Run(ctx, base, s);
}
} // namespace n_sd_audio_imdct_82B3F3F8

// sub_8231D750 - Sleeping Dogs 'QCMP' LZSS + 32-entry match-ring decompressor.
// Arguments: r3 = compressed buffer VA ('QCMP' header), r5 = dst VA.
// Returns decompressed byte count in r3 (or declines on non-BE 'QCMP' /
// bounds mismatch). Pre-scans tokens so the exact output size is checked with
// s.Note before writing, and invokes sub_82208240 at yield checkpoints matching
// the global threshold at 0x82F8BCFC.
namespace sd_lz_decomp {

constexpr uint32_t kMagicQCMP = 0x51434D50u;
constexpr uint32_t kYieldThresholdVA = 0x82F8BCFCu;

template <class C, class S>
[[gnu::always_inline]] inline bool Run(PPCContext &__restrict ctx,
                                       uint8_t *base, [[maybe_unused]] S &s) {
  if (!On(kSdLzDecomp)) [[unlikely]]
    return false;
  const uint32_t hdr_va = ctx.r3.u32;
  const uint32_t dst_va = ctx.r5.u32;
  if (!detail::Straight(hdr_va, 64u)) [[unlikely]]
    return false;
  const uint8_t *hdr = ::banjo::hot::Raw(base, hdr_va);
  if (sd_skin::ReadBE32(hdr) != kMagicQCMP) [[unlikely]]
    return false;

  const uint32_t header_size = sd_skin::ReadBE32(hdr + 8u);
  const uint32_t total_len = sd_skin::ReadBE32(hdr + 20u);
  if (total_len < header_size) [[unlikely]]
    return false;
  const uint32_t comp_len = total_len - header_size;
  if (uint64_t(hdr_va) + header_size + comp_len > 0x100000000ull) [[unlikely]]
    return false;
  const uint32_t src_va = hdr_va + header_size;

  if (comp_len == 0u) {
    s.Hand(kSdLzDecomp, 0u);
    ctx.r3.s64 = 0;
    return true;
  }
  if (!detail::Straight(src_va, comp_len)) [[unlikely]]
    return false;

  const uint8_t *__restrict src = ::banjo::hot::Raw(base, src_va);
  const uint8_t *const src_end = src + comp_len;

  // Dry-run pre-scan: compute exact output size and validate all offsets/tags.
  uint32_t ring_len[32] = {};
  uint32_t ring_dist[32] = {};
  uint32_t ring_idx = 0u;
  uint64_t out_total = 0u;
  for (const uint8_t *p = src; p < src_end;) {
    const uint8_t op = *p++;
    if (op < 32u) {
      const uint32_t lit = uint32_t(op) + 1u;
      if (size_t(src_end - p) < lit) [[unlikely]]
        return false;
      p += lit;
      out_total += lit;
    } else if ((op >> 5) == 1u) {
      const uint32_t idx = op & 0x1Fu;
      const uint32_t len = ring_len[idx];
      const uint32_t dist = ring_dist[idx];
      if (len > 0u && (dist == 0u || dist > out_total)) [[unlikely]]
        return false;
      out_total += len;
    } else {
      const uint32_t tag = op >> 5;
      if (p >= src_end) [[unlikely]]
        return false;
      const uint32_t dist = (uint32_t(op & 0x1Fu) << 8) | uint32_t(*p++);
      uint32_t len = tag + 1u;
      if (tag == 7u) {
        if (p >= src_end) [[unlikely]]
          return false;
        len = uint32_t(*p++) + 1u;
      }
      ring_len[ring_idx] = len;
      ring_dist[ring_idx] = dist;
      ring_idx = (ring_idx + 1u) & 31u;
      if (len > 0u && (dist == 0u || dist > out_total)) [[unlikely]]
        return false;
      out_total += len;
    }
    if (out_total > 0x7FFFFFFFull) [[unlikely]]
      return false;
  }

  const uint32_t out_size = uint32_t(out_total);
  if (out_size != 0u && !detail::Straight(dst_va, out_size)) [[unlikely]]
    return false;

  s.Hand(kSdLzDecomp, out_size);
  if (out_size != 0u && !s.Note(dst_va, out_size)) [[unlikely]]
    return true;

  uint8_t *__restrict dst = ::banjo::hot::Raw(base, dst_va);
  const uint8_t *const yield_ptr = ::banjo::hot::Raw(base, kYieldThresholdVA);
  uint32_t cur_out = 0u;
  uint32_t last_yield_out = 0u;
  uint32_t ring[32] = {};
  uint32_t rpos = 0u;

  for (const uint8_t *p = src; p < src_end;) {
    const uint32_t yield_thresh = sd_skin::ReadBE32(yield_ptr);
    const uint8_t op = *p++;
    if ((cur_out - last_yield_out) > yield_thresh) [[unlikely]] {
      last_yield_out = cur_out;
      ctx.r3.s64 = 0;
      C::sub_82208240(ctx, base, s);
      if (s.Stopped()) {
        if (cur_out != 0u)
          ::banjo::hot::Card(base, dst_va, cur_out);
        return true;
      }
    }

    if (op < 32u) {
      const uint32_t lit = uint32_t(op) + 1u;
      std::memcpy(dst + cur_out, p, lit);
      p += lit;
      cur_out += lit;
    } else {
      uint32_t len;
      uint32_t dist;
      if ((op >> 5) == 1u) {
        const uint32_t packed = ring[op & 0x1Fu];
        len = packed >> 16;
        dist = packed & 0xFFFFu;
      } else {
        const uint32_t tag = op >> 5;
        dist = (uint32_t(op & 0x1Fu) << 8) | uint32_t(*p++);
        len = (tag == 7u) ? (uint32_t(*p++) + 1u) : (tag + 1u);
        ring[rpos] = (len << 16) | dist;
        rpos = (rpos + 1u) & 31u;
      }
      if (len != 0u) {
        uint8_t *d = dst + cur_out;
        const uint8_t *sref = d - dist;
        if (dist >= len) {
          std::memcpy(d, sref, len);
        } else if (dist == 1u) {
          std::memset(d, sref[0], len);
        } else {
          for (uint32_t k = 0u; k < len; ++k)
            d[k] = sref[k];
        }
        cur_out += len;
      }
    }
  }

  if (out_size != 0u)
    ::banjo::hot::Card(base, dst_va, out_size);
  ctx.r3.s64 = int32_t(out_size);
  return true;
}

} // namespace sd_lz_decomp

namespace n_sd_lz_decomp_8231D750 {
template <class C, class S>
[[gnu::always_inline]] inline bool
Native(PPCContext &__restrict ctx, uint8_t *base, [[maybe_unused]] S &s) {
  return sd_lz_decomp::Run<C>(ctx, base, s);
}
} // namespace n_sd_lz_decomp_8231D750

} // namespace banjo::hand
