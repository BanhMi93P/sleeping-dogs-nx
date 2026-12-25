// LSFG frame generation runtime for ReXGlue / reNut + plume_deko3d.
// Based on blacklight_reswitch / renut_nx_ultimate_base (GPL-3.0-or-later).
#pragma once

#if defined(RENUT_LSFG)

#include <cstdint>
#include <string>

#include <deko3d.h>

namespace plume {
struct Deko3DSwapChain;
}  // namespace plume

namespace renut::gpu::lsfg_present {

struct FrameImages {
  const DkImage *history[2] = {nullptr, nullptr};
  int drawn = -1;  // 0 or 1 when `real` is already in history[drawn]
  int kept = -1;   // 2 or 3 when `real` is one of Renut's two kept targets
};

uint32_t Planned(bool vsync, uint32_t swap_images);
bool Active();
void Drain();

bool HistoryTargets(uint32_t width, uint32_t height, DkImageFormat swap_format);
bool DrawIntoHistoryNow();
bool DrawIntoSlotNow();
void BeforeDraw(uint32_t index);

void SubmitFrame(plume::Deko3DSwapChain *swap, const DkImage &real, const FrameImages &images);

void KickPrepareIfNeeded();
std::string StatusText();
bool IsGenerating();
double ShownFps();
double RealFps();

}  // namespace renut::gpu::lsfg_present

#endif  // RENUT_LSFG
