// Sleeping_Dogs-nx (TU1 0.0.1.12): Live graphics, shadow
// resolution/distance/cascades, FOV, draw distance, pedestrian/traffic density,
// post-FX toggles, and + / - menu rows. ALL options default to 100%
// pixel-identical stock Xbox 360 output.

#include "game_menu.h"

#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/ppc.h>
#include <rex/ppc/context.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include "sleeping_dogs_chase_occlusion.h"

// ---- Guest-tunable CVars (default = 100% stock Xbox 360)
// ---------------------------------------------------------

REXCVAR_DEFINE_INT32(
    sd_shadow_cascades, 3, "SleepingDogs/Graphics",
    "Maximum sun shadow cascades: 0 (Off), 1, 2, or 3 (Stock Xbox 360).")
    .range(0, 3);

REXCVAR_DEFINE_INT32(sd_shadow_distance, 100, "SleepingDogs/Graphics",
                     "Sun shadow cascade range multiplier in percent (25..150, "
                     "100 = Stock Xbox 360).")
    .range(25, 150);

REXCVAR_DEFINE_INT32(sd_fov_offset, 0, "SleepingDogs/Graphics",
                     "Gameplay FOV offset in degrees (-15..30, 0 = Stock Xbox "
                     "360). Cutscenes & sniper zoom untouched.")
    .range(-15, 30);

REXCVAR_DEFINE_INT32(sd_draw_distance, 100, "SleepingDogs/Graphics",
                     "Far clip & world section visibility distance multiplier "
                     "in percent (35..150, 100 = Stock).")
    .range(35, 150);

REXCVAR_DEFINE_INT32(
    sd_ped_density, 100, "SleepingDogs/Graphics",
    "Pedestrian density multiplier in percent (0..125, 100 = Stock).")
    .range(0, 125);

REXCVAR_DEFINE_INT32(
    sd_traffic_density, 100, "SleepingDogs/Graphics",
    "Traffic vehicle density multiplier in percent (0..100, 100 = Stock).")
    .range(0, 100);

REXCVAR_DEFINE_BOOL(sd_ssao, true, "SleepingDogs/Graphics",
                    "Ambient occlusion pass (SSAO).");
REXCVAR_DEFINE_BOOL(sd_sky_occlusion, true, "SleepingDogs/Graphics",
                    "Sky occlusion pass.");
REXCVAR_DEFINE_BOOL(sd_planar_reflections, true, "SleepingDogs/Graphics",
                    "Water & wet-road planar reflections.");
REXCVAR_DEFINE_BOOL(sd_envmap_updates, true, "SleepingDogs/Graphics",
                    "Real-time dynamic cubemap environment map updates.");
REXCVAR_DEFINE_BOOL(sd_light_shafts, true, "SleepingDogs/Graphics",
                    "Directional & spotlight light shafts (god rays).");
REXCVAR_DEFINE_BOOL(sd_motion_blur, true, "SleepingDogs/Graphics",
                    "Camera/object motion blur post-process.");
REXCVAR_DEFINE_BOOL(sd_dof, true, "SleepingDogs/Graphics",
                    "Depth of field blur post-process.");
REXCVAR_DEFINE_BOOL(sd_builtin_fxaa, true, "SleepingDogs/Graphics",
                    "Game built-in FXAA 3.11 post-process anti-aliasing.");
REXCVAR_DEFINE_BOOL(sd_audio_stereo, true, "SleepingDogs/Audio",
                    "Force Wwise 2.0 stereo output instead of 5.1 surround to "
                    "save CPU (* restart required).")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

