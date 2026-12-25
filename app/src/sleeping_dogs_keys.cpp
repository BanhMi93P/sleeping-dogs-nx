// Sleeping_Dogs-nx: shared runtime CVars/globals referenced by banjo_enhancements.cpp, device.cpp, and game_menu.cpp
// without pulling in Katamari/N&B game-specific hook files.

#include <rex/cvar.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <thread>

#include "profiler/profiler.h"
#include "renut_engine/display_sync.h"

REXCVAR_DEFINE_BOOL(banjo_native_reverb, false, "SleepingDogs/Not built", "Unused XAudio reverb key")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(banjo_native_reverb_verify, false, "SleepingDogs/Not built", "Unused verify key")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(banjo_native_xaudio_src, false, "SleepingDogs/Not built", "Unused XAudio SRC key")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(banjo_native_xaudio_src_verify, false, "SleepingDogs/Not built", "Unused verify key")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

REXCVAR_DEFINE_STRING(profile, "default", "SleepingDogs",
                      "Fault-isolation profile: \"default\" or \"safe\".");

REXCVAR_DEFINE_BOOL(disable_msaa, false, "SleepingDogs/Graphics",
                    "Legacy N&B key (not read here; msaa_level sets 1/2/4)");

REXCVAR_DEFINE_STRING(frame_cap, "Off", "SleepingDogs/Performance",
                      "Frame rate cap: Off (uncapped) or a number of frames per second (e.g. 30, 40, 45, 60)")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

static std::atomic<int> g_frame_cap_live{-1};
std::atomic<int> g_renut_lsfg_hold_fps{0};
void BlurSetFrameCapLive(int fps) { g_frame_cap_live.store(fps < 0 ? 0 : fps, std::memory_order_relaxed); }
int BlurFrameCapNow() {
  const int live = g_frame_cap_live.load(std::memory_order_relaxed);
  if (live >= 0)
    return live;
  const std::string &v = REXCVAR_GET(frame_cap);
  return v.empty() || v == "Off" ? 0 : std::atoi(v.c_str());
}

void renutFrameLimit() {
  using clock = std::chrono::steady_clock;
  static const int configured = [] {
    const std::string &v = REXCVAR_GET(frame_cap);
    return v.empty() || v == "Off" ? 0 : std::atoi(v.c_str());
  }();
  const int live = g_frame_cap_live.load(std::memory_order_relaxed);
  int fps = live >= 0 ? live : configured;
  if (const int held = g_renut_lsfg_hold_fps.load(std::memory_order_relaxed);
      held > 0 && (fps <= 0 || fps > held)) {
    fps = held;
  }
  if (fps <= 0) {
    static const bool pacing = banjo::display_sync::FramePacingOn();
    if (pacing)
      banjo::display_sync::WaitForFrameStart();
    return;
  }
  static const bool drain = banjo::display_sync::QueueDrainOn();
  const bool hold = drain && banjo::display_sync::TakeHold();
  constexpr uint64_t kRefreshNs = 16'666'667ull;
  banjo::display_sync::Start();
  static clock::time_point next = clock::now();
  static uint64_t previous_release = 0;
  const clock::time_point wait_start = clock::now();
  clock::time_point now = wait_start;
  const auto frame = std::chrono::duration_cast<clock::duration>(std::chrono::duration<double>(1.0 / fps));
  constexpr auto kTail = std::chrono::microseconds(400);
  const auto wait_until = [&](clock::time_point target) {
    for (;;) {
      now = clock::now();
      if (now >= target)
        break;
      if (target - now > kTail)
        std::this_thread::sleep_for(target - now - kTail);
      else
        std::this_thread::yield();
    }
  };
  bool anchored = false;
  uint64_t release = banjo::display_sync::NextRelease(
      uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(now.time_since_epoch()).count()), previous_release,
      uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(frame).count()), &anchored);
  if (release && hold)
    release += kRefreshNs;
  if (release) {
    previous_release = release;
    next = clock::time_point(std::chrono::duration_cast<clock::duration>(std::chrono::nanoseconds(release)));
    wait_until(next);
    banjo::display_sync::NoteRelease(release, anchored);
  } else {
    previous_release = 0;
    next += frame;
    if (next <= now)
      next = now;
    else
      wait_until(next);
  }
  banjo::profiler::RecordLimiterWait(std::chrono::duration<double, std::milli>(clock::now() - wait_start).count());
}

REXCVAR_DEFINE_BOOL(banjo_d3d_api_clear, false, "SleepingDogs/Not built", "Unused PM4 clear key")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(banjo_d3d_api_resolve, false, "SleepingDogs/Not built", "Unused PM4 resolve key")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(banjo_d3d_native_draw_indexed, false, "SleepingDogs/Not built", "Unused PM4 DrawIndexed key")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(banjo_d3d_native_draw_vertices, false, "SleepingDogs/Not built", "Unused PM4 DrawVertices key")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

std::atomic<uint64_t> g_banjo_game_frames{0};

void RenutSaveConfig() {}
