# Sleeping Dogs (`Sleeping_Dogs-nx`) — Port Technical Notes

- **Title ID:** `0x53510811` (Worldwide SKU; `MediaID = 0x6364795C`)
- **Base Executable:** `game/default.xex` (`HKShip.exe`, `0.0.0.12`, `XDK 2.0.21076.16384`, plain non-LTCG `D3D9`, `ImageBase = 0x82000000`, `ImageSize = 0x010B0000`, `EntryPoint = 0x82BE4298`)
- **Title Update 1:** `tu0000000c_00000000` (`MediaID = 0x6364795C`, `0.0.0.12 -> 0.0.1.12`, `digest_source = 58ac2e2fa8fa6668997d4085b8cc1856dc0ccb81` exact match with `default.xex` RSA signature)
- **DLCs:** `26` STFS `LIVE` packages (`0x53510811`, `00000002`, `8.88 GiB`), mounted in-place via `StfsContainerDevice`.

---

## 1. Katamari Cleanup & Clean Repo Setup
- Initialized `Sleeping_Dogs-nx/` as a fresh git repo from `<BASE_DIR>` (`e092d8b1`, no history), local git identity `Bánh Mì <banhmi@users.noreply.github.com>`.
- Removed all Katamari/N&B/NFSMW/ME address files, PGO `.gcda` artifacts, `katamari_*` sources, and `sub_82xxxxxx` references from `app/src/` before first codegen.

## 2. Base (`0.0.0.12`) vs TU1 (`0.0.1.12`) & Codegen Censuses
- **Image Sizes:** `out/renut_image.bin` (TU1 `0.0.1.12`) = `18,022,400` B (`17,498,112` B Base `0.0.0.12`).
- **`setjmp` / `longjmp`:** `0x82C2B7E0` / `0x82C2B4C0` in `app/renut_config.toml` + 6 initial tail-branch targets in `app/overrides.toml`.
- **Function Discovery Convergence:**
  - Initial scan + `pointer_fixpoint.py` (+105 over 2 passes) -> `88,043` functions.
  - `gap_sweep.py` (+229 over 4 passes: 227 + 1 + 1 + 0) -> **`88,272` registered functions** (`58,312` `.pdata`, `232` `.cpp` files in `app/generated/`).
  - `built_ptr_scan.py --image out\renut_image.bin`: **`0` candidates**.
  - `switch_check.py --image out\renut_image.bin --gen app\generated`: **`278` switches, `927` indirect, `0` truncated, `0` wrong targets, `0` missed, `0` extra**.
- **ABI Censuses:**
  - `cc_entry_census.py`: `88,022` functions, `597` reading vector on entry, `114` volatile vector reads after call sites, `{'v0': (1, ['828FC240'])}` reading `v0`/`v32-v63`.
  - `cc_exit_census.py`: `25,141` indirect call sites, `389` reading `EXIT_DEAD` register after call (`r0: 389`).
- **Post-Codegen & Direct Call Check:**
  - `post_codegen.py`: `198,532` direct calls rewritten in 230 `.cpp` files, `173` hooked addresses respected.
  - `direct_calls.py --check`: **`173,503` direct calls present, `0` still convertible**.

## 3. 100% Shader Extraction (`PMCQ` / `UFG::qDecompressLZ`)
- Implemented `tools/sd_shader_scan.cpp` reproducing `UFG::qDecompressLZ` (`sub_8231D750`) + `XXH3_64bits`.
- Scanned `159` files (`10.46 GiB`): **`chunks_ok = 28,988`**, **`chunks_fail = 0`**, `stfs_corrupt = 1` (salvaged prefix of corrupted source `dlc\F2A38609...` blocks with `0` lost shaders).
- Total unique `0x102A11xx` containers extracted to `out/renut_shader_dump/`: **`19,423`** (**`9,724` Vertex Shaders + `9,699` Pixel Shaders**, `zero_constant_table = 0`).

