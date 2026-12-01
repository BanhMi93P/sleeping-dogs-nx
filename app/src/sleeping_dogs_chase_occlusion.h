// Sleeping Dogs Switch: Method 2 accurate vehicle/target occlusion check.
//
// Xbox 360 implements World.c_gameslice._async_is_target_occluded (0x82726F48)
// via D3DQUERYTYPE_OCCLUSION hardware bounding-box sample counts against the
// rendered depth buffer. Because Renut skips D3D9 occlusion queries on Switch,
// the guest occlusion slot stays at 0.0f visible samples and falsely flags
// targets ~80 m ahead behind traffic/poles/road crests as occluded, triggering
// the "DON'T LOSE YOUR TARGET" countdown during chases.
//
// Method 2 replaces _async_is_target_occluded on Switch with a 5-point camera
// bounding-silhouette async Havok raycast batch (layer 18 = camera occlusion)
// from the active camera eye to the target's compact hull, ignoring traffic/
// pole false positives while still occluding cleanly behind solid buildings,
// bridges, terrain crests, and walls.
#pragma once

#if defined(__SWITCH__)

#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/ppc.h>
#include <rex/ppc/context.h>

#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <mutex>

REX_EXTERN(__imp__sub_82716A80);  // SSInvokedMethod::GetActorArg(scope, idx1)
REX_EXTERN(__imp__sub_822233F8);  // SimObject::GetWorldPos(simObj, outVec3)
REX_EXTERN(__imp__sub_822394C8);  // PhysicsWorld::QueueAsyncRaycast
REX_EXTERN(__imp__sub_825DC328);  // RaycastHit::IsClearOrTarget
REX_EXTERN(__imp__sub_8227FA18);  // EngineAlloc(size, tagPtr, align)
REX_EXTERN(__imp__sub_8271F498);  // CameraRaycastCallback original