namespace {

// Portable big-endian guest memory helpers (safe on both MSVC x64 and GCC
// AArch64).
inline uint32_t ByteSwap32(uint32_t v) {
  return ((v & 0x000000FFu) << 24) | ((v & 0x0000FF00u) << 8) |
         ((v & 0x00FF0000u) >> 8) | ((v & 0xFF000000u) >> 24);
}

inline uint32_t LoadBeU32(const uint8_t *base, uint32_t va) {
  uint32_t raw = 0;
  std::memcpy(&raw, base + va, sizeof(raw));
  return ByteSwap32(raw);
}

inline void StoreBeU32(uint8_t *base, uint32_t va, uint32_t val) {
  const uint32_t raw = ByteSwap32(val);
  std::memcpy(base + va, &raw, sizeof(raw));
}

inline void StoreBeF32(uint8_t *base, uint32_t va, float val) {
  uint32_t bits = 0;
  std::memcpy(&bits, &val, sizeof(bits));
  StoreBeU32(base, va, bits);
}

inline uint8_t LoadU8(const uint8_t *base, uint32_t va) { return base[va]; }
inline void StoreU8(uint8_t *base, uint32_t va, uint8_t val) { base[va] = val; }

// Verified TU1 0.0.1.12 guest virtual addresses.
constexpr uint32_t kVaRenderContextPtr = 0x82FDF378u;
constexpr uint32_t kOffRenderCtxSsaoEnable = 0xEDu;
constexpr uint32_t kOffRenderCtxSsaoWeight = 0xF0u;
constexpr uint32_t kOffRenderCtxBuiltinAA = 0x114u;

constexpr uint32_t kVaShadowCascadeDist0 = 0x82FACA54u; // 8.0f
constexpr uint32_t kVaShadowCascadeDist1 = 0x82FACA58u; // 24.0f
constexpr uint32_t kVaShadowCascadeDist2 = 0x82FACA5Cu; // 80.0f
constexpr uint32_t kVaFarClipPlane = 0x82FAC8E8u;       // 4200.0f
constexpr uint32_t kVaSectionVisDist0 = 0x82FAE478u;    // 65.0f
constexpr uint32_t kVaSectionVisDist1 = 0x82FAE47Cu;    // 7.0f
constexpr uint32_t kVaSectionVisDist2 = 0x82FAE480u;    // 25.0f
constexpr uint32_t kVaPedDensityMult = 0x82FA5D04u;     // 1.0f
constexpr uint32_t kVaMaxTrafficCarsEff =
    0x83086B68u;                                   // 22 (0 before traffic init)
constexpr uint32_t kVaMaxParkedCars = 0x83086B10u; // 15
constexpr uint32_t kVaSkyOcclusionEnable = 0x82FAC8F7u; // u8 1
constexpr uint32_t kVaPlanarReflEnable = 0x82FAC8F5u;   // u8 1
constexpr uint32_t kVaRippleEnable =
    0x82FAC9BCu; // BE u32 1 (lwz in sub_82219038)
constexpr uint32_t kVaEnvMapUpdateEnable = 0x82FAC94Au; // u8 1
constexpr uint32_t kVaEnvMapMgrPtr =
    0x83052C7Cu; // RenderStageEnvMap* (+0 = u8 mEnable)

inline bool IsValidGuestHeapPtr(uint32_t va) {
  return va >= 0x00010000u && va < 0xE0000000u;
}

void SyncSleepingDogsGraphicsGlobals(uint8_t *base) {
  if (!base)
    return;

  const int shadow_dist_pct =
      std::clamp(int(REXCVAR_GET(sd_shadow_distance)), 25, 150);
  const int draw_dist_pct =
      std::clamp(int(REXCVAR_GET(sd_draw_distance)), 35, 150);
  const int ped_pct = std::clamp(int(REXCVAR_GET(sd_ped_density)), 0, 125);
  const int traffic_pct =
      std::clamp(int(REXCVAR_GET(sd_traffic_density)), 0, 100);
  const bool ssao = REXCVAR_GET(sd_ssao);
  const bool sky_occ = REXCVAR_GET(sd_sky_occlusion);
  const bool planar = REXCVAR_GET(sd_planar_reflections);
  const bool envmap = REXCVAR_GET(sd_envmap_updates);
  const bool fxaa = REXCVAR_GET(sd_builtin_fxaa);

  const bool all_stock = shadow_dist_pct == 100 && draw_dist_pct == 100 &&
                         ped_pct == 100 && traffic_pct == 100 && ssao &&
                         sky_occ && planar && envmap && fxaa;

  static bool s_touched = false;
  if (!s_touched && all_stock)
    return; // Zero guest writes when everything is at stock defaults.

  const float s_scale = float(shadow_dist_pct) / 100.0f;
  StoreBeF32(base, kVaShadowCascadeDist0, 8.0f * s_scale);
  StoreBeF32(base, kVaShadowCascadeDist1, 24.0f * s_scale);
  StoreBeF32(base, kVaShadowCascadeDist2, 80.0f * s_scale);

  const float d_scale = float(draw_dist_pct) / 100.0f;
  StoreBeF32(base, kVaFarClipPlane, 4200.0f * d_scale);
  StoreBeF32(base, kVaSectionVisDist0, 65.0f * d_scale);
  StoreBeF32(base, kVaSectionVisDist1, 7.0f * d_scale);
  StoreBeF32(base, kVaSectionVisDist2, 25.0f * d_scale);

  StoreBeF32(base, kVaPedDensityMult, float(ped_pct) / 100.0f);

  const float t_scale = float(traffic_pct) / 100.0f;
  static bool s_traffic_seen_nonzero = false;
  const uint32_t cur_eff = LoadBeU32(base, kVaMaxTrafficCarsEff);
  if (cur_eff != 0u)
    s_traffic_seen_nonzero = true;
  if (s_traffic_seen_nonzero) {
    const uint32_t max_cars =
        std::clamp<uint32_t>(uint32_t(std::lround(22.0f * t_scale)), 0u, 22u);
    StoreBeU32(base, kVaMaxTrafficCarsEff, max_cars);
  }
  const uint32_t max_parked =
      std::clamp<uint32_t>(uint32_t(std::lround(15.0f * t_scale)), 0u, 15u);
  StoreBeU32(base, kVaMaxParkedCars, max_parked);

  StoreU8(base, kVaSkyOcclusionEnable, sky_occ ? 1u : 0u);
  StoreU8(base, kVaPlanarReflEnable, planar ? 1u : 0u);
  StoreBeU32(base, kVaRippleEnable, planar ? 1u : 0u);
  StoreU8(base, kVaEnvMapUpdateEnable, 1u);

  const uint32_t envmap_mgr = LoadBeU32(base, kVaEnvMapMgrPtr);
  if (IsValidGuestHeapPtr(envmap_mgr)) {
    static uint32_t s_last_envmap_mgr = 0;
    static uint32_t s_envmap_ticks = 0;
    if (envmap_mgr != s_last_envmap_mgr) {
      s_last_envmap_mgr = envmap_mgr;
      s_envmap_ticks = 0;
    }
    if (envmap) {
      StoreU8(base, envmap_mgr + 0u, 1u);
    } else {
      // SyncSleepingDogsGraphicsGlobals runs ~2x/frame (shadow cascades + DOF
      // copy): allow 16 ticks (~8 frames) initial bake so all 6 faces +
      // EnvToSphericalMap populate, then 4 ticks (~2 frames) every 240 ticks
      // (~120 frames) for time-of-day/weather changes.
      const uint32_t t = s_envmap_ticks++;
      const uint8_t enable = (t < 16u || (t % 240u) < 4u) ? 1u : 0u;
      StoreU8(base, envmap_mgr + 0u, enable);
    }
  }

  const uint32_t rctx = LoadBeU32(base, kVaRenderContextPtr);
  if (IsValidGuestHeapPtr(rctx)) {
    StoreU8(base, rctx + kOffRenderCtxSsaoEnable, ssao ? 1u : 0u);
    StoreBeF32(base, rctx + kOffRenderCtxSsaoWeight, ssao ? 1.0f : 0.0f);
    StoreBeU32(base, rctx + kOffRenderCtxBuiltinAA, fxaa ? 1u : 0u);
  }

  s_touched = !all_stock;
}

inline double ApplyFovOffsetRad(double stock_rad) {
  const int off = std::clamp(int(REXCVAR_GET(sd_fov_offset)), -15, 30);
  if (off == 0)
    return stock_rad;
  constexpr double kRadToDeg = 57.29577951308232;
  constexpr double kDegToRad = 0.017453292519943295;
  const double deg = stock_rad * kRadToDeg;
  if (deg < 42.0)
    return stock_rad; // Preserve sniper / fine-aim zoom.
  return std::clamp(deg + double(off), 35.0, 110.0) * kDegToRad;
}

} // namespace

