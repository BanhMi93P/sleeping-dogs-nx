/**
 * @file    gpu/d3d/hooks/state.cpp
 * @brief   N&B's D3D state calls, hooked with the native ports (d3d_native.h).
 *
 * The render and sampler state setters are the ones N&B's state tables name
 * (D3D::InitializeApiState puts them into every device's dispatch table,
 * which the game's inline SetRenderState / SetSamplerState call through).
 * The rest are D3DDevice_Set* and the CDevice internals that write the ring.
 */
#include <cstring>

#include <rex/hook.h>

#include "renut_engine/gpu/banjo_renut_select.h"
#include <rex/types.h>

#include "renut_engine/gpu/d3d/d3d_native.h"
#include "renut_engine/gpu/guest/guest_memory.h"
#include "renut_engine/gpu/banjo_renut_tuning.h"  // blur-nx (2026-11-10, port 76; its key 213): OcclusionQueriesOn
#include "renut_engine/gpu/log.h"
#include "renut_engine/gpu/render/surfaces.h"  // blur-nx (2026-11-10, port 76; its key 215): NoteSurfaceHeader
#include <algorithm>
#include <bit>
#include <chrono>

#include <rex/cvar.h>

// katamari-nx (2026-11-24, the collection screen's columns 2 and 4): the game's viewport and scissor calls as given,
// and what the device holds after each, for a short window.
REXCVAR_DEFINE_INT32(katamari_diag_viewport_log_s, 0, "Katamari/Debug",
                     "Diagnostic: this many seconds after the first SetViewport, log the next "
                     "katamari_diag_viewport_log_count SetViewport / SetScissorRect calls with their arguments and the "
                     "device's viewport and window scissor after each ([vplog]; 0 = off)");
REXCVAR_DEFINE_INT32(katamari_diag_viewport_log_count, 400, "Katamari/Debug",
                     "Diagnostic: how many calls katamari_diag_viewport_log_s logs");

using namespace renut::gpu;