namespace sd::chase_occ {

constexpr uint32_t kCameraGlobalPtrVa = 0x82FEFE30u;
constexpr uint32_t kPhysicsWorldPtrVa = 0x82FE8B8Cu;
constexpr uint32_t kAllocTagStrVa = 0x8207A644u;
constexpr uint32_t kCameraCallbackVa = 0x8271F498u;
constexpr uint32_t kCameraRaycastLayer = 18u;
constexpr uint32_t kMaxWaitTicks = 20u;
constexpr uint32_t kMaxAgeToReclaim = 32u;

constexpr uint32_t kMaxBatches = 64u;
constexpr uint32_t kRaysPerBatch = 5u;
constexpr uint32_t kTotalRays = kMaxBatches * kRaysPerBatch;
constexpr uint32_t kRaySlotStride = 16u;
constexpr uint32_t kRayPoolBytes = kTotalRays * kRaySlotStride;
constexpr uint32_t kBatchScratchStride = 48u;  // start[16] + end[16] + pos[16]
constexpr uint32_t kAllocTotalBytes =
    kRayPoolBytes + kMaxBatches * kBatchScratchStride;

struct Vec3 {
  float x;
  float y;
  float z;
};

struct RayMeta {
  uint32_t generation = 0;
  bool finished = false;
};

struct OccBatch {
  std::mutex mutex;
  uint32_t generation = 0;
  uint32_t p_scope = 0;
  uint32_t target_va = 0;
  uint32_t expected = 0;
  uint32_t done = 0;
  uint32_t age = 0;
  bool active = false;
  bool any_clear = false;
};

inline std::mutex g_alloc_mutex;
inline std::atomic<uint32_t> g_ray_pool_va{0};
inline uint32_t g_next_gen = 1;
inline std::array<OccBatch, kMaxBatches> g_batches{};
inline std::array<RayMeta, kTotalRays> g_ray_meta{};

[[gnu::always_inline]] inline uint32_t LoadBeU32(const uint8_t *base,
                                                 uint32_t va) {
  uint32_t raw;
  std::memcpy(&raw, base + uintptr_t(va), sizeof(raw));
  return __builtin_bswap32(raw);
}

[[gnu::always_inline]] inline float LoadBeF32(const uint8_t *base,
                                              uint32_t va) {
  const uint32_t bits = LoadBeU32(base, va);
  float v;
  std::memcpy(&v, &bits, sizeof(v));
  return v;
}

[[gnu::always_inline]] inline void StoreBeU32(uint8_t *base, uint32_t va,
                                              uint32_t val) {
  const uint32_t raw = __builtin_bswap32(val);
  std::memcpy(base + uintptr_t(va), &raw, sizeof(raw));
}

[[gnu::always_inline]] inline void StoreBeF32(uint8_t *base, uint32_t va,
                                              float val) {
  uint32_t bits;
  std::memcpy(&bits, &val, sizeof(bits));
  StoreBeU32(base, va, bits);
}

inline void StoreVec3Be(uint8_t *base, uint32_t va, const Vec3 &v) {
  StoreBeF32(base, va + 0u, v.x);
  StoreBeF32(base, va + 4u, v.y);
  StoreBeF32(base, va + 8u, v.z);
  StoreBeF32(base, va + 12u, 0.0f);
}

inline bool IsFiniteVec3(const Vec3 &v) {
  return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

inline void CompleteAsyncBool(PPCContext &ctx, uint8_t *base, uint32_t p_scope,
                              bool visible) {
  if (p_scope >= 0x10000u) {
    const uint32_t arg_list = LoadBeU32(base, p_scope + 52u);
    if (arg_list >= 0x10000u) {
      const uint32_t ret_holder = LoadBeU32(base, arg_list + 0u);
      if (ret_holder >= 0x10000u) {
        const uint32_t ret_inst = LoadBeU32(base, ret_holder + 4u);
        if (ret_inst >= 0x10000u) {
          StoreBeU32(base, ret_inst + 20u, visible ? 1u : 0u);
        }
      }
    }
  }
  ctx.r3.u64 = 1u;
}

inline uint32_t EnsureRayPoolVa(PPCContext &ctx, uint8_t *base) {
  uint32_t pool_va = g_ray_pool_va.load(std::memory_order_acquire);
  if (pool_va != 0u) {
    return pool_va;
  }
  rex::CallFrame f(ctx);
  f.ctx.r3.u64 = kAllocTotalBytes;
  f.ctx.r4.u64 = kAllocTagStrVa;
  f.ctx.r5.u64 = 16u;
  __imp__sub_8227FA18(f.ctx, base);
  pool_va = f.ctx.r3.u32;
  if (pool_va != 0u) {
    std::memset(base + uintptr_t(pool_va), 0, kAllocTotalBytes);
    g_ray_pool_va.store(pool_va, std::memory_order_release);
    REXLOG_INFO(
        "[sd-chase] Switch Method 2 multi-ray camera occlusion enabled "
        "(layer {}, {} pts, pool=0x{:08X})",
        kCameraRaycastLayer, kRaysPerBatch, pool_va);
  }
  return pool_va;
}

inline uint32_t CallGetActorArg(PPCContext &ctx, uint8_t *base,
                                uint32_t p_scope) {
  rex::CallFrame f(ctx);
  f.ctx.r3.u64 = p_scope;
  f.ctx.r4.u64 = 1u;
  __imp__sub_82716A80(f.ctx, base);
  return f.ctx.r3.u32;
}

inline bool CallGetWorldPos(PPCContext &ctx, uint8_t *base, uint32_t sim_obj_va,
                            uint32_t out_vec_va, Vec3 &out_pos) {
  StoreVec3Be(base, out_vec_va, Vec3{0.0f, 0.0f, 0.0f});
  rex::CallFrame f(ctx);
  f.ctx.r3.u64 = sim_obj_va;
  f.ctx.r4.u64 = out_vec_va;
  __imp__sub_822233F8(f.ctx, base);
  if ((f.ctx.r3.u32 & 0xFFu) == 0u) {
    return false;
  }
  out_pos.x = LoadBeF32(base, out_vec_va + 0u);
  out_pos.y = LoadBeF32(base, out_vec_va + 4u);
  out_pos.z = LoadBeF32(base, out_vec_va + 8u);
  return IsFiniteVec3(out_pos);
}

inline bool CallQueueCameraRay(PPCContext &ctx, uint8_t *base,
                               uint32_t world_va, uint32_t start_va,
                               uint32_t end_va, uint32_t ud_va) {
  rex::CallFrame f(ctx);
  f.ctx.r3.u64 = world_va;
  f.ctx.r4.u64 = start_va;
  f.ctx.r5.u64 = end_va;
  f.ctx.r6.u64 = kCameraRaycastLayer;
  f.ctx.r7.u64 = kCameraCallbackVa;
  f.ctx.r8.u64 = 0u;
  f.ctx.r9.u64 = ud_va;
  __imp__sub_822394C8(f.ctx, base);
  return (f.ctx.r3.u32 & 0xFFu) != 0u;
}

inline int32_t FindOrClaimBatchLocked(uint32_t p_scope) {
  int32_t reuse_idx = -1;
  int32_t stale_idx = -1;
  uint32_t worst_age = 0;
  for (uint32_t i = 0; i < kMaxBatches; ++i) {
    if (g_batches[i].p_scope == p_scope && g_batches[i].active) {
      reuse_idx = int32_t(i);
      break;
    }
    if (!g_batches[i].active) {
      if (reuse_idx < 0) {
        reuse_idx = int32_t(i);
      }
    } else if (g_batches[i].age >= worst_age) {
      worst_age = g_batches[i].age;
      stale_idx = int32_t(i);
    }
  }
  if (reuse_idx >= 0) {
    return reuse_idx;
  }
  if (stale_idx >= 0 && worst_age >= kMaxAgeToReclaim) {
    return stale_idx;
  }
  return -1;
}

inline void ReleaseBatch(OccBatch &batch) {
  std::lock_guard<std::mutex> lock(batch.mutex);
  batch.active = false;
  batch.p_scope = 0;
  batch.target_va = 0;
  batch.expected = 0;
  batch.done = 0;
  batch.any_clear = false;
  batch.generation = 0;
}

inline void HandleRaycastCallback(PPCContext &ctx, uint8_t *base,
                                  uint32_t pool_va) {
  const uint32_t hit_info_va = ctx.r3.u32;
  const uint32_t ud_va = ctx.r5.u32;
  const uint32_t ray_idx = (ud_va - pool_va) / kRaySlotStride;
  if (ray_idx >= kTotalRays) {
    return;
  }
  const uint32_t batch_idx = ray_idx / kRaysPerBatch;
  OccBatch &batch = g_batches[batch_idx];

  uint32_t ray_gen = 0;
  uint32_t target_va = 0;
  {
    std::lock_guard<std::mutex> lock(batch.mutex);
    RayMeta &rm = g_ray_meta[ray_idx];
    if (!batch.active || rm.finished || rm.generation == 0u ||
        rm.generation != batch.generation || batch.target_va == 0u) {
      return;
    }
    ray_gen = rm.generation;
    target_va = batch.target_va;
  }

  // Test hit against target actor/vehicle outside batch lock.
  // ud_va + 0..3 is dedicated big-endian scratch for outHitActor.
  bool clear = true;
  if (hit_info_va >= 0x10000u) {
    rex::CallFrame f(ctx);
    f.ctx.r3.u64 = hit_info_va;
    f.ctx.r4.u64 = target_va;
    f.ctx.r5.u64 = ud_va;
    __imp__sub_825DC328(f.ctx, base);
    clear = (f.ctx.r3.u32 & 0xFFu) != 0u;
  }

  std::lock_guard<std::mutex> lock(batch.mutex);
  RayMeta &rm = g_ray_meta[ray_idx];
  if (!batch.active || rm.finished || rm.generation != ray_gen ||
      batch.generation != ray_gen) {
    return;
  }
  rm.finished = true;
  if (clear) {
    batch.any_clear = true;
  }
  ++batch.done;
}

inline void HandleAsyncIsTargetOccluded(PPCContext &ctx, uint8_t *base) {
  const uint32_t p_scope = ctx.r3.u32;
  if (p_scope < 0x10000u) {
    CompleteAsyncBool(ctx, base, p_scope, true);
    return;
  }

  const uint32_t tick = LoadBeU32(base, p_scope + 56u);
  if (tick == 0u) {
    const uint32_t target_va = CallGetActorArg(ctx, base, p_scope);
    if (target_va < 0x10000u) {
      CompleteAsyncBool(ctx, base, p_scope, true);
      return;
    }

    const uint32_t cam_va = LoadBeU32(base, kCameraGlobalPtrVa);
    const uint32_t world_va = LoadBeU32(base, kPhysicsWorldPtrVa);
    if (cam_va < 0x10000u || world_va < 0x10000u) {
      CompleteAsyncBool(ctx, base, p_scope, true);
      return;
    }

    const Vec3 cam{
        LoadBeF32(base, cam_va + 160u),
        LoadBeF32(base, cam_va + 164u),
        LoadBeF32(base, cam_va + 168u),
    };
    if (!IsFiniteVec3(cam)) {
      CompleteAsyncBool(ctx, base, p_scope, true);
      return;
    }

    std::lock_guard<std::mutex> alloc_lock(g_alloc_mutex);
    const uint32_t pool_va = EnsureRayPoolVa(ctx, base);
    if (pool_va == 0u) {
      CompleteAsyncBool(ctx, base, p_scope, true);
      return;
    }

    const int32_t batch_idx = FindOrClaimBatchLocked(p_scope);
    if (batch_idx < 0) {
      CompleteAsyncBool(ctx, base, p_scope, true);
      return;
    }

    const uint32_t scratch_base =
        pool_va + kRayPoolBytes + uint32_t(batch_idx) * kBatchScratchStride;
    const uint32_t start_va = scratch_base + 0u;
    const uint32_t end_va = scratch_base + 16u;
    const uint32_t pos_va = scratch_base + 32u;

    Vec3 target{};
    if (!CallGetWorldPos(ctx, base, target_va, pos_va, target)) {
      CompleteAsyncBool(ctx, base, p_scope, true);
      return;
    }

    const float dx = target.x - cam.x;
    const float dy = target.y - cam.y;
    const float dz = target.z - cam.z;
    const float dist_sq = dx * dx + dy * dy + dz * dz;
    if (!std::isfinite(dist_sq) || dist_sq < 9.0f) {
      CompleteAsyncBool(ctx, base, p_scope, true);
      return;
    }

    const float horiz_sq = dx * dx + dy * dy;
    float right_x = 1.0f;
    float right_y = 0.0f;
    if (horiz_sq > 0.01f) {
      const float inv = 1.0f / std::sqrt(horiz_sq);
      right_x = -dy * inv;
      right_y = dx * inv;
    }

    constexpr float kSideHalfWidth = 0.45f;
    const std::array<Vec3, kRaysPerBatch> sample_pts{{
        {target.x, target.y, target.z + 0.65f},
        {target.x, target.y, target.z + 1.25f},
        {target.x, target.y, target.z + 1.65f},
        {target.x - right_x * kSideHalfWidth,
         target.y - right_y * kSideHalfWidth, target.z + 0.90f},
        {target.x + right_x * kSideHalfWidth,
         target.y + right_y * kSideHalfWidth, target.z + 0.90f},
    }};

    uint32_t gen = ++g_next_gen;
    if (gen == 0u) {
      gen = ++g_next_gen;
    }

    OccBatch &batch = g_batches[uint32_t(batch_idx)];
    const uint32_t ray_base = uint32_t(batch_idx) * kRaysPerBatch;
    {
      std::lock_guard<std::mutex> lock(batch.mutex);
      batch.generation = gen;
      batch.p_scope = p_scope;
      batch.target_va = target_va;
      batch.expected = kRaysPerBatch;
      batch.done = 0;
      batch.age = 0;
      batch.any_clear = false;
      batch.active = true;
      for (uint32_t i = 0; i < kRaysPerBatch; ++i) {
        g_ray_meta[ray_base + i] = RayMeta{gen, false};
      }
    }

    StoreVec3Be(base, start_va, cam);
    uint32_t queued = 0;
    for (uint32_t i = 0; i < kRaysPerBatch; ++i) {
      StoreVec3Be(base, end_va, sample_pts[i]);
      const uint32_t ud_va = pool_va + (ray_base + i) * kRaySlotStride;
      if (CallQueueCameraRay(ctx, base, world_va, start_va, end_va, ud_va)) {
        ++queued;
      } else {
        std::lock_guard<std::mutex> lock(batch.mutex);
        g_ray_meta[ray_base + i].finished = true;
      }
    }

    if (queued == 0u) {
      ReleaseBatch(batch);
      CompleteAsyncBool(ctx, base, p_scope, true);
      return;
    }

    bool ready_now = false;
    bool visible_now = false;
    {
      std::lock_guard<std::mutex> lock(batch.mutex);
      batch.expected = queued;
      if (batch.any_clear || batch.done >= queued) {
        ready_now = true;
        visible_now = batch.any_clear;
      }
    }
    if (ready_now) {
      ReleaseBatch(batch);
      CompleteAsyncBool(ctx, base, p_scope, visible_now);
      return;
    }
    ctx.r3.u64 = 0u;  // async pending: Skookum polls again next frame
    return;
  }

  // Subsequent ticks: check batch completion or timeout.
  std::lock_guard<std::mutex> alloc_lock(g_alloc_mutex);
  int32_t found = -1;
  for (uint32_t i = 0; i < kMaxBatches; ++i) {
    if (g_batches[i].active && g_batches[i].p_scope == p_scope) {
      found = int32_t(i);
      break;
    }
  }
  if (found < 0) {
    CompleteAsyncBool(ctx, base, p_scope, true);
    return;
  }

  OccBatch &batch = g_batches[uint32_t(found)];
  bool ready = false;
  bool visible = true;
  {
    std::lock_guard<std::mutex> lock(batch.mutex);
    ++batch.age;
    if (batch.any_clear) {
      ready = true;
      visible = true;
    } else if (batch.done >= batch.expected) {
      ready = true;
      visible = false;
    } else if (tick > kMaxWaitTicks) {
      ready = true;
      visible = true;
    }
  }
  if (ready) {
    ReleaseBatch(batch);
    CompleteAsyncBool(ctx, base, p_scope, visible);
    return;
  }
  ctx.r3.u64 = 0u;
}

}  // namespace sd::chase_occ

REX_HOOK_RAW(sub_8271F498) {
  const uint32_t pool_va =
      sd::chase_occ::g_ray_pool_va.load(std::memory_order_acquire);
  if (pool_va != 0u && ctx.r5.u32 >= pool_va &&
      ctx.r5.u32 < pool_va + sd::chase_occ::kRayPoolBytes) {
    sd::chase_occ::HandleRaycastCallback(ctx, base, pool_va);
    return;
  }
  __imp__sub_8271F498(ctx, base);
}

REX_HOOK_RAW(sub_82726F48) {
  sd::chase_occ::HandleAsyncIsTargetOccluded(ctx, base);
}

#endif  // defined(__SWITCH__)