// ---- Guest Hooks (REX_HOOK_RAW)
// ----------------------------------------------------------------------------------

// 1. Sun shadow cascades count
REX_EXTERN(__imp__sub_822E1168);
REX_HOOK_RAW(sub_822E1168) {
  SyncSleepingDogsGraphicsGlobals(base);
  __imp__sub_822E1168(ctx, base);
  const int cap = std::clamp(int(REXCVAR_GET(sd_shadow_cascades)), 0, 3);
  if (cap < 3 && ctx.r3.u64 > uint64_t(cap))
    ctx.r3.u64 = uint64_t(cap);
}

// 2. On-foot FollowCameraComponent::GetFov (preserves cutscenes & zoom)
REX_EXTERN(__imp__sub_822D3458);
REX_HOOK_RAW(sub_822D3458) {
  __imp__sub_822D3458(ctx, base);
  const int off = REXCVAR_GET(sd_fov_offset);
  if (off == 0)
    return;
  const uint32_t cam = ctx.r3.u32;
  if (IsValidGuestHeapPtr(cam) && LoadBeU32(base, cam + 1212u) == 6u)
    return; // High zoom mode
  ctx.f1.f64 = ApplyFovOffsetRad(ctx.f1.f64);
}

// 3. Driving ChaseCameraComponent::GetFov
REX_EXTERN(__imp__sub_822EF228);
REX_HOOK_RAW(sub_822EF228) {
  __imp__sub_822EF228(ctx, base);
  ctx.f1.f64 = ApplyFovOffsetRad(ctx.f1.f64);
}