namespace {

// Whether this call is in katamari_diag_viewport_log_s's window (game thread only): from that second for 15 s, calls
// that pass 'wanted' (the full-screen ones are thousands a frame), at most katamari_diag_viewport_log_count.
bool ViewportLogOn(bool wanted = true) {
  static const int32_t at = REXCVAR_GET(katamari_diag_viewport_log_s);
  if (at <= 0) [[likely]]
    return false;
  static const auto start = std::chrono::steady_clock::now();
  static int32_t left = REXCVAR_GET(katamari_diag_viewport_log_count);
  const auto since = std::chrono::steady_clock::now() - start;
  if (!wanted || left <= 0 || since < std::chrono::seconds(at) || since > std::chrono::seconds(at + 15))
    return false;
  --left;
  return true;
}

void ViewportLogAfter(const char *what, u32 device) {
  const native::Device d = native::DeviceAt(device);
  if (!d)
    return;
  const auto f = [&](u32 o) { return std::bit_cast<float>(d.W(o)); };
  const u32 tl = d.W(native::off::WindowScissorTL), br = d.W(native::off::WindowScissorBR);
  RGPU_INFO("[vplog]   after {}: viewport {} {} {} {} | scissor rect {} {} {} {} test {} | window {},{} - {},{} | "
            "vport x {} + {} y {} + {}",
            what, f(0x32E0), f(0x32E4), f(0x32E8), f(0x32EC), i32(d.W(0x32FC)), i32(d.W(0x3300)), i32(d.W(0x3304)),
            i32(d.W(0x3308)), d.W(0x3000), tl & 0x7FFF, (tl >> 16) & 0x7FFF, br & 0x7FFF, (br >> 16) & 0x7FFF,
            f(0x2908), f(0x290C), f(0x2910), f(0x2914));
}

template <u32 State>
void SetRenderStateHook(u32 device, u32 value) {
  native::SetRenderState(native::DeviceAt(device), State, value);
}

template <u32 State>
void SetSamplerStateHook(u32 device, u32 sampler, u32 value) {
  native::SetSamplerState(native::DeviceAt(device), sampler, State, value);
}

template <u32 State>
u32 GetRenderStateHook(u32 device) {
  return native::GetRenderState(native::DeviceAt(device), State);
}

template <u32 State>
u32 GetSamplerStateHook(u32 device, u32 sampler) {
  return native::GetSamplerState(native::DeviceAt(device), sampler, State);
}

// The device's AddRef of a resource it hands out (D3DResource_AddRef,
// resource.cpp).
u32 AddRefResource(u32 resource) {
  return native::AddRefResource(resource);
}

// D3DSurface *GetRenderTarget(D3DDevice*, DWORD Index) [0x82636ED0]
u32 D3DDevice_GetRenderTarget_hook(u32 device, u32 index) {
  const native::Device d = native::DeviceAt(device);
  const u32 surface = d && index < 4 ? d.W(native::off::RenderTargets + index * 4) : 0;
  if (surface)
    AddRefResource(surface);
  return surface;
}

// D3DSurface *GetDepthStencilSurface(D3DDevice*) [0x82636F10]
u32 D3DDevice_GetDepthStencilSurface_hook(u32 device) {
  const native::Device d = native::DeviceAt(device);
  const u32 surface = d ? d.W(native::off::DepthStencil) : 0;
  if (surface)
    AddRefResource(surface);
  return surface;
}

// D3DVertexBuffer *GetStreamSource(D3DDevice*, UINT StreamNumber,
//     UINT *pOffsetInBytes, UINT *pStride) [0x82636E40]: the offset is the
// stream's fetch constant address less the buffer's.
u32 D3DDevice_GetStreamSource_hook(u32 device, u32 stream, mapped_u32 offset, mapped_u32 stride) {
  const native::Device d = native::DeviceAt(device);
  if (!d || stream >= 16)
    return 0;
  const u32 buffer = d.W(native::off::StreamSources + stream * 4);
  u32 bytes = 0;
  if (buffer) {
    const u32 fetch = d.W(native::off::TextureFetch + (95 - stream) * 8);
    bytes = fetch - native::GpuAddress(GuestPtr<const be_u32>(buffer)[6]);
    AddRefResource(buffer);
  }
  if (offset)
    *offset = bytes;
  if (stride)
    *stride = u32(d.B(native::off::StreamStrides + stream)) << 2;
  return buffer;
}

// void D3DDevice_GetViewport(D3DDevice*, D3DVIEWPORT9*)
void D3DDevice_GetViewport_hook(u32 device, mapped_u32 viewport) {
  const native::Device d = native::DeviceAt(device);
  if (!d || !viewport)
    return;
  for (u32 i = 0; i < 4; ++i)  // fctidz, the low word
    viewport[i] = u32(native::TruncateToI64(d.F(0x32E0 + i * 4)));
  viewport[4] = d.W(0x32F0);
  viewport[5] = d.W(0x32F4);
}

// void D3DDevice_SetClipPlane(D3DDevice*, DWORD Index, const float *pPlane) [0x826370E8]
void D3DDevice_SetClipPlane_hook(u32 device, u32 index, mapped_u32 plane) {
  native::Device d = native::DeviceAt(device);
  if (!d || !plane || index >= 6)
    return;
  for (u32 i = 0; i < 4; ++i)
    d.SetW(0x2820 + index * 16 + i * 4, plane[i]);
  d.Dirty(4, u64(1) << (54 - index));
}

// void D3DDevice_SetVertexFetchConstant(D3DDevice*, UINT VertexFetchRegister,
//     D3DVertexBuffer*, UINT Offset) [0x82637138]: a vertex fetch slot of the
// 3 in a fetch constant, made a vertex fetch constant first.
void D3DDevice_SetVertexFetchConstant_hook(u32 device, u32 reg, u32 vertex_buffer, u32 offset) {
  native::Device d = native::DeviceAt(device);
  const auto *vb = vertex_buffer ? GuestPtr<const be_u32>(vertex_buffer) : nullptr;
  if (!d || !vb || reg > 0x5F)
    return;
  const u32 slot = (0x5F - reg) / 3;
  const u32 part = (0x5F - reg) - slot * 3;
  const u32 constant = native::off::TextureFetch + slot * 24;
  const u32 type = d.W(constant) & 3;
  if (type == 0 || type == 2)
    std::memset(d.bytes + constant, 0, 24);
  d.TouchRange(constant, 24);  // banjo-nx (2026-10-26, banjo_renut_tags)
  d.SetW(constant, native::Insert(d.W(constant), 1, 0, 2));
  d.Dirty(3, u64(1) << (31 - slot));
  d.SetW(constant + part * 8, native::GpuAddress(u32(vb[6]) + offset));
  d.SetW(constant + part * 8 + 4, native::Insert(u32(vb[7]) - offset, 1, 28, 2));
}

// The boolean and integer shader constants (D3DDevice_Set{Vertex,Pixel}
// ShaderConstant{B,I}): bits from 0x2780 (vertex) / 0x2790 (pixel), a word
// of x, y, z bytes each from 0x27A0 / 0x27E0.
void SetShaderConstantsB(u32 device, u32 base, u32 start, mapped_u32 data, u32 count) {
  native::Device d = native::DeviceAt(device);
  if (!d || !data)
    return;
  for (u32 i = 0; i < count; ++i, ++start) {
    const u32 word = base + (start >> 5) * 4;
    const u32 bit = 1u << (start & 31);
    d.SetW(word, (d.W(word) & ~bit) | ((u32(data[i]) & 1) << (start & 31)));
  }
  d.Dirty(4, u64(1) << 56);
}

void SetShaderConstantsI(u32 device, u32 base, u32 start, mapped_u32 data, u32 count) {
  native::Device d = native::DeviceAt(device);
  if (!d || !data)
    return;
  for (u32 i = 0; i < count; ++i) {
    const u32 x = u32(data[i * 4]) & 0xFF, y = u32(data[i * 4 + 1]) & 0xFF;
    const u32 z = u32(data[i * 4 + 2]) & 0xFF;
    d.SetW(base + (start + i) * 4, (z << 16) | (y << 8) | x);
  }
  d.Dirty(4, u64(1) << 56);
}

// void D3DDevice_SetVertexShaderConstantB(D3DDevice*, UINT StartRegister,
//     const BOOL*, UINT BoolCount) [0x821F0B40], and the others alike.
void D3DDevice_SetVertexShaderConstantB_hook(u32 device, u32 start, mapped_u32 data, u32 count) {
  SetShaderConstantsB(device, 0x2780, start, data, count);
}
void D3DDevice_SetPixelShaderConstantB_hook(u32 device, u32 start, mapped_u32 data, u32 count) {
  SetShaderConstantsB(device, 0x2790, start, data, count);
}
void D3DDevice_SetVertexShaderConstantI_hook(u32 device, u32 start, mapped_u32 data, u32 count) {
  SetShaderConstantsI(device, 0x27A0, start, data, count);
}
void D3DDevice_SetPixelShaderConstantI_hook(u32 device, u32 start, mapped_u32 data, u32 count) {
  SetShaderConstantsI(device, 0x27E0, start, data, count);
}

// void D3DDevice_EndIndexedVertices(D3DDevice*)
void D3DDevice_EndIndexedVertices_hook(u32 device) {
  native::Device d = native::DeviceAt(device);
  if (d)
    d.SetW(native::off::Ring, d.W(d3d::kDeviceOffsetVerticesRingEnd));
}

// void D3DDevice_SetTexture(D3DDevice*, DWORD Sampler, D3DBaseTexture*,
//     UINT64 PendingMask3) [0x821FE558]; the mask is the sampler's fetch
// constant bit, which the port derives from Sampler.
void D3DDevice_SetTexture_hook(u32 device, u32 sampler, u32 texture) {
  native::SetTexture(native::DeviceAt(device), sampler, texture);
}

// void D3DDevice_SetStreamSource(D3DDevice*, UINT StreamNumber, D3DVertexBuffer*,
//     UINT OffsetInBytes, UINT Stride, UINT64 PendingMask3) [0x821F9438]
void D3DDevice_SetStreamSource_hook(u32 device, u32 stream, u32 vertex_buffer, u32 offset,
                                    u32 stride) {
  native::SetStreamSource(native::DeviceAt(device), stream, vertex_buffer, offset, stride);
}

// void D3DDevice_SetIndices(D3DDevice*, D3DIndexBuffer*) [0x821DE438]
void D3DDevice_SetIndices_hook(u32 device, u32 index_buffer) {
  native::SetIndices(native::DeviceAt(device), index_buffer);
}

// void D3DDevice_SetVertexDeclaration(D3DDevice*, D3DVertexDeclaration*) [0x821D5060]
void D3DDevice_SetVertexDeclaration_hook(u32 device, u32 declaration) {
  native::SetVertexDeclaration(native::DeviceAt(device), declaration);
}

// void D3DDevice_SetViewport(D3DDevice*, const D3DVIEWPORT9*) [0x821F2090]
void D3DDevice_SetViewport_hook(u32 device, u32 viewport) {
  static const bool vplog = REXCVAR_GET(katamari_diag_viewport_log_s) > 0;
  const auto *v = vplog ? GuestPtr<const be_u32>(viewport) : nullptr;
  if (v && ViewportLogOn(u32(v[2]) <= 300 || u32(v[3]) <= 300)) [[unlikely]] {
      RGPU_INFO("[vplog] SetViewport(struct {:08X}): {} {} {} {} z {} {}", viewport, u32(v[0]), u32(v[1]), u32(v[2]),
                u32(v[3]), std::bit_cast<float>(u32(v[4])), std::bit_cast<float>(u32(v[5])));
    native::SetViewport(native::DeviceAt(device), viewport);
    ViewportLogAfter("SetViewport", device);
    return;
  }
  native::SetViewport(native::DeviceAt(device), viewport);
}

// void D3D::SetViewport(D3DDevice*, float X, float Y, float Width, float Height,
//     float MinZ, float MaxZ) [0x821F2110]
void D3D_SetViewport_hook(u32 device, float x, float y, float width, float height, float min_z,
                          float max_z) {
  static const bool vplog = REXCVAR_GET(katamari_diag_viewport_log_s) > 0;
  if (vplog && ViewportLogOn(width <= 300.0f || height <= 300.0f)) [[unlikely]] {
    RGPU_INFO("[vplog] D3D::SetViewport(floats): {} {} {} {} z {} {}", x, y, width, height, min_z, max_z);
    native::SetViewport(native::DeviceAt(device), x, y, width, height, min_z, max_z);
    ViewportLogAfter("D3D::SetViewport", device);
    return;
  }
  native::SetViewport(native::DeviceAt(device), x, y, width, height, min_z, max_z);
}

// void D3DDevice_SetScissorRect(D3DDevice*, const RECT*) [0x821F2368]
void D3DDevice_SetScissorRect_hook(u32 device, mapped_u32 rect) {
  if (!rect)
    return;
  static const bool vplog = REXCVAR_GET(katamari_diag_viewport_log_s) > 0;
  const bool log = vplog && ViewportLogOn(!(u32(rect[0]) == 0 && u32(rect[1]) == 0 &&
                                            ((u32(rect[2]) == 65535 && u32(rect[3]) == 65535) ||
                                             (u32(rect[2]) == 1280 && u32(rect[3]) == 720))));
  if (log) [[unlikely]]
    RGPU_INFO("[vplog] SetScissorRect: {} {} {} {}", i32(u32(rect[0])), i32(u32(rect[1])), i32(u32(rect[2])),
              i32(u32(rect[3])));
  native::SetScissorRect(native::DeviceAt(device), i32(u32(rect[0])), i32(u32(rect[1])),
                         i32(u32(rect[2])), i32(u32(rect[3])));
  if (log) [[unlikely]]
    ViewportLogAfter("SetScissorRect", device);
}

// void D3D::SetSurfaceClip(CDevice*, int, int, int, int) [0x821F2460]: the
// window scissor and per-tile clip packets, nothing else.
void D3D_SetSurfaceClip_hook(u32 /*device*/, u32, u32, u32, u32) {}

// void D3DDevice_SetRenderTarget(D3DDevice*, DWORD Index, D3DSurface*) [0x82248BD0]
void D3DDevice_SetRenderTarget_hook(u32 device, u32 index, u32 surface) {
  NoteSurfaceHeader(surface);  // blur-nx (2026-11-10, port 76; its key 215: blur_renut_stack_surface_headers)
  native::SetRenderTarget(native::DeviceAt(device), index, surface);
}

// void D3DDevice_SetDepthStencilSurface(D3DDevice*, D3DSurface*) [0x82248FB0]
void D3DDevice_SetDepthStencilSurface_hook(u32 device, u32 surface) {
  NoteSurfaceHeader(surface);  // blur-nx (2026-11-10, port 76; its key 215: blur_renut_stack_surface_headers)
  native::SetDepthStencilSurface(native::DeviceAt(device), surface);
}

// void D3D::SetSurfaceInfo(CDevice*, D3DSurface*) [0x82248F20]
void D3D_SetSurfaceInfo_hook(u32 device, u32 surface) {
  native::SetSurfaceInfo(native::DeviceAt(device), surface);
}

// void D3DDevice_SetPredication(D3DDevice*, DWORD PredicationMask) [0x821F9A48]
void D3DDevice_SetPredication_hook(u32 device, u32 mask) {
  native::SetPredication(native::DeviceAt(device), mask);
}

// void D3DDevice_SetCommandBufferPredication(D3DDevice*, DWORD TilePredication,
//     DWORD RunPredication) [0x826411C0]
void D3DDevice_SetCommandBufferPredication_hook(u32 device, u32 tile_predication,
                                                u32 run_predication) {
  native::SetCommandBufferPredication(native::DeviceAt(device), tile_predication,
                                      run_predication);
}

// void D3DDevice_SetShaderGPRAllocation(D3DDevice*, DWORD Flags,
//     DWORD VertexShaderCount, DWORD PixelShaderCount) [0x821EFD38]
void D3DDevice_SetShaderGPRAllocation_hook(u32 device, u32 flags, u32 vertex_count,
                                           u32 pixel_count) {
  native::SetShaderGPRAllocation(native::DeviceAt(device), flags, vertex_count, pixel_count);
}

// void D3D::CleanupGprAllocationSetup(CDevice*) [0x82637208]
void D3D_CleanupGprAllocationSetup_hook(u32 device) {
  native::CleanupGprAllocationSetup(native::DeviceAt(device));
}

// void D3DDevice_SetScreenExtentQueryMode(D3DDevice*, D3DSCREENEXTENTQUERYMODE)
// [0x826414C0]
void D3DDevice_SetScreenExtentQueryMode_hook(u32 device, u32 mode) {
  native::SetScreenExtentQueryMode(native::DeviceAt(device), mode);
}

// void D3DDevice_UnsetAll(D3DDevice*) [0x82634C10]
void D3DDevice_UnsetAll_hook(u32 device) {
  native::UnsetAll(native::DeviceAt(device));
}

// void D3D::ResetAllState(CDevice*, BOOL) [0x82255C98]
void D3D_ResetAllState_hook(u32 device, u32 /*skip_packets*/) {
  native::ResetAllState(native::DeviceAt(device));
}

// void D3D::InvalidateConstants(D3DDevice*) [0x82634B90]
void D3D_InvalidateConstants_hook(u32 device) {
  native::InvalidateConstants(native::DeviceAt(device));
}

// void D3DDevice_BlockUntilIdle(D3DDevice*) [0x82640010] (IDA: the second
// D3D::InvalidateConstants): waits for the device's current fence (N&B calls
// it before releasing a device).
void D3DDevice_BlockUntilIdle_hook(u32 device) {
  native::InvalidateConstantsAndWait(native::DeviceAt(device));
}

} // namespace