## 4. XDK `2.0.21076.16384` `D3D9` Hook & Struct Offset Mapping
- Full VA/ABI/offset table recorded in `tools/renut_hook_map_sd.txt` and state setter pairs (`101/101` render states at `0x82FCBB58`, `20/20` sampler states at `0x82FCC018`).
- **Hybrid Native/Guest Model:** Sleeping Dogs' `Illusion` engine embeds `D3DBaseTexture`/`D3DSurface` structs inside engine objects (`+0xB0`), so `SdCreateDevice` (`sub_82BD4580`) invokes the original with `kDeviceTypeNoHardware (2)`, initializes the skipped intrusive callback/query list head (`+0x5F8C..+0x5F98`), and calls `InitializePresentationParameters` (`sub_82BE81F0`) + `InitializeApiState` (`sub_82BE7820`).
- **30 FPS Cap Proven:** Illusion initializes at `0x828709A4` with `SetRenderState_PresentInterval(2)` (`0x82BD61B0`); `SynchronizeToPresentationInterval` (`0x82BD87C8` / `0x82BD8C80`) + `D3DDevice_Swap` (`0x82BD8C88`) + `renutFrameLimit()` controls frame pacing cleanly.
- **`CDevice` Layout (`kDeviceAllocSize = 0x6080`, `kDeviceSnapshotSize = 13088`):** Updated `d3d.h`, `d3d_native.h` (`kStateTagChunks`), `d3d_native_state.cpp` (`0x3113`, `0x34EC`, `kFormatTable = 0x82008898`), `queued.{h,cpp}` (`kDeltaReadChunks.count == 40`, deferred `index_scratch`/`index_bytes`), `command_buffers.{h,cpp}`, `render/draw.cpp` (`FindGuestDeclarationLocked` fallback), `d3d/hooks/*.cpp`, and enabled `KATAMARI_RENUT_HOOKS=ON` in `app/cmake/banjo_renut_gpu.cmake`.

---

## 5. PC Vulkan Verification & Guest Memory Layout (`BUG-005`)
- **Physical vs Virtual Heap Split:** Sleeping Dogs reserves ~`487 MiB` of Xbox 360's `512 MiB` physical heap (`heaps_.physical`) before `Direct3D_CreateDevice`, leaving ~`24.5 MiB` for D3D/XMA/STFS. Moved `records::Init()` (`kHeapSize = 4 MiB`) and `VerticesScratch` (`draw.cpp`) to `AllocVirtualBlock` (`heaps_.v40000000`) and reduced `kRingSinkSize` to `1 MiB` (`device.cpp`).
- **PC Boot (`boot2`, 75s visible Vulkan on AMD Radeon RX 6600):** Zero `[error]` lines, zero shader misses (`shader_capture/` empty across all `19,423` shaders), TU1 XEX delta applied (`0.0.0.12 -> 0.0.1.12`), all 26 raw STFS `LIVE` DLC containers mounted in-place (`W:/dlc`), audio streaming active (`0` silence after startup interval), `59.71–59.98 fps` steady (`mean 16.67–16.69 ms`, GPU `2.91–2.99 ms`), and 14 `1280x720` PNG captures verified (`United Front Games` -> `SLEEPING DOGS PRESS START` -> `Square Enix`).
- **UI & Opening Cutscenes (`pc_mainmenu_rawtu`, `pc_rawtu_nodlc`, `pc_wrong_mediaid_tu`, `pc_newgame_cutscene`, `pc_cg13_play`):**
  - Verified raw STFS TU1 (`tu0000000c_00000000`) in-place mounting (`0.0.0.12 -> 0.0.1.12`), mismatched SKU/MediaID TU skipping, unpatched-base guard (`BUG-001`), `profile = "safe"`, `Game Scenario` (Main Story, *Nightmare in North Point*, *Year of the Snake*), and 3D Harbor Deal cutscenes at `59.95 fps`, `1,951` Vulkan pipelines (`pipeline_list.bin` `550,490` B), `0` shader misses, stereo audio (`FL/FR` only).
  - `cg13_census` (`pc_cg13_play`): `27,546` flush-mode switches/s saved, only 4 scalar denormal sites (`vmaddfp` / `lfs`, 0 divisions/normalizations) -> `BLUR_FPCR_ONE_MODE=ON` confirmed safe.

---

## 6. Milestone 3 — Switch `deko3d`-Only Build (`-DREXGLUE_SWITCH_NVK=OFF`)
- **Deko3D Shaders & Precompiled Cache:**
  - `tools/switch_shaders.ps1`: `19,423/19,423` shaders translated (`9,724` VS + `9,699` PS, `0` failed, 48 `deko3d_glsl_opt` passes).
  - `tools/renut_release_shaders.py`: packaged dictionary-compressed in-memory GLSL (`app/out/renut_switch_release/sd/deko3d_glsl.bin`, `35,315,576` B) with `BANJO_RENUT_RELEASE_SHADERS=ON`.
  - `tools/deko3d_variant_cache.py`: precompiled `912` pipeline shader variants from PC `pipeline_list.bin` into `out/deko3d_shaders/deko3d_shaders.bin` (`6,824,408` B, `0` failed).