// 4. Mission/script traffic density setter (multiplies requested scale by user
// multiplier)
REX_EXTERN(__imp__sub_82853060);
REX_HOOK_RAW(sub_82853060) {
  const int pct = std::clamp(int(REXCVAR_GET(sd_traffic_density)), 0, 100);
  if (pct != 100)
    ctx.f1.f64 *= double(pct) / 100.0;
  __imp__sub_82853060(ctx, base);
}

// 5. Motion blur pass skip
REX_EXTERN(__imp__sub_822C9558);
REX_HOOK_RAW(sub_822C9558) {
  if (!REXCVAR_GET(sd_motion_blur))
    return;
  __imp__sub_822C9558(ctx, base);
}

// 6. Depth of field copy hook (preserves mDofMaterial at +0; only zeroes +20
// nearBlur & +28 farBlur)
REX_EXTERN(__imp__sub_822F7A10);
REX_HOOK_RAW(sub_822F7A10) {
  const uint32_t dst = ctx.r3.u32;
  SyncSleepingDogsGraphicsGlobals(base);
  __imp__sub_822F7A10(ctx, base);
  if (!REXCVAR_GET(sd_dof) && IsValidGuestHeapPtr(dst)) {
    StoreBeF32(base, dst + 20u, 0.0f);
    StoreBeF32(base, dst + 28u, 0.0f);
  }
}