// blur-nx (2026-11-10/11, port 76; its key 213: blur_renut_occlusion_queries): D3DQuery_GetData's answer. Renut runs no
// GPU packets, so the counts an occlusion query waits for never come: under Renut, Issue(END) leaves the sample blocks
// as they were (zeros, then whatever the memory held) and GetData said "not ready" to every query for ever, so whatever
// a game hides by a query was never drawn (Blur's light glows, the tail lights' red glow). AnswerOcclusionQuery, called
// before the game's own GetData runs, writes into every block of an issued occlusion query what the reference's GPU
// writes at the ZPASS event (the SDK's command_processor.cpp, ExecutePacketType3_EVENT_WRITE_ZPD): the block zeroed,
// Total_A and ZPass_A = 1000 samples passed (little-endian, as the GPU writes them), and clears the issue's fence word,
// which GetData compares with the GPU's read pointer: the counts are in.
// The query object as XDK 2.0.11164's GetData reads it (blur-nx, sub_8224CD70; D3DQuery_Issue is sub_8224CAE8, the two
// functions holding the 0xFFFFFEED sentinel): type 9 (occlusion) at +4, issued (bit 0x40) in the byte at +20, the fence
// at +24, up to 30 sample-block pointers from +28 and their number at +148, 64-byte blocks (END counts at +0, BEGIN at
// +32). A game at another XDK checks its own GetData against this before it registers it.
// Not hooked in the base: Beautiful Katamari's XDK 2.0.5632 image links no D3DQuery_Issue / GetData (no instruction or
// data word of it holds 0xFFFFFEED). A game whose image has GetData adds RENUT_D3DQUERY_GETDATA_HOOK(sub_<address>) to
// the hook list below (or calls AnswerOcclusionQuery from a GetData hook of its own), and runs post-codegen again
// (tools/post_codegen.py: direct_calls.py --redo) so GetData's callers go through the hooked entry.
namespace renut::gpu::native {
namespace {
constexpr u32 kQueryFakeSamples = 1000;  // the SDK's query_occlusion_fake_sample_count
u32 QueryBe(const u8 *p) { return u32(p[0]) << 24 | u32(p[1]) << 16 | u32(p[2]) << 8 | u32(p[3]); }
void QueryLe(u8 *p, u32 v) {
  p[0] = u8(v);
  p[1] = u8(v >> 8);
  p[2] = u8(v >> 16);
  p[3] = u8(v >> 24);
}
}  // namespace

// blur-nx (2026-11-11, port 76; its key 213): a query block's physical address as the game's GetData forms it from a
// pointer at query +28: (p & 0x1FFFFFFF) + (((p >> 20) + 0x200) & 0x1000), read through the 0xC0000000 mapping. A
// pointer in the 0xE0000000 range (Blur's blocks: E6D8DFC0) is a page further on (the console's 4 KB offset of that
// range). Answers written at the pointer's own page were never read: GetData read the sentinel there and said not ready.
u32 QueryBlockPhysical(u32 p) { return (p & 0x1FFFFFFFu) + ((((p >> 20) + 0x200u) & 0x1000u)); }

bool AnswerOcclusionQuery(u32 query) {
  if (!banjo::renut_gpu::OcclusionQueriesOn())
    return false;
  u8 *q = GuestPtr<u8>(query);
  if (!q || QueryBe(q + 4) != 9 || !(q[20] & 0x40))
    return false;
  const u32 blocks = std::min<u32>(QueryBe(q + 148), 30);
  bool answered = false;
  for (u32 i = 0; i < blocks; ++i) {
    const u32 pointer = QueryBe(q + 28 + 4 * i);
    if (!pointer)
      continue;
    // Every issued query, not only blocks holding the sentinel (under Renut they hold zeros or leftover memory): the
    // reference's answer for every query is 1000 passed.
    u8 *block = GuestPhysicalPtr<u8>(QueryBlockPhysical(pointer));
    std::memset(block, 0, 64);
    QueryLe(block + 0, kQueryFakeSamples);   // Total_A
    QueryLe(block + 16, kQueryFakeSamples);  // ZPass_A
    answered = true;
  }
  if (answered) {
    std::memset(q + 24, 0, 4);
    static uint32_t logged = 0;
    if (logged++ < 4)
      RGPU_INFO("[renut] occlusion query {:08X}: {} block(s) answered with {} samples passed, as the reference's GPU "
                "does (blur_renut_occlusion_queries)", query, blocks, kQueryFakeSamples);
  }
  return answered;
}
}  // namespace renut::gpu::native

