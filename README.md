<p align="center">
  <a href="https://ko-fi.com/banhmi93p"><img src="https://ko-fi.com/img/githubbutton_sm.svg" alt="Support me on Ko-fi"></a>
</p>

<div align=center>

<img src="app/icon.png" alt="Sleeping Dogs" width="30%">

</div>
<h1 align=center>Sleeping Dogs — Nintendo Switch port</h1>

A native Nintendo Switch port of the Xbox 360 version of **Sleeping Dogs** (2012, United Front Games / Square Enix),
running **Title Update 1 (`0.0.1.12`)** with full DLC (`DLC.xml` + `DLC2.xml`) support.

It's not an emulator. The PowerPC code of the game's `default.xex` patched with Title Update 1 (`default.xexp`, version
`0.0.1.12`) is statically recompiled to C++ with [ReXGlue](https://github.com/rexglue/rexglue-sdk) and compiled natively
for ARM64 on the Nintendo Switch, while Direct3D 9 / Xenos commands are rendered natively on the Switch's own graphics
API, **deko3d**, via Renut's renderer (from [reNut](https://github.com/masterspike52/reNut), built on
[renut_nx_ultimate_base](https://github.com/ChanseyIsTheBest/renut_nx_ultimate_base)).

> [!NOTE]
> You need your own legally obtained copy of the Xbox 360 game (`Title ID: 53510811`, `Media ID: 6364795C`): the
> extracted/unpacked disc files (`default.xex` and game data in `game/`) **plus Title Update 1** (`tu0000000c_00000000`,
> version `0.0.1.12`) in `update/`. Xbox 360 DLC packages are **optional** and go in `dlc/`. This repository contains no
> original game assets or copyrighted binaries.

---

## How to install

1. Download **`sleeping-dogs-nx-v1.0.6.zip`** from
   [Releases](https://github.com/BanhMi93P/sleeping-dogs-nx/releases) and extract it to the root of your Switch SD card
   (`sdmc:/`), creating `sdmc:/switch/Sleeping_Dogs-nx/`.
2. Copy your unpacked Xbox 360 base game files (`default.xex`, `Data/`, `.big`/`.bix`/`.bik`/`.pck`, etc.) into
   `sdmc:/switch/Sleeping_Dogs-nx/game/` (both `game/` and `game_root/` are supported).
3. Copy Xbox 360 **Title Update 1 (`tu0000000c_00000000`)** into `sdmc:/switch/Sleeping_Dogs-nx/update/` (case-insensitive;
   `Update/` also works).
4. *(Optional)* Copy any Xbox 360 DLC STFS packages into `sdmc:/switch/Sleeping_Dogs-nx/dlc/`.

Your `Sleeping_Dogs-nx` folder on the SD card should look like this:

```text
/switch/Sleeping_Dogs-nx/
  Sleeping_Dogs-nx.nro
  Sleeping_Dogs-nx.toml       (player & runtime configuration)
  deko3d_glsl.bin             (19,423 pre-translated deko3d GLSL shaders)
  deko3d_shaders.bin          (8,335 precompiled Maxwell DKSH shader variants)
  deko3d_shaders.bin.idx      (BDKI index for deko3d_shaders.bin)
  game/                       (unpacked files from your Xbox 360 disc; game_root/ also supported)
    default.xex               (0.0.0.12)
    ...
  update/                     (drop Title Update tu0000000c_00000000 here before first launch)
    tu0000000c_00000000
  dlc/                        (optional: drop Xbox 360 DLC STFS packages here)
```

> [!IMPORTANT]
> **39-bit Forwarder / Title Override Required:** Launch the game using **Title Override** (hold **R** while starting
> any installed Switch game) or an NSP forwarder configured with a **39-bit address space** (e.g. made with
> [Sphaira](https://github.com/NaGaa95/sphaira)). **Album applet mode does not provide enough memory and will fail to boot.**

> [!TIP]
> The release package ships with an offline shader cache covering **19,423** translated Xenos shaders (`deko3d_glsl.bin`)
> and **8,335** precompiled Maxwell GPU DKSH variants (`deko3d_shaders.bin` + `deko3d_shaders.bin.idx`), reducing
> first-run shader compilation stutter. Any additional shader variant compiled during gameplay is saved automatically to
> `deko3d_shaders.bin` on the SD card.

---

## Title Update & Optional DLC (Automatic Installer)

*Sleeping Dogs* requires **Title Update 1 (`0.0.1.12`)** (`tu0000000c_00000000`) both to match the recompiled executable
and to enable `PATCH1.BIG` / `PATCH1.BIX` fixes and `DLC2.xml` expansion packs (*Nightmare in North Point*, *The Year
of the Snake*, *The Zodiac Tournament*, *The Wheels of Fury*, etc.). All 26 Xbox 360 DLC packs are supported.

1. Place `tu0000000c_00000000` inside `sdmc:/switch/Sleeping_Dogs-nx/update/` (or loose `.xexp`/`.big`/`.bix` files)
   and any optional Xbox 360 DLC STFS files inside `sdmc:/switch/Sleeping_Dogs-nx/dlc/`.
2. Launch `Sleeping_Dogs-nx.nro`:
   - First, the embedded **`startup.png`** splash screen displays for **3 seconds**.
   - If raw Update or DLC files are detected, the full-screen **`installer.jpg`** installer automatically appears with a
     real-time **`%` progress bar** and per-file MB counter:
     - Title Update (`default.xexp`, `PATCH1.BIG`, `PATCH1.BIX`) is extracted to `sdmc:/switch/Sleeping_Dogs-nx/renut/update/`.
     - Each DLC package is extracted to `sdmc:/switch/Sleeping_Dogs-nx/renut/0000000000000000/53510811/00000002/` alongside
       its `.header` metadata file under `Headers/00000002/`.
   - Once each package finishes installing, the **raw source file in `update/` or `dlc/` is automatically deleted** to
     free SD card space, and subsequent launches boot directly into the game after the 3-second splash.

---

## Verified File Sizes & Checksums

Use the tables below to verify that your release files and Xbox 360 inputs match the tested build.

### Release Distribution Files (`switch/Sleeping_Dogs-nx/`)

<div align="center">

| File | Size | SHA-256 | MD5 |
| --- | --- | --- | --- |
| `sleeping-dogs-nx-v1.0.6.zip` | `92,968,143 B` (`88.66 MiB`) | `b9a23c962995f272a5bde9e9e65d4a61257391f1aab719e96981bd1e11572302` | `415c49c3ef3c92d83f75694403a3ce6a` |
| `Sleeping_Dogs-nx.nro` | `102,551,680 B` (`97.80 MiB`) | `7579627e35fe6e4a118195ace07d600f46eab03d24511e0a3cf28799c76734a1` | `ac5cfc3f9a040e78aa465a533ff4086d` |
| `Sleeping_Dogs-nx.toml` | `3,185 B` | `380fc8aba4fbb70444502f35b453fc5ad12d928f85ba586a6a141e07022ba8b6` | `7c9c0dbf4b10a636e8c13466fea2f3a1` |
| `deko3d_glsl.bin` | `35,505,120 B` (`33.86 MiB`) | `c9b9ae2f18475b40c94f971edd2888c7c4998bda5e4399cf84152e1b0e90b049` | `a9518de899d78ee95e1886ca107f840a` |
| `deko3d_shaders.bin` | `42,332,876 B` (`40.37 MiB`) | `8358b536b38951d1c075a8cbede05a51ba558d5d540216d2d2a02f3836ec7fc1` | `d220b07d51ca19a3cb646537697325d2` |
| `deko3d_shaders.bin.idx` | `133,440 B` (`0.13 MiB`) | `4b5b7b6632abc407bfc181f2cbfa0f6a3bc37c1242add899fdf50d0f7bca376c` | `5d7c53873b94a89ab8843bc300f28ed5` |

</div>

### Tested Base Executable (`game/`) & Required Title Update (`update/`)

<div align="center">

| File | Version / ID | Size | SHA-256 | MD5 |
| --- | --- | --- | --- | --- |
| `game/default.xex` | Base `0.0.0.12` (`53510811` / `6364795C`) | `16,691,200 B` (`15.92 MiB`) | `6fff15e8a7832cc4843bc8e3088af6c7662642283a2b41632ae608cb65978deb` | `3c5626daaf1ec2ce41234eda203aa891` |
| `update/tu0000000c_00000000` | Title Update 1 `0.0.1.12` (`53510811` / `6364795C`) | `17,059,840 B` (`16.27 MiB`) | `9473cf7a7fe04000fb5f4e17ccbb73f8a1c34575aef3fb0f1051311873c87889` | `df98376753e8f50e319afd82cc89381d` |

</div>

<details>
<summary><b>Tested Optional DLC (<code>dlc/</code>) Packages — All 26 Packs</b></summary>

<div align="center">

| File Name | Content Name | Size | SHA-256 | MD5 |
| --- | --- | --- | --- | --- |
| `dlc/1154900CB3705606E799F0DE3EC4D0BB554FF1A553` | The Movie Masters Pack | `246,935,552 B` (`235.50 MiB`) | `caa84d38218d7459d95c54313bb0cfe780ee2a77764f547a62f2a2d97a4ddc4f` | `769a4a8ebaed5fcfe0fa6ffe6ce698ec` |
| `dlc/1EDD7716FD4A59BD8B498BD6E7A62C1FDE2DA77A53` | The High Roller Pack | `26,603,520 B` (`25.37 MiB`) | `a732282cde1e876a5814b078894ad4c4259b8e6156564017e14a8c64de794524` | `24bf639fdf5400022fbc8d2b332d0dcc` |
| `dlc/23830BB112107B95E8129F8960E63B887866E72253` | The Law Enforcer Pack | `266,440,704 B` (`254.10 MiB`) | `308cf9994926de5a4a5ab52cd8b4e93f8d63b875d47131552929cc8f50eba947` | `48144167daf70cf874417b1590d67b64` |
| `dlc/3BAB526938AFAB95C642A14A603E594D5925E5BA53` | Retro Triad Pack | `34,521,088 B` (`32.92 MiB`) | `410643b128b07fd6a83f7b0ccc50164f0834b3e4b34fe025cb63b9c9d7c293f7` | `1ea5e155210162d2f4a51820d7dace85` |
| `dlc/3CF1B528DF54960E98A486D6F82CDD971D06A44453` | The Tactical Soldier Pack | `113,614,848 B` (`108.35 MiB`) | `576ae622b096dcf46c8dcfdc6d0ac895bf6331536eed2275a335f1fc63b6bb2b` | `8a935caa039ed70e63204bcd99b99622` |
| `dlc/500323E88DBDF1B7948F3B97FA0657B3622FF87553` | Top Dog Gold Pack | `26,603,520 B` (`25.37 MiB`) | `65615c7b5645e536e70713fe1d715278b19b59e26d1a53025f7d1205b39bcd30` | `1729e46e6edba15abcc25572b164471b` |
| `dlc/533B1EF8EF4FCEF4802B854929A935FE6922C0B453` | The Dragon Master Pack | `118,190,080 B` (`112.71 MiB`) | `e73d47031823439ddb76b3a752c678ba58770259f315ba4991c72e29ae92264a` | `4452aa71376245fcbb8c42e996e6ab82` |
| `dlc/6087B59DCC44035A6442D2BAE8B88D6F148A35D353` | Square Enix Character Pack | `817,577,984 B` (`779.70 MiB`) | `42f12dda20ff7107c4620a058482e9c22eb6644efdf4f32603ab5a195aa9aab9` | `36b1b9eead4414405f3be33ae32fd820` |
| `dlc/654CBB633755931D0A7C5B56D95340595249056553` | Gangland Style Pack | `704,663,552 B` (`672.02 MiB`) | `8efa5d58de7a806b295a917181199de19aa2d0d368ccd1603975cbb4f1845b97` | `61d6fc10c6d99f3d936749b68902f01a` |
| `dlc/79D92A40B281C7E4621EB0F7DB796F71A1E8563F53` | Nightmare In North Point Pack | `815,427,584 B` (`777.65 MiB`) | `cdd0956d706c59d03335cadf2bbaa8a2eba81557531f27e0ed27d56a12a193c9` | `baf0db85fdd00a23b678f9c44fa1c55d` |
| `dlc/86568734A80D3ED3E32DB9C2D2539E0123F24BD053` | The Community Gift Pack | `113,614,848 B` (`108.35 MiB`) | `06f7b91e24d02955a20c3bef4628cd5d7f2da0d017dd74d46c6c5bde00e4607e` | `def17e4e0b5e63e65495f12b308a1318` |
| `dlc/91BBD5641EA37BDC52F99BF069621D9ABB8A810153` | Top Dog Silver Pack | `26,603,520 B` (`25.37 MiB`) | `0c8ec495f00bb4bc1178d693669e9d3d953f46c4c4e21954fd52f6bc7669a5a9` | `33ddecdcbb9c8cdba9e50e6b514899de` |
| `dlc/95F0672F27631FC9A5526D0D1DE7BCE8A425898753` | Sleeping Dogs Martial Arts Pack | `57,344 B` (`0.05 MiB`) | `d7dfbbd8f5a1ff1984c4cd365876418507fa4a1e2753bfff171d2bcd89eb92e2` | `e2bdb0d0ffec7b839a4fc8168294cca3` |
| `dlc/96C7716F7DF59670A798BF29B6D6745798EA820053` | The Drunken Fist Pack | `115,183,616 B` (`109.85 MiB`) | `3fa14eb69f3699e46aa67fec7baffca871a432140331cc83d8820b3f896ae0dc` | `fabcd2987260ba117638ff9234575fd3` |
| `dlc/A582863C6FBDBA8ED48B63937CF3411AE76CCB8153` | The Red Envelope Pack | `76,673,024 B` (`73.12 MiB`) | `6ad885d3f6012f64fc77ce7f5da96ed12bd9341e78c43b22842ab99658c7de18` | `695b325fbfbb8ace40af0d3876352812` |
| `dlc/AB1F099BA652094BE5622BF429E9E3A1F4EA93F553` | The Ghost Pig Pack | `604,135,424 B` (`576.15 MiB`) | `41e35b78f72090080567065f88f7d90edacea5a2218dc44576fda677b320e121` | `dc7a7f6b24e2c74e9ce3712bff20cdcc` |
| `dlc/B5804A0638B43C0B932C46C1004887B2709D421053` | The Year of the Snake | `1,844,183,040 B` (`1758.75 MiB`) | `1374c4b916118b36a5ea9934130ea0bce68991cffe29792866513e4ef708b336` | `c5e602ed0146f88a5b8dc9140478bbfd` |
| `dlc/B61CBC4530BE7DAC88B7B49CB70E794DB4556E1953` | The Street Racer Pack | `113,614,848 B` (`108.35 MiB`) | `568bb15f6fd7e78e00bd8c8f1c90555220fc0cb24b183f51e83fff198fa01825` | `b291d38ec355c99fcd2857129f22f07a` |
| `dlc/BAF7A7B39D08D062439783FAEDB04594A31B58D453` | The Zodiac Tournament Pack | `1,409,679,360 B` (`1344.38 MiB`) | `3a8396bb322d8c74709eaea37dec60a9a00de71b0b43fdac6f9cbdc61fd83e40` | `823cfef9a5bd36382fb74de16b46cbf5` |
| `dlc/C99AF95A0FDE80896C496AD127F775629815BE9053` | Top Dog Diamond Pack - TEAMOZiE | `61,440 B` (`0.06 MiB`) | `48a3f9b63298f432e8f316fd5a738f385151ba7baecf89ca36f994c4ddf69623` | `647353088e7c75e72d57202ee6f2bca4` |
| `dlc/D5C0766CAB7353EC0D5C228A510E855577C13FBE53` | Sleeping Dogs GSP Pre-Order Pack | `57,344 B` (`0.05 MiB`) | `159ebb308ecdda5c467841fb70d8ee93cb57d6e77cbd16eeeaf32a390a28045d` | `4f5ac6683b37dd636ef9becdd374636f` |
| `dlc/DFE0C028C2C09F9E896DC8E4452697EACE0631F653` | The Monkey King Pack | `262,402,048 B` (`250.25 MiB`) | `3cfda8edb8e9a5cd79e87c19fff364df8361dd895f22d70650d526bc965198e9` | `46217cb948fd2c6f71bf5de36a5ca54a` |
| `dlc/E053721AEA649E37B7CF8C444F087EE1C94DE8E253` | The SWAT Pack | `115,183,616 B` (`109.85 MiB`) | `318da854854caf9051342c32b900a0be111c0363ded6cbda70ee8912426af517` | `cc10fd02c1c925fa2e141c44a3f2543a` |
| `dlc/EB6938CE155CB364C922265335D33EBB74267BD953` | Sleeping Dogs Police Protection Pack | `57,344 B` (`0.05 MiB`) | `cdd6a96befe2138b5e299c05a2092b7bc136bea57e825d2fad905a3f8a095438` | `0301c988ce12cfdc16488f25967351cc` |
| `dlc/F0A7D3FC3FBD4905111D7EE9D28F93E47A7DCDEC53` | The Screen Legends Pack | `115,183,616 B` (`109.85 MiB`) | `5c52ba741dee89439580a4aa2ae3ad4343c5d74ac7d664f41b29e85923e12a5d` | `fd3a8727e4ea1a759dab1ab50cdfe28e` |
| `dlc/F2A38609179D32305607F3DA38BE16D3405B617D53` | The Wheels of Fury Pack | `1,564,176,384 B` (`1491.71 MiB`) | `7f142948b6c0813c3599c7bbe8ef7e4b3ce0a25b7075481ae6073b1c4bb7e5dc` | `eee3bc8b9c88af9ded7414b7a7e35246` |

</div>

</details>

---

## Controls

By default (`input_xbox_layout = false`), face buttons match printed Nintendo Switch letters (**A↔B**, **X↔Y**). Setting `input_xbox_layout = true` in `Sleeping_Dogs-nx.toml` switches back to Xbox 360 positional mapping:

<div align="center">

| Switch Physical Button | Xbox 360 (`input_xbox_layout = false`, Default) | Xbox 360 (`input_xbox_layout = true`) |
| --- | --- | --- |
| **A** (right) | **A** | **B** |
| **B** (bottom) | **B** | **A** |
| **X** (top) | **X** | **Y** |
| **Y** (left) | **Y** | **X** |
| **R / L** | **RB / LB** | **RB / LB** |
| **ZR / ZL** | **RT / LT** | **RT / LT** |
| **+** / **−** | **Start** / **Back** | **Start** / **Back** |
| **+ and − together** | Open / Close In-Game Settings Menu | Open / Close In-Game Settings Menu |

</div>

---

## In-Game Settings Menu

Press **`+` and `−` together** at any time during gameplay (or use touch navigation) to open the **Settings Menu**. Game input is automatically paused while the menu is open, and any changes you make are saved back to `Sleeping_Dogs-nx.toml`.

- **Navigation:** `D-Pad / Left Stick` = Select option, `Left / Right` or `A / B` = Change value, `L / R` = Switch tabs (`Settings`, `Achievements`, `P1–P4 Controls`), `+` = Save & Close.
- **Available In-Game Options:**
  - **Display & Scaling:** `Handheld Resolution` / `Docked Resolution` (`480p`–`720p`), `Dynamic Resolution`, `MSAA`, `SMAA`, `Framerate Cap` (`Off`, `30`, `40`, `45`, `60`), `Show FPS` (`banjo_show_fps`).
  - **Shadow & Camera Controls:** `Env Shadow Resolution` (`0.25x`–`1.33x`), `Char/NPC Shadow Resolution` (`0.25x`–`1.33x`), `Shadow Cascades` (`Off` / `1` / `2` / `3`), `Shadow Distance` (`25%`–`150%`), `Field of View Offset` (`-15` to `+30 deg`), `Draw Distance` (`35%`–`150%`).
  - **World & Post-FX:** `Pedestrian Density` (`0%`–`125%`), `Traffic Density` (`0%`–`100%`), `SSAO`, `Sky Occlusion`, `Planar Reflections`, `Realtime EnvMap Updates`, `Light Shafts`, `Motion Blur`, `Depth of Field`, `Built-in FXAA`, `Hardware sRGB`, `Anisotropy Cap`, `Handheld GPU Boost`.

<details>
<summary><b>Default Release Settings in <code>Sleeping_Dogs-nx.toml</code> (v1.0.5 / v1.0.6)</b></summary>

| Setting | Release Default | Description |
| --- | --- | --- |
| `msaa_level` / `banjo_renut_smaa` | `1` / `true` | SMAA post-process anti-aliasing enabled, hardware MSAA off |
| `banjo_renut_render_height_handheld` / `docked` | `720` | Native 720p internal rendering (`banjo_renut_dynamic_resolution_handheld = false`) |
| `renut_vsync` / `frame_cap` | `false` / `"Off"` | Avoids 60 Hz 2-vblank (`33.3 ms`) quantization on Switch `nvflinger` |
| `sd_shadow_cascades` / `sd_shadow_distance` | `2` / `25` | Balanced 2 sun shadow cascades at `25%` range (live adjustable up to `3` / `150%`) |
| `sd_env_shadow_scale` / `sd_char_shadow_scale` | `"0.5x"` | Half-resolution shadow maps (`0.25x`–`1.33x` adjustable live on Switch) |
| `sd_ssao` / `sd_sky_occlusion` / `sd_planar_reflections` | `true` | Ambient occlusion, sky occlusion, and wet-road planar reflections enabled |
| `sd_envmap_updates` / `sd_light_shafts` / `sd_dof` / `sd_builtin_fxaa` | `true` | Real-time cubemaps, god rays, depth of field, and built-in FXAA enabled |
| `sd_motion_blur` | `false` | Motion blur disabled by default for cleaner visuals |
| `sd_draw_distance` / `sd_ped_density` / `sd_traffic_density` | `50` / `50` / `50` | Balanced `50%` draw distance, pedestrian, and traffic density |
| `sasrt_dedicated_targets` | `false` | Pooled render targets (eliminates world-entry `dkMemBlockCreate` stutters) |
| `dlc_enabled` | `true` | Enables installed DLC packages (`DLC.xml` + `DLC2.xml`) |
| `input_xbox_layout` | `false` | Printed Nintendo Switch button labels (`A↔B, X↔Y`) |
| `banjo_show_fps` | `true` | Lightweight corner FPS & CPU/GPU frame time display (toggleable in `+` + `−`) |
| `log_level` / `log_file_writer` | `"warn"` / `false` | Minimal release logging to prevent SD card I/O hitches |

</details>

---

## Performance, Clocks & Recommended Overclock

> [!IMPORTANT]
> **Recommended Overclock for Stable Gameplay (`v1.0.6` Default `Sleeping_Dogs-nx.toml` Preset):**
> - **CPU:** **`1428 MHz`**
> - **GPU:** **`460 MHz`**
> - **RAM:** **`1330 MHz`**

Benchmark reference measured directly on Nintendo Switch hardware (`v1.0.2`, open-world Hong Kong gameplay):

<div align="center">

| Profile / Preset | Clock Speeds (`CPU / GPU / RAM`) | Measured Performance | Notes |
| --- | --- | --- | --- |
| **Recommended Stable Profile (`v1.0.6` Default `Sleeping_Dogs-nx.toml`)** *(720p SMAA, 2 cascades @ `25%`, `0.5x` shadows, `50%` world density)* | **`CPU 1428 MHz` / `GPU 460 MHz` / `RAM 1330 MHz`** | **Stable smooth gameplay** | Recommended everyday `sys-clk` / `Horizon OC` clocks |
| **Reference `v1.0.2` Light CPU OC** *(2 cascades, `0.67x` shadows, heavy post-FX off)* | **`1224 / 460.8 / 1331.2 MHz`** | **`~31.4 FPS` avg** (`31.6 FPS` steady, **`37.6 FPS` peak**) | **`+39%` vs `v1.0.1`** (`22.6 FPS` → `31.4 FPS`, `0/s` ObjectTable contention) |
| **Full Stock Xbox 360 720p** *(SSAO, Planar Refl, 3 cascades, `1.0x` shadows)* | **Stock Handheld (`1020 / 460.8 [APM] / 1331.2 MHz`)** | **~18–22 FPS** | Heavy GPU + CPU stock preset |
| **Balanced Stock Clocks** *(switch to `540p`, `0.5x` shadows, `1` cascade via `+` + `−`)* | **Stock Handheld (`1020 / 460.8 [APM] / 1331.2 MHz`)** | **~30+ FPS smooth** | No overclock required |
| **Full Stock Xbox 360 720p Quality (Heavy OC)** | **`CPU 1581–1785 MHz` / `GPU 614.4–768 MHz` / `RAM 1600+ MHz`** | **Stable 30 FPS** with full `100%` density & `1.0x` shadows | Recommended docked or on charger |

</div>

- **Recommended `sys-clk` / `Horizon OC` clocks for stable play:** **`CPU 1428 MHz` / `GPU 460 MHz` / `RAM 1330 MHz`** paired with the default `Sleeping_Dogs-nx.toml` preset (`frame_cap = "30"` optional for flat `33.3 ms` frame pacing).
- You can also tune `Draw Distance`, `Pedestrian Density`, `Traffic Density`, `Shadow Cascades`, `Shadow Resolution` (`0.25x`–`1.33x`), and post-FX toggles live via the **`+` + `−`** menu.

> [!NOTE]
> **What's New in `v1.0.6`:**
> - **Switch Priority-Inversion & Futex Deadlock Hardening:**
>   - Added bounded Horizon sleep backoff (`100 µs` after `16` spins) in `xeKeKfAcquireSpinLock` (`xboxkrnl_threading.cpp`) and bounded rapid yield bursts (`256` consecutive yields) for `switch_yield_backoff_exempt` threads (`Main XThread`, `main`) in `MaybeYield` (`threading_posix.cpp`), preventing `0x38` threads from starving `0x3A`/`0x3B` lock holders on Horizon cores.
>   - Replaced the infinite `-1` wait in the Switch `X_RTL_CRITICAL_SECTION` direct-futex loop (`xboxkrnl_rtl.cpp`) with a `100 ms` safety timeout, loop re-check for `kXObjSignature` fallback, and explicit `RexSwitchWakeAddress(..., -1)` wakeup on transition.
>   - Ordered `PosixCondition<Mutant>` ownership transitions cleanly under `#if defined(__SWITCH__)` (`threading_posix.cpp`).
> - **Zero-Overhead Stall Watchdog Default (`banjo_stall_watch_seconds = 5`):** Enabled lightweight 5-second stall diagnostics in `app/sleeping_dogs_switch_defaults.toml` (`banjo_stall_watch_waits = false`) so normal play keeps zero wait-tracking overhead while any freeze > 5 s automatically logs thread states and callstacks to `logs/rex/banjo_profiler.log`.
> - *(`Sleeping_Dogs-nx.toml` player settings remain unchanged from `v1.0.5`.)*
>
> **Includes All `v1.0.5` Fixes:**
> - **Vehicle Chase Visibility Fix (`"DON'T LOSE YOUR TARGET"`):** Replaced the unimplemented Xbox 360 D3D occlusion query coroutine (`_async_is_target_occluded` / `sub_82726F48`) with a Switch-only 5-point camera silhouette async Havok raycast batch (`sleeping_dogs_chase_occlusion.h`, layer `18`). Prevents false failure countdowns while trailing targets behind traffic at ~80 m while still counting down when the target goes behind solid buildings/walls.
> - **Earlier Freeze & Contention Fixes:** Bounded critical-section stale waits (`expected != 0u`), added Horizon yield/sleep backoff in `ObjectTable::ScopedTableWriteLock`, pinned `RumbleSender` off Core `0` onto Core `2`, and tuned `XThread` / `HavokWorker` thread priorities (`0x3A`).
> - **Dynamic Resolution Texture Flicker, Shadow Scaling (`0.25x`–`1.33x`), & Audio DSP NaN Safety:** Viewport/sampler `RenderScale` keys, `D3DFMT_D24FS8` + `0.25x` shadows (`uam110-sw8-bnx5`), and `switch_vexptefp.h` NaN safety.
> - **Opening Chase Scene:** The opening chase sequence at the start of the game is heavier than open-world free roam; running the recommended clocks (`1428 MHz CPU / 460 MHz GPU / 1330 MHz RAM`) is advised for smoother play.

> [!CAUTION]
> Overclocking pushes the console beyond stock specifications and you do so at your own risk. Monitor temperatures and keep backups before changing system clocks.

Community guides:
- **[How to get 60 FPS](https://rentry.org/howtoget60fps)**: tools and setup (`Horizon OC`, `Ultrahand`, `Status Monitor`).
- **[Mariko guide](https://rentry.co/mariko)**: Switch V2, Lite, and OLED.
- **[Erista guide](https://rentry.co/erista)**: original 2017 Switch.

---

## How it works

- **Static recompilation, not emulation.** [ReXGlue](https://github.com/rexglue/rexglue-sdk) translates PowerPC functions from `default.xex` + TU1 `default.xexp` (`0.0.1.12`) to C++, compiled to AArch64 with LTO, **759** localized in-place hot copies (`app/src/cpu/hot/localized_bulk.txt`), **249** functions placed in `.text.hot`, **19** hand-written ARM64 NEON/native kernels (`app/src/cpu/hot/banjo_hand_natives.h`): `XDK memcpy/memset/exp`, 3D atmospheric fog LUT (`sub_82700BE0`), Hi-Z software rasterizer (`sub_82870D58`), frustum & Hi-Z culler (`sub_8233EB80`), AABB frustum/LOD projection (`sub_822730E8`), tile culler (`sub_82704B70`), transform hierarchy (`sub_8226D480`), 40-bit quaternion unpacker (`sub_828AD3A0`), QCMP LZSS decompressor (`sub_8231D750`), Wwise Vorbis IMDCT/overlap-add/pitch/Huffman (`sub_82B3F3F8`, `sub_82B40278`, `sub_82B0F300`, `sub_82B43B40`), and 3 chunked vertex skinning variants (`sub_826F72A0`, `sub_826F7B88`, `sub_82335880`), paired with lock-free atomic `ObjectTable`/`WaitAny` and `BaseHeap::QueryProtect` paths, NaN-safe audio downmix, and Horizon futex sync.
- **Native deko3d Xenos renderer.** Xbox 360 D3D9 command streams run natively on the Switch Maxwell GPU via Renut's renderer and [plume](https://github.com/renderbag/plume)'s deko3d backend, featuring `RG11B10` EDRAM HDR, EDRAM depth restore & multi-mip resolves, shadow depth-strip handover, `tex2Dbias` LOD fixes, pooled render targets (`sasrt_dedicated_targets = false`), and GPU/CPU skinning VB coherency tracking.
- **Precompiled shader cache.** **19,423** translated GLSL shaders (`deko3d_glsl.bin`) and **8,335** precompiled Maxwell DKSH binaries (`deko3d_shaders.bin` + `.idx`) prevent gameplay shader-compilation hitches.
- **Built-in Switch UX.** 3-second embedded startup splash (`startup.png`), automatic raw STFS Title Update (`tu0000000c_00000000`) & 26-DLC installer (`installer.jpg`, `sd_startup_overlay.cpp`) with automatic raw-file cleanup, UTF-8 NACP metadata, printed Switch A/B/X/Y mapping, and live `+` + `−` settings menu (`sleeping_dogs_graphics.cpp`).

---

## Build

Requires Windows, LLVM/Clang and Visual Studio Build Tools for host tooling (`rexglue.exe`); devkitA64, libnx, and deko3d from [devkitPro](https://devkitpro.org) for the Switch target; Python 3; and your own legally dumped Xbox 360 copy of *Sleeping Dogs* plus Title Update 1 (`default.xex` + `default.xexp`).

<div align="center">

| Folder | Contents |
| --- | --- |
| `app/` | Game layer (`sleeping_dogs_graphics.cpp`, `sd_startup_overlay.cpp`), ARM64 NEON natives (`app/src/cpu/hot`), Renut deko3d renderer (`app/src/renut_engine/gpu`), CMake project |
| `sdk/` | ReXGlue SDK with Nintendo Switch Horizon OS layer, XMA audio decoder, XEX patch loader, STFS/VFS layer, and ImGui PNG/JPEG UI support |
| `tools/` | Post-codegen optimization scripts, shader GLSL/DKSH extraction & variant cache builders |
| `dist/` | Default Switch runtime configuration (`dist/switch/Sleeping_Dogs-nx/Sleeping_Dogs-nx.toml`) |
| `docs/` | Technical documentation and porting guides |

</div>

---

## Contributors

- **[BanhMi93P](https://github.com/BanhMi93P)**
- **[ChanseyIsTheBest](https://github.com/ChanseyIsTheBest)**

*(Full commit breakdown: [Contributors Graph](https://github.com/BanhMi93P/sleeping-dogs-nx/graphs/contributors). Original game by United Front Games / Square Enix. Upstream open-source libraries & notices are listed in [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).)*

---

## Legal

No affiliation with Square Enix, United Front Games, Microsoft, or Nintendo. "Sleeping Dogs" is a trademark of Square Enix Ltd. This repository contains no assets or program code from the original game. Users must provide their own legally obtained copy of the Xbox 360 game and Title Update 1. Running homebrew requires custom firmware — proceed at your own risk.

Source code is provided under the GPL-3.0 License (see [LICENSE](LICENSE)). The SDK retains its BSD-3-Clause license (see [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)).