// 7. Directional light shafts skip
REX_EXTERN(__imp__sub_826FA400);
REX_HOOK_RAW(sub_826FA400) {
  if (!REXCVAR_GET(sd_light_shafts))
    return;
  __imp__sub_826FA400(ctx, base);
}

// 8. Spotlight light shafts skip
REX_EXTERN(__imp__sub_822F9480);
REX_HOOK_RAW(sub_822F9480) {
  if (!REXCVAR_GET(sd_light_shafts))
    return;
  __imp__sub_822F9480(ctx, base);
}

// 9. Wwise 2.0 stereo sink override (replaces hardcoded 0x3F / 6ch mask in
// CAkSinkXBox360::Init)
REX_EXTERN(__imp__sub_82AC5FD0);
REX_HOOK_RAW(sub_82AC5FD0) {
  const uint32_t self = ctx.r3.u32;
  __imp__sub_82AC5FD0(ctx, base);
  if (REXCVAR_GET(sd_audio_stereo) && ctx.r3.u32 == 1u &&
      IsValidGuestHeapPtr(self)) {
    StoreBeU32(base, self + 4u, 0x3u);
    StoreBeU32(base, self + 12u, 2u);
    REXLOG_INFO("[sd] Wwise sink forced to 2.0 stereo (mask=0x3, ch=2)");
  }
}

// ---- + / - Settings / Debug Menu Rows
// ----------------------------------------------------------------------------

