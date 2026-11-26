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
