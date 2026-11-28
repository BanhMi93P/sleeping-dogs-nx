# app

The game layer and the renderer of **Sleeping Dogs (`Sleeping_Dogs-nx`)**. Built on `renut_nx_ultimate_base`. You need
your own legally obtained Xbox 360 copy of *Sleeping Dogs* (`default.xex`) plus Title Update 1 (`default.xexp`, version
`0.0.1.12`) placed in `app/assets/` before building locally.

| Path | What it is |
| --- | --- |
| `renut_manifest.toml` | The code generator's config for Sleeping Dogs TU1 (`0.0.1.12`) |
| `src/renut_engine/gpu` | Renut, reNut's Direct3D-level renderer, on plume's Vulkan (PC) and deko3d (Switch) back ends |
| `src/cpu/hot` | Hand-written ARM64 NEON kernels (`banjo_hand_natives.h`) and localized hot-function lists (`hand.txt`, `localized.txt`, `localized_bulk.txt`) |
| `src/sleeping_dogs_graphics.cpp` | Live graphics, shadow, FOV, draw distance & density hooks and `+` + `-` in-game settings rows |
| `src/sd_startup_overlay.{h,cpp}` | Embedded 3-second `startup.png` splash and automatic `installer.jpg` Update/DLC STFS installer |
| `sleeping_dogs_switch*.toml` | Built-in Switch defaults and released `Sleeping_Dogs-nx.toml` player settings |
| `thirdparty/reblue-XenosRecomp` | The Xenos shader translator (Renut's fork, with `tex2Dbias` and Switch fixes) |
| `thirdparty/plume` | plume, the render back ends |
| `generated/` | The code generated from your own copy of the game (never committed) |

## reNut

Renut started as [reNut](https://github.com/masterspike52/reNut), the Banjo-Kazooie: Nuts & Bolts recompilation by
masterspike52, made with the [ReXGlue SDK](https://github.com/rexglue/rexglue-sdk); its renderer is reused here with its
author's permission. reNut's own credits:

- the [ReXGlue team](https://github.com/rexglue/rexglue-sdk), for the ReXGlue SDK, and the ReXGlue SDK Discord, for the
  information they shared;
- SolarCookies, for the mid-asm hooks, the CRT functions and the reNut Launcher;
- ValcomDrifty, for the reNut logo;
- OlieGamerTV, for the information and documentation on Nuts & Bolts.

reNut's questions go to its Discord: https://discord.gg/D5Bz2ZsHdY.