void RegisterSleepingDogsMenuRows() {
  blur::SetGameMenuRows([](std::vector<blur::GameMenuDialog::Setting> &settings,
                           int /*lang*/, const std::string & /*file*/) {
    using Setting = blur::GameMenuDialog::Setting;
    using Choice = blur::GameMenuDialog::Choice;

    auto on_off = []() -> std::vector<Choice> {
      return {{"On", "true", "true"}, {"Off", "false", "false"}};
    };
    auto pct_choices = [](std::initializer_list<int> vals,
                          int stock = 100) -> std::vector<Choice> {
      std::vector<Choice> c;
      for (int v : vals) {
        std::string raw = std::to_string(v);
        std::string lbl = raw + "%";
        if (v == stock)
          lbl += " (Stock)";
        c.push_back({std::move(lbl), raw, raw});
      }
      return c;
    };
    auto add_row = [&](std::string label, std::string key, bool restart,
                       bool apply_on_close, std::vector<Choice> choices,
                       int def, std::string help, bool always_in_file = false) {
      if (key != "__capture_frame_diag__" && !rex::cvar::GetFlagInfo(key))
        return;
      Setting s;
      s.label = std::move(label);
      s.key = std::move(key);
      s.restart = restart;
      s.apply_on_close = apply_on_close;
      s.always_in_file = always_in_file;
      s.choices = std::move(choices);
      s.default_choice = def;
      s.help = std::move(help);
      settings.push_back(std::move(s));
    };

    // Request 9 HUD / Diagnostics rows: Show FPS -> Show Profiler -> Capture
    // Frame Diag
    add_row("Show FPS", "banjo_show_fps", false, false, on_off(), 1,
            "Show FPS counter and CPU/GPU frame time in the top-left corner.",
            true);
    add_row("Show Profiler", "banjo_show_profiler", false, false, on_off(), 1,
            "Show 2-window ImGui Profiler HUD (frame pacing graph, vblanks, "
            "CPU%, waits, GPU).",
            true);
    add_row("Capture Frame Diag", "__capture_frame_diag__", false, false,
            {{"Press to capture", "", ""}}, 0,
            "Capture a detailed draw-by-draw trace of one frame to "
            "logs/frame_diag_*.log.",
            false);

    // Shadow controls (Env & Char separated, default 100% stock)
#if defined(__SWITCH__)
    add_row("Env Shadow Resolution", "sd_env_shadow_scale", false, false,
            {{"0.25x (Very Low)", "0.25x", "\"0.25x\""},
             {"0.5x (Low)", "0.5x", "\"0.5x\""},
             {"0.67x (Medium)", "0.67x", "\"0.67x\""},
             {"1.0x (Stock)", "1.0x", "\"1.0x\""},
             {"1.33x (High)", "1.33x", "\"1.33x\""}},
            3,
            "Sun cascade shadow map resolution (960x960 at Stock). Lower saves "
            "Switch GPU time.");
    add_row("Char/NPC Shadow Resolution", "sd_char_shadow_scale", false, false,
            {{"0.25x (Very Low)", "0.25x", "\"0.25x\""},
             {"0.5x (Low)", "0.5x", "\"0.5x\""},
             {"0.67x (Medium)", "0.67x", "\"0.67x\""},
             {"1.0x (Stock)", "1.0x", "\"1.0x\""},
             {"1.33x (High)", "1.33x", "\"1.33x\""}},
            3,
            "Character/NPC & spot shadow map resolution (768x768 at Stock). "
            "Lower saves Switch GPU time.");
#else
    add_row("Env Shadow Resolution", "sd_env_shadow_scale", false, true,
            {{"0.5x (Low)", "0.5x", "\"0.5x\""},
             {"0.67x (Medium)", "0.67x", "\"0.67x\""},
             {"1.0x (Stock)", "1.0x", "\"1.0x\""},
             {"1.33x (High)", "1.33x", "\"1.33x\""}},
            2,
            "Sun cascade shadow map resolution (960x960 at Stock). Lower saves "
            "Switch GPU time.");
    add_row("Char/NPC Shadow Resolution", "sd_char_shadow_scale", false, true,
            {{"0.5x (Low)", "0.5x", "\"0.5x\""},
             {"0.67x (Medium)", "0.67x", "\"0.67x\""},
             {"1.0x (Stock)", "1.0x", "\"1.0x\""},
             {"1.33x (High)", "1.33x", "\"1.33x\""}},
            2,
            "Character/NPC & spot shadow map resolution (768x768 at Stock). "
            "Lower saves Switch GPU time.");
#endif
    add_row(
        "Shadow Cascades", "sd_shadow_cascades", false, false,
        {{"Off", "0", "0"},
         {"1", "1", "1"},
         {"2", "2", "2"},
         {"3 (Stock)", "3", "3"}},
        3,
        "Maximum directional sun shadow cascades rendered each frame (Live).");
    add_row("Shadow Distance", "sd_shadow_distance", false, false,
            pct_choices({25, 50, 75, 100, 125, 150}, 100), 3,
            "Directional sun shadow cascade range (Live).");

    // Camera FOV, World Draw Distance & Density
    add_row("Field of View Offset", "sd_fov_offset", false, false,
            {{"-15 deg", "-15", "-15"},
             {"-10 deg", "-10", "-10"},
             {"-5 deg", "-5", "-5"},
             {"0 deg (Stock)", "0", "0"},
             {"+5 deg", "5", "5"},
             {"+10 deg", "10", "10"},
             {"+15 deg", "15", "15"},
             {"+20 deg", "20", "20"},
             {"+25 deg", "25", "25"},
             {"+30 deg", "30", "30"}},
            3,
            "Adjust gameplay FOV (on-foot & driving; cutscenes & sniper zoom "
            "untouched).");
    add_row("Draw Distance", "sd_draw_distance", false, false,
            pct_choices({35, 50, 75, 100, 125, 150}, 100), 3,
            "Far clip plane and world visibility section distance (Live).");
    add_row("Pedestrian Density", "sd_ped_density", false, false,
            pct_choices({0, 25, 50, 75, 100, 125}, 100), 4,
            "Ambient street pedestrian population multiplier (Live).");
    add_row("Traffic Density", "sd_traffic_density", false, false,
            pct_choices({0, 25, 50, 75, 100}, 100), 4,
            "Street traffic & parked vehicle multiplier (Live).");

    // Post-FX & Renderer Toggles
    add_row("SSAO", "sd_ssao", false, false, on_off(), 0,
            "Ambient occlusion pass (Heavy GPU cost on Switch; toggle off for "
            "higher FPS).");
    add_row("Sky Occlusion", "sd_sky_occlusion", false, false, on_off(), 0,
            "Sky occlusion lighting pass (Live).");
    add_row("Planar Reflections", "sd_planar_reflections", false, false,
            on_off(), 0,
            "Water & wet street planar reflections (Significant GPU savings in "
            "harbor/rain when Off).");
    add_row("Realtime EnvMap Updates", "sd_envmap_updates", false, false,
            on_off(), 0,
            "Per-frame dynamic cubemap reflection updates (Live).");
    add_row("Light Shafts", "sd_light_shafts", false, false, on_off(), 0,
            "Directional sun & spotlight god-ray passes (Live).");
    add_row("Motion Blur", "sd_motion_blur", false, false, on_off(), 0,
            "Velocity motion blur post-process pass (Live).");
    add_row("Depth of Field", "sd_dof", false, false, on_off(), 0,
            "Depth of field blur pass (Live).");
    add_row("Built-in FXAA", "sd_builtin_fxaa", false, false, on_off(), 0,
            "Game's native FXAA 3.11 edge smoothing pass (Turn Off if using "
            "Renut SMAA).");
    add_row("Hardware sRGB", "asura_renut_hw_srgb", true, false,
            {{"On", "true", "true"}, {"Off (Stock)", "false", "false"}}, 1,
            "Hardware sRGB linear-to-gamma output (* restart required).");
    add_row("Anisotropy Cap", "banjo_renut_anisotropy_cap", true, false,
            {{"Game (Stock)", "0", "0"},
             {"1x (Off)", "1", "1"},
             {"2x", "2", "2"},
             {"4x", "4", "4"},
             {"8x", "8", "8"}},
            0,
            "Maximum anisotropic filtering ratio per texture sample (* restart "
            "required).");
    add_row("Handheld GPU Boost", "banjo_gpu_boost", true, false, on_off(), 0,
            "Nintendo Switch handheld GPU boost clock (* restart required).");
#if defined(RENUT_LSFG)
    add_row("Frame Generation (LSFG)", "renut_lsfg_mode", false, false,
            {{"Off", "0", "0"},
             {"30 -> 60 (x2)", "1", "1"},
             {"25 -> 50 (x2)", "2", "2"},
             {"20 -> 40 (x2)", "3", "3"}},
            0,
            "LSFG frame generation (needs Lossless.dll & frame_cap Off or >= 40).");
    add_row("LSFG Network", "renut_lsfg_performance", false, false,
            {{"Performance", "true", "true"}, {"Quality", "false", "false"}}, 0,
            "LSFG shader network: Performance is faster and recommended on Switch.");
    add_row("LSFG Flow Scale", "renut_lsfg_flow", false, false,
            {{"1/4 (Fastest)", "4", "4"},
             {"1/2 (Balanced)", "2", "2"},
             {"1/1 (Full)", "1", "1"}},
            0,
            "Optical flow resolution divisor (1/4 recommended for handheld clocks).");
    add_row("LSFG Height (Handheld)", "renut_lsfg_height_handheld", false, false,
            {{"360p", "360", "360"},
             {"480p", "480", "480"},
             {"540p (Rec.)", "540", "540"},
             {"720p", "720", "720"}},
            2,
            "LSFG working height in handheld mode (540p recommended).");
    add_row("LSFG Height (Docked)", "renut_lsfg_height_docked", false, false,
            {{"540p", "540", "540"},
             {"720p (Rec.)", "720", "720"},
             {"900p", "900", "900"},
             {"1080p", "1080", "1080"}},
            1,
            "LSFG working height in docked mode (720p recommended).");
#endif
  });
}