- **Switch SDK & Shader Build Fixes:**
  - `rectangle_list_gs.hlsl` (`BUG-006`): rewrote `EmitRectangle`/`Opposite` using direct `input[idx]` macro expansion (`EMIT_CORNER`/`EMIT_OPPOSITE`/`EMIT_RECT`) so `uam` (`gs_6_0`) compiles within Tegra X1 limits alongside `SV_ClipDistance0`.
  - Optional `libopus` (`REX_HAS_LIBOPUS` in `sdk/src/filesystem/CMakeLists.txt`, `opus_decoder.cpp`, `xmo_opus.cpp`) when `switch-libopus` is absent (`Sleeping Dogs` uses Wwise `.pck`/`.xma`).
  - Replaced `std::aligned_alloc` with `memalign` (`<malloc.h>`) in `switch_audio_system.cpp` and `blur_small_alloc.cpp`, and `flockfile`/`funlockfile` with `_flockfile`/`_funlockfile` (`<sys/stdio.h>`) in `switch_crash_hooks.c`.
  - Wired `RexCrashCurrentGuestBacktrace` (`sdk/src/system/thread_state.cpp`, `sdk/src/core/exception_handler_switch.cpp`) and `REX_SWITCH_FALLBACK_EXE` log-dir fallback in `RexSwitchInitLogDir`.
- **NRO Metadata & Symbols (`deko3d`-Only):**
  - Built `app/out/switch/renut.nro` with `-DREXGLUE_SWITCH_NVK=OFF`, `BLUR_FPCR_ONE_MODE=ON`, `SASRT_HOT_IN_PLACE=ON`, `BANJO_RENUT_RELEASE_SHADERS=ON`.
  - Embedded `ASET` NACP Title `"Sleeping Dogs"`, Author `"Bánh Mì"`, Version `"1.0.0"`, `256x256` baseline JPEG icon (`28,744` B), `dkDeviceCreate`/`dkQueueSubmitCommands` present, `0` NVK/Nouveau symbols.

---

## 7. CPU-Skinned VB Stream-Cache Safety & `sd_fog_lut_826F1D68` NEON Native
- **Hair / NPC Detachment & Jitter Fix (`!ExactStreamsOn()` Safety):**
  - `banjo::hot::MarkSdSkinPages(out_verts, vertex_count * 16u)` stamps 4 KB physical page frames (`banjo::hot::g_sd_skin_page_frame[0x20000]` vs `g_sd_skin_frame_clock`) inside `sd_skin::Run` (`app/src/cpu/banjo_hot_common.h`, `banjo_hot_guest.cpp`, `app/src/cpu/hot/banjo_hand_natives.h`).
  - `app/src/renut_engine/gpu/render/draw.cpp` excludes `IsSdSkinRange(data, bytes)` (`<= 240u` frames) from `TrackConvertedStream` and `BindStreams` `RangeEntry` caching, sets `CacheCheckDue` period to `2u`, disables `RedeemQuietStream`, raises `need_stable` to `6u`, caps `TakeStale` `max_drops` at `1u` under `!ExactStreamsOn()`, and increments `g_sd_skin_frame_clock` in `AdvanceStreamCacheFrame`. Keeps `banjo_renut_exact_streams = false`, `renut_format_7e3_rg11b10 = true`, and selective `DkImageFlags_HwCompression` intact.
- **`sd_fog_lut_826F1D68` Hand-Written NEON Native (`sub_826F1D68`, `banjo_hand_sd_fog_lut = true`):**
  - Accelerates the `#1` Game Thread CPU hotspot (`20.52%` active samples across Main + 4 workers in `e15f9e3a`) computing 32×32×32 ARGB8 atmospheric fog LUT slices (32 rows × 32 px, preserving 128-byte pitch gaps).
  - Uses compact 18-vector `SliceConst`, call-free leaf `sd_fog_lut::RenderSlice` (`[[gnu::noinline, gnu::noclone]]`), and native NEON lane ops (`vextq`, `vcopyq_laneq`, `vzip1q`).
  - Host differential test (`13` cases incl. slice 0..32, slice 31, randomized transforms) passed with **0 byte mismatches** and exact atomic counter parity.
  - Final Switch Release LTO (`sd-nx-20261128-0323-e15f9e3a1c+changes`, `221,597` symbols): `n_826F1D68::Native` (`2,896 B`, `20` Q-spills) + `sd_fog_lut::RenderSlice` (`1,188 B`, `35` prologue Q-spills, **0** `str`/`stp` Q-spills inside the 1,024-pixel loop), down from `16,236 B` and `386` Q-spills in `f_sub_826F1D68`.