// blur-nx (2026-11-10/11, port 76; its key 213): D3DQuery_GetData(query, data, size, flags) at the game's own address:
// the answer above, then the game's GetData (its __imp__), whose result the game gets. Under the emulated renderer the
// game's GetData alone (BANJO_RENUT_HOOK). One line in the hook list: RENUT_D3DQUERY_GETDATA_HOOK(sub_8224CD70);
// (blur-nx's address; the base registers none, see AnswerOcclusionQuery).
#define RENUT_D3DQUERY_GETDATA_HOOK(subroutine)                                                                   \
  REX_IMPORT(__imp__##subroutine, renut_query_get_data_original_##subroutine, u32(u32, u32, u32, u32));          \
  static u32 renut_query_get_data_##subroutine(u32 query, u32 data, u32 size, u32 flags) {                        \
    ::renut::gpu::native::AnswerOcclusionQuery(query);                                                            \
    return renut_query_get_data_original_##subroutine(query, data, size, flags);                                  \
  }                                                                                                               \
  BANJO_RENUT_HOOK(subroutine, renut_query_get_data_##subroutine)

// ---------------------------------------------------------------------------
// Sleeping Dogs D3D state, shader, constant, stream & texture hooks (XDK 21076)
// ---------------------------------------------------------------------------

namespace {

constexpr u32 kSdVertexFOffset =
    u32(offsetof(d3d::Device, m_Constants) + offsetof(d3d::Constants, VertexShaderF));
constexpr u32 kSdPixelFOffset =
    u32(offsetof(d3d::Device, m_Constants) + offsetof(d3d::Constants, PixelShaderF));
static_assert(kSdVertexFOffset == 0x780 && kSdPixelFOffset == 0x1780);

void SetSdShaderConstantF(u32 device_va, u32 start, u32 data_va, u32 count, u64 pending_mask,
                          bool pixel) {
  native::Device d = native::DeviceAt(device_va);
  if (!d)
    return;
  if (count && start < 256 && count <= 256 - start) {
    if (const u8 *src = GuestPtr<const u8>(data_va)) {
      const u32 base_off = pixel ? kSdPixelFOffset : kSdVertexFOffset;
      std::memcpy(d.bytes + base_off + start * 16u, src, count * 16u);
    }
  }
  const u32 pending_word = pixel ? 1u : 0u;
  d.SetPending(pending_word, d.Pending(pending_word) | pending_mask);
}

void ApplySdShaderConstants(native::Device device, bool pixel, const u8 *table) {
  if (!table)
    return;
  const u64 float_clear = u64(*reinterpret_cast<const be_u64 *>(table));
  const u32 pending_word = pixel ? 1u : 0u;
  device.SetPending(pending_word, device.Pending(pending_word) & ~float_clear);
  if (u64(*reinterpret_cast<const be_u64 *>(table + 8)) != 0)
    device.Dirty(4, u64(1) << 56);
  const u32 size = u32(*reinterpret_cast<const be_u32 *>(table + 16));
  const u8 *p = table + 20;
  const u8 *const end = p + size;
  while (p < end) {
    const u16 count = u16(*reinterpret_cast<const be_u16 *>(p + 2));
    p += 4;
    if (count == 0)
      break;
    p += 4;
  }
  while (p < end) {
    const u16 off = u16(*reinterpret_cast<const be_u16 *>(p));
    const u16 count = u16(*reinterpret_cast<const be_u16 *>(p + 2));
    p += 4;
    if (count == 0)
      break;
    const u32 bytes = u32(count) * 4u;
    const u32 dst_off = native::off::TextureFetch + off;
    std::memcpy(device.bytes + dst_off, p, bytes);
    device.TouchRange(dst_off, bytes);
    p += bytes;
  }
  while (p < end) {
    const u16 off = u16(*reinterpret_cast<const be_u16 *>(p));
    const u16 count = u16(*reinterpret_cast<const be_u16 *>(p + 2));
    p += 4;
    if (count == 0)
      break;
    u32 dst_off = native::off::TextureFetch + off;
    for (u16 i = 0; i < count; ++i) {
      const u32 mask = u32(*reinterpret_cast<const be_u32 *>(p));
      const u32 bits = u32(*reinterpret_cast<const be_u32 *>(p + 4));
      device.SetW(dst_off, (device.W(dst_off) & mask) | bits);
      dst_off += 4;
      p += 8;
    }
  }
}

void SdSetTexture_hook(u32 device, u32 sampler, u32 texture) {
  native::Device d = native::DeviceAt(device);
  native::SetTexture(d, sampler, texture);
  if (!texture && d && sampler < d3d::kTextureFetchSlots) {
    const u32 fetch0 = native::off::TextureFetch + sampler * 24u;
    d.SetW(fetch0, d.W(fetch0) & ~3u);
  }
}

void SdSetVertexShader_hook(u32 device_va, u32 shader_va) {
  native::Device d = native::DeviceAt(device_va);
  if (!d)
    return;
  if (shader_va)
    d.Dirty(2, 0x80000ULL);
  if (const u32 previous = d.W(d3d::kDeviceOffsetVertexShader))
    native::TagResourceFence(d, previous, false);
  d.SetW(d3d::kDeviceOffsetVertexShader, shader_va);
  d.SetB(native::off::Flags2, d.B(native::off::Flags2) & 0x7Fu);
  if (shader_va && shader_va + 872u != 0) {
    if (const auto *off_ptr = GuestPtr<const be_u32>(shader_va + 892u)) {
      if (const u32 rel = u32(*off_ptr))
        ApplySdShaderConstants(d, false, GuestPtr<const u8>(shader_va + 872u + rel));
    }
  }
}

void SdSetPixelShader_hook(u32 device_va, u32 shader_va) {
  native::Device d = native::DeviceAt(device_va);
  if (!d)
    return;
  if (const u32 previous = d.W(d3d::kDeviceOffsetPixelShader))
    native::TagResourceFence(d, previous, false);
  d.SetW(d3d::kDeviceOffsetPixelShader, shader_va);
  d.Dirty(2, 0x120000ULL);
  if (shader_va) {
    if (const auto *off_ptr = GuestPtr<const be_u32>(shader_va + 60u)) {
      if (const u32 rel = u32(*off_ptr))
        ApplySdShaderConstants(d, true, GuestPtr<const u8>(shader_va + 40u + rel));
    }
  }
}

}  // namespace

// void D3DDevice_SetVertexShaderConstantF(D3DDevice*, UINT, const float*, UINT, UINT64)
SD_RENUT_HOOK_RAW(sub_82BBEDD0) {
  SetSdShaderConstantF(ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u64, false);
}

// void D3DDevice_SetPixelShaderConstantF(D3DDevice*, UINT, const float*, UINT, UINT64)
SD_RENUT_HOOK_RAW(sub_82BBEEA8) {
  SetSdShaderConstantF(ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u64, true);
}

// Track stack/in-place surface headers around native SetRenderTarget / SetDepthStencilSurface.
SD_RENUT_HOOK_RAW(sub_82BBBD18) {  // D3D::SetRenderTarget (D3DDevice_SetRenderTarget 0x82BBC380 tails here)
  NoteSurfaceHeader(ctx.r5.u32);
  __imp__sub_82BBBD18(ctx, base);
}

SD_RENUT_HOOK_RAW(sub_82BBC0A8) {  // D3DDevice_SetDepthStencilSurface
  NoteSurfaceHeader(ctx.r4.u32);
  __imp__sub_82BBC0A8(ctx, base);
}

SD_RENUT_HOOK(sub_82BBB4D8, D3DDevice_SetIndices_hook);            // D3DDevice_SetIndices
SD_RENUT_HOOK(sub_82BBB3B8, D3DDevice_SetStreamSource_hook);       // D3DDevice_SetStreamSource
SD_RENUT_HOOK(sub_82BBEFB8, SdSetPixelShader_hook);                // D3DDevice_SetPixelShader
SD_RENUT_HOOK(sub_82BBF1C0, SdSetVertexShader_hook);               // D3DDevice_SetVertexShader
SD_RENUT_HOOK(sub_82BC4390, SdSetTexture_hook);                    // D3DDevice_SetTexture
SD_RENUT_HOOK(sub_82BBF3D8, D3DDevice_SetVertexDeclaration_hook);  // D3DDevice_SetVertexDeclaration

// Sleeping Dogs render state setters (kRenderStateTable = 0x82F56658, indices 10-100).
SD_RENUT_HOOK(sub_82BB96F8, SetRenderStateHook<10>);   // D3DDevice_SetRenderState_ZEnable
SD_RENUT_HOOK(sub_82BB9768, SetRenderStateHook<11>);   // D3DDevice_SetRenderState_ZFunc
SD_RENUT_HOOK(sub_82BB9738, SetRenderStateHook<12>);   // D3DDevice_SetRenderState_ZWriteEnable
SD_RENUT_HOOK(sub_82BB9000, SetRenderStateHook<13>);   // D3DDevice_SetRenderState_FillMode
SD_RENUT_HOOK(sub_82BB8FD0, SetRenderStateHook<14>);   // D3DDevice_SetRenderState_CullMode
SD_RENUT_HOOK(sub_82BB9068, SetRenderStateHook<15>);   // D3DDevice_SetRenderState_AlphaBlendEnable
SD_RENUT_HOOK(sub_82BB93F8, SetRenderStateHook<16>);   // D3DDevice_SetRenderState_SeparateAlphaBlendEnable
SD_RENUT_HOOK(sub_82BB9520, SetRenderStateHook<17>);   // D3DDevice_SetRenderState_BlendFactor
SD_RENUT_HOOK(sub_82BB9188, SetRenderStateHook<18>);   // D3DDevice_SetRenderState_SrcBlend
SD_RENUT_HOOK(sub_82BB9218, SetRenderStateHook<19>);   // D3DDevice_SetRenderState_DestBlend
SD_RENUT_HOOK(sub_82BB90F8, SetRenderStateHook<20>);   // D3DDevice_SetRenderState_BlendOp
SD_RENUT_HOOK(sub_82BB9318, SetRenderStateHook<21>);   // D3DDevice_SetRenderState_SrcBlendAlpha
SD_RENUT_HOOK(sub_82BB9388, SetRenderStateHook<22>);   // D3DDevice_SetRenderState_DestBlendAlpha
SD_RENUT_HOOK(sub_82BB92A8, SetRenderStateHook<23>);   // D3DDevice_SetRenderState_BlendOpAlpha
SD_RENUT_HOOK(sub_82BB9030, SetRenderStateHook<24>);   // D3DDevice_SetRenderState_AlphaTestEnable
SD_RENUT_HOOK(sub_82BB9490, SetRenderStateHook<25>);   // D3DDevice_SetRenderState_AlphaRef
SD_RENUT_HOOK(sub_82BB94F0, SetRenderStateHook<26>);   // D3DDevice_SetRenderState_AlphaFunc
SD_RENUT_HOOK(sub_82BB97A0, SetRenderStateHook<27>);   // D3DDevice_SetRenderState_StencilEnable
SD_RENUT_HOOK(sub_82BB97E0, SetRenderStateHook<28>);   // D3DDevice_SetRenderState_TwoSidedStencilMode
SD_RENUT_HOOK(sub_82BB9848, SetRenderStateHook<29>);   // D3DDevice_SetRenderState_StencilFail
SD_RENUT_HOOK(sub_82BB9880, SetRenderStateHook<30>);   // D3DDevice_SetRenderState_StencilZFail
SD_RENUT_HOOK(sub_82BB98B8, SetRenderStateHook<31>);   // D3DDevice_SetRenderState_StencilPass
SD_RENUT_HOOK(sub_82BB9818, SetRenderStateHook<32>);   // D3DDevice_SetRenderState_StencilFunc
SD_RENUT_HOOK(sub_82BB99B8, SetRenderStateHook<33>);   // D3DDevice_SetRenderState_StencilRef
SD_RENUT_HOOK(sub_82BB99D8, SetRenderStateHook<34>);   // D3DDevice_SetRenderState_StencilMask
SD_RENUT_HOOK(sub_82BB99F8, SetRenderStateHook<35>);   // D3DDevice_SetRenderState_StencilWriteMask
SD_RENUT_HOOK(sub_82BB9918, SetRenderStateHook<36>);   // D3DDevice_SetRenderState_CCWStencilFail
SD_RENUT_HOOK(sub_82BB9950, SetRenderStateHook<37>);   // D3DDevice_SetRenderState_CCWStencilZFail
SD_RENUT_HOOK(sub_82BB9988, SetRenderStateHook<38>);   // D3DDevice_SetRenderState_CCWStencilPass
SD_RENUT_HOOK(sub_82BB98E8, SetRenderStateHook<39>);   // D3DDevice_SetRenderState_CCWStencilFunc
SD_RENUT_HOOK(sub_82BB9A18, SetRenderStateHook<40>);   // D3DDevice_SetRenderState_CCWStencilRef
SD_RENUT_HOOK(sub_82BB9A38, SetRenderStateHook<41>);   // D3DDevice_SetRenderState_CCWStencilMask
SD_RENUT_HOOK(sub_82BB9A58, SetRenderStateHook<42>);   // D3DDevice_SetRenderState_CCWStencilWriteMask
SD_RENUT_HOOK(sub_82BB9A78, SetRenderStateHook<43>);   // D3DDevice_SetRenderState_ClipPlaneEnable
SD_RENUT_HOOK(sub_82BB9DA8, SetRenderStateHook<44>);   // D3DDevice_SetRenderState_PointSize
SD_RENUT_HOOK(sub_82BB9E00, SetRenderStateHook<45>);   // D3DDevice_SetRenderState_PointSizeMin
SD_RENUT_HOOK(sub_82BB9D98, SetRenderStateHook<46>);   // D3DDevice_SetRenderState_PointSpriteEnable
SD_RENUT_HOOK(sub_82BB9E50, SetRenderStateHook<47>);   // D3DDevice_SetRenderState_PointSizeMax
SD_RENUT_HOOK(sub_82BB9C48, SetRenderStateHook<48>);   // D3DDevice_SetRenderState_MultiSampleAntiAlias
SD_RENUT_HOOK(sub_82BB9C78, SetRenderStateHook<49>);   // D3DDevice_SetRenderState_MultiSampleMask
SD_RENUT_HOOK(sub_82BBBBD8, SetRenderStateHook<50>);   // D3DDevice_SetRenderState_ScissorTestEnable
SD_RENUT_HOOK(sub_82BB9AD8, SetRenderStateHook<51>);   // D3DDevice_SetRenderState_SlopeScaleDepthBias
SD_RENUT_HOOK(sub_82BB9BA0, SetRenderStateHook<52>);   // D3DDevice_SetRenderState_DepthBias
SD_RENUT_HOOK(sub_82BB9C98, SetRenderStateHook<53>);   // D3DDevice_SetRenderState_ColorWriteEnable
SD_RENUT_HOOK(sub_82BB9CD8, SetRenderStateHook<54>);   // D3DDevice_SetRenderState_ColorWriteEnable1
SD_RENUT_HOOK(sub_82BB9D18, SetRenderStateHook<55>);   // D3DDevice_SetRenderState_ColorWriteEnable2
SD_RENUT_HOOK(sub_82BB9D58, SetRenderStateHook<56>);   // D3DDevice_SetRenderState_ColorWriteEnable3
SD_RENUT_HOOK(sub_82BBA520, SetRenderStateHook<57>);   // D3DDevice_SetRenderState_TessellationMode
SD_RENUT_HOOK(sub_82BBA4B0, SetRenderStateHook<58>);   // D3DDevice_SetRenderState_MinTessellationLevel
SD_RENUT_HOOK(sub_82BBA4E8, SetRenderStateHook<59>);   // D3DDevice_SetRenderState_MaxTessellationLevel
SD_RENUT_HOOK(sub_82BB9EA0, SetRenderStateHook<60>);   // D3DDevice_SetRenderState_Wrap0
SD_RENUT_HOOK(sub_82BB9EC0, SetRenderStateHook<61>);   // D3DDevice_SetRenderState_Wrap1
SD_RENUT_HOOK(sub_82BB9EE8, SetRenderStateHook<62>);   // D3DDevice_SetRenderState_Wrap2
SD_RENUT_HOOK(sub_82BB9F10, SetRenderStateHook<63>);   // D3DDevice_SetRenderState_Wrap3
SD_RENUT_HOOK(sub_82BB9F38, SetRenderStateHook<64>);   // D3DDevice_SetRenderState_Wrap4
SD_RENUT_HOOK(sub_82BB9F60, SetRenderStateHook<65>);   // D3DDevice_SetRenderState_Wrap5
SD_RENUT_HOOK(sub_82BB9F88, SetRenderStateHook<66>);   // D3DDevice_SetRenderState_Wrap6
SD_RENUT_HOOK(sub_82BB9FB0, SetRenderStateHook<67>);   // D3DDevice_SetRenderState_Wrap7
SD_RENUT_HOOK(sub_82BB9FD0, SetRenderStateHook<68>);   // D3DDevice_SetRenderState_Wrap8
SD_RENUT_HOOK(sub_82BB9FF0, SetRenderStateHook<69>);   // D3DDevice_SetRenderState_Wrap9
SD_RENUT_HOOK(sub_82BBA018, SetRenderStateHook<70>);   // D3DDevice_SetRenderState_Wrap10
SD_RENUT_HOOK(sub_82BBA040, SetRenderStateHook<71>);   // D3DDevice_SetRenderState_Wrap11
SD_RENUT_HOOK(sub_82BBA068, SetRenderStateHook<72>);   // D3DDevice_SetRenderState_Wrap12
SD_RENUT_HOOK(sub_82BBA090, SetRenderStateHook<73>);   // D3DDevice_SetRenderState_Wrap13
SD_RENUT_HOOK(sub_82BBA0B8, SetRenderStateHook<74>);   // D3DDevice_SetRenderState_Wrap14
SD_RENUT_HOOK(sub_82BBA0E0, SetRenderStateHook<75>);   // D3DDevice_SetRenderState_Wrap15
SD_RENUT_HOOK(sub_82BBA200, SetRenderStateHook<76>);   // D3DDevice_SetRenderState_ViewportEnable
SD_RENUT_HOOK(sub_82BBA250, SetRenderStateHook<77>);   // D3DDevice_SetRenderState_HighPrecisionBlendEnable
SD_RENUT_HOOK(sub_82BBA2E8, SetRenderStateHook<78>);   // D3DDevice_SetRenderState_HighPrecisionBlendEnable1
SD_RENUT_HOOK(sub_82BBA380, SetRenderStateHook<79>);   // D3DDevice_SetRenderState_HighPrecisionBlendEnable2
SD_RENUT_HOOK(sub_82BBA418, SetRenderStateHook<80>);   // D3DDevice_SetRenderState_HighPrecisionBlendEnable3
SD_RENUT_HOOK(sub_82BBA558, SetRenderStateHook<81>);   // D3DDevice_SetRenderState_HalfPixelOffset
SD_RENUT_HOOK(sub_82BBA590, SetRenderStateHook<82>);   // D3DDevice_SetRenderState_PrimitiveResetEnable
SD_RENUT_HOOK(sub_82BBA5C0, SetRenderStateHook<83>);   // D3DDevice_SetRenderState_PrimitiveResetIndex
SD_RENUT_HOOK(sub_82BBA5E8, SetRenderStateHook<84>);   // D3DDevice_SetRenderState_AlphaToMaskEnable
SD_RENUT_HOOK(sub_82BBA618, SetRenderStateHook<85>);   // D3DDevice_SetRenderState_AlphaToMaskOffsets
SD_RENUT_HOOK(sub_82BBA640, SetRenderStateHook<86>);   // D3DDevice_SetRenderState_GuardBand_X
SD_RENUT_HOOK(sub_82BBA670, SetRenderStateHook<87>);   // D3DDevice_SetRenderState_GuardBand_Y
SD_RENUT_HOOK(sub_82BBA6A0, SetRenderStateHook<88>);   // D3DDevice_SetRenderState_DiscardBand_X
SD_RENUT_HOOK(sub_82BBA6C8, SetRenderStateHook<89>);   // D3DDevice_SetRenderState_DiscardBand_Y
SD_RENUT_HOOK(sub_82BBA790, SetRenderStateHook<90>);   // D3DDevice_SetRenderState_HiStencilEnable
SD_RENUT_HOOK(sub_82BBA7C0, SetRenderStateHook<91>);   // D3DDevice_SetRenderState_HiStencilWriteEnable
SD_RENUT_HOOK(sub_82BBA7F0, SetRenderStateHook<92>);   // D3DDevice_SetRenderState_HiStencilFunc
SD_RENUT_HOOK(sub_82BBA820, SetRenderStateHook<93>);   // D3DDevice_SetRenderState_HiStencilRef
SD_RENUT_HOOK(sub_82BBA840, SetRenderStateHook<94>);   // D3DDevice_SetRenderState_PresentInterval
SD_RENUT_HOOK(sub_82BBA850, SetRenderStateHook<95>);   // D3DDevice_SetRenderState_PresentImmediateThreshold
SD_RENUT_HOOK(sub_82BBA6F8, SetRenderStateHook<96>);   // D3DDevice_SetRenderState_HiZEnable
SD_RENUT_HOOK(sub_82BBA728, SetRenderStateHook<97>);   // D3DDevice_SetRenderState_HiZWriteEnable
SD_RENUT_HOOK(sub_82BB9620, SetRenderStateHook<98>);   // D3DDevice_SetRenderState_LastPixel
SD_RENUT_HOOK(sub_82BB9658, SetRenderStateHook<99>);   // D3DDevice_SetRenderState_LineWidth
SD_RENUT_HOOK(sub_82BB96C8, SetRenderStateHook<100>);  // D3DDevice_SetRenderState_Buffer2Frames

// Sleeping Dogs sampler state setters (kSamplerStateTable = 0x82F56B18, indices 0-19).
SD_RENUT_HOOK(sub_82BBAFE8, SetSamplerStateHook<0>);   // D3DDevice_SetSamplerState_AddressU
SD_RENUT_HOOK(sub_82BBB038, SetSamplerStateHook<1>);   // D3DDevice_SetSamplerState_AddressV
SD_RENUT_HOOK(sub_82BBB088, SetSamplerStateHook<2>);   // D3DDevice_SetSamplerState_AddressW
SD_RENUT_HOOK(sub_82BBAF78, SetSamplerStateHook<3>);   // D3DDevice_SetSamplerState_BorderColor
SD_RENUT_HOOK(sub_82BBAA18, SetSamplerStateHook<4>);   // D3DDevice_SetSamplerState_MagFilter
SD_RENUT_HOOK(sub_82BBA870, SetSamplerStateHook<5>);   // D3DDevice_SetSamplerState_MinFilter
SD_RENUT_HOOK(sub_82BBABB8, SetSamplerStateHook<6>);   // D3DDevice_SetSamplerState_MipFilter
SD_RENUT_HOOK(sub_82BBADD8, SetSamplerStateHook<7>);   // D3DDevice_SetSamplerState_MipMapLodBias
SD_RENUT_HOOK(sub_82BBAE78, SetSamplerStateHook<8>);   // D3DDevice_SetSamplerState_MaxMipLevel
SD_RENUT_HOOK(sub_82BBACB8, SetSamplerStateHook<9>);   // D3DDevice_SetSamplerState_MaxAnisotropy
SD_RENUT_HOOK(sub_82BBAB18, SetSamplerStateHook<10>);  // D3DDevice_SetSamplerState_MagFilterZ
SD_RENUT_HOOK(sub_82BBA970, SetSamplerStateHook<11>);  // D3DDevice_SetSamplerState_MinFilterZ
SD_RENUT_HOOK(sub_82BBAC10, SetSamplerStateHook<12>);  // D3DDevice_SetSamplerState_SeparateZFilterEnable
SD_RENUT_HOOK(sub_82BBAEF8, SetSamplerStateHook<13>);  // D3DDevice_SetSamplerState_MinMipLevel
SD_RENUT_HOOK(sub_82BBB0D8, SetSamplerStateHook<14>);  // D3DDevice_SetSamplerState_TrilinearThreshold
SD_RENUT_HOOK(sub_82BBAD30, SetSamplerStateHook<15>);  // D3DDevice_SetSamplerState_AnisotropyBias
SD_RENUT_HOOK(sub_82BBB130, SetSamplerStateHook<16>);  // D3DDevice_SetSamplerState_HGradientExpBias
SD_RENUT_HOOK(sub_82BBB188, SetSamplerStateHook<17>);  // D3DDevice_SetSamplerState_VGradientExpBias
SD_RENUT_HOOK(sub_82BBB1E0, SetSamplerStateHook<18>);  // D3DDevice_SetSamplerState_WhiteBorderColorW
SD_RENUT_HOOK(sub_82BBB238, SetSamplerStateHook<19>);  // D3DDevice_SetSamplerState_PointBorderEnable
