# Changes in this fork (Tetracell/next-ray-engine)

This fork follows [Ozicom23/next-ray-engine](https://github.com/Ozicom23/next-ray-engine) **v0.3.0** (`1206b765`, DX11
only). The fork's earlier work (a DX12 and neXt-Ray upscaler era branch from `d67044cf6`) is the fork's master before
this rebase (`73c4675c`); most of it is now upstream or no longer applies, since v0.3.0 removed the DX12 renderer and neXt-Ray's
own upscaler (Screen Space Shaders 24 upscales instead).

Changes on top of v0.3.0:

- **Sampler states keep the previous variant across anisotropy and mip bias switches** (after
  [brodrigz/xray-monolith](https://github.com/brodrigz/xray-monolith) `777c5220d`).

## Credits and licenses

This fork is Tom's own testing build. Most of what it adds on top of Ozicom23's neXt-Ray comes from other X-Ray engine
projects. Every pulled commit keeps its original author in the git history, and cherry-picks name the source commit
(`cherry picked from commit ...`). Thanks to:

- **[Ozicom23/next-ray-engine](https://github.com/Ozicom23/next-ray-engine)** (neXt-Ray), by Ozicom23: the base of this
  fork, v0.3.0. Support Ozicom23 on [Ko-fi](https://ko-fi.com/ozicom23).
- **[themrdemonized/xray-monolith](https://github.com/themrdemonized/xray-monolith)** (Modded Exes), by themrdemonized
  and its contributors: the engine neXt-Ray is built on, plus fixes cherry-picked from its `dev` branch. Authors of the
  picked commits: themrdemonized (memory leak fixes, CPU topology and affinity, deferred scheduler budget, footsteps
  script fix), TheLostInPlace (grass cache and fast details update fixes, PDA news crash, the wallmark series, HUD
  reload and inventory slot crashes, particle and decal hangs, phase_hdao and culling mask fixes), NLTP_ASHES
  (CUISequencer use after free), DarkSunRise (DLTX table memory), vacwave (framerate dependent weapon RPM), Vlasov Viktor
  (DX11 model pool clear at level teardown), Dan Beste (wire crosshair vertices) and Devin Horowitz (alife register and
  NPC enemy takeover crashes).
- **[2048khz-gachi-rmx/next-ray-engine](https://github.com/2048khz-gachi-rmx/next-ray-engine)**, by 2048khz-gachi-rmx:
  load time work (model decoding on worker threads, motion set locking, prefetch, patrol paths, ini and file listing
  speedups), the physics contact crash fix, LuaJIT GC fixes and the `_g` script alias.
- **[CnRJay/NextRay-Engine](https://github.com/CnRJay/NextRay-Engine)**, by CnRJay: 13 physics, HUD, A-Life, xrCore and
  weapon RPM fixes (cherry-picked), and four crash and freeze fixes ported by hand (script wallmarks, HUD sound alias,
  script sound one-shots, memory stats).
- **[brodrigz/xray-monolith](https://github.com/brodrigz/xray-monolith)**, by brodrigz: the sampler state fix
  (`777c5220d`), reimplemented here.
- **[Intel HybridDetect](https://github.com/GameTechDev/HybridDetect)**, by Intel Corporation (MIT license): the CPU
  topology detection that came with themrdemonized's affinity change. Its license is in
  [`src/3rd party/HybridDetect/LICENSE.md`](src/3rd%20party/HybridDetect/LICENSE.md).

All of the engine projects above use the same GSC Game World source license as this fork ([License.txt](License.txt)):
the source and binaries may be shared only with that license notice kept, and never for commercial purposes. This fork
keeps it unchanged, and release zips ship it (with the HybridDetect notice) in
`bin\neXt-Ray licenses`. Third-party libraries in `src/3rd party` keep their own
licenses.

Everything below the line is Ozicom23's README, unedited.

---

<p align="center"><img src="docs/splash.png" width="500" alt="neXt-Ray x64"></p>

<p align="center"><a href="https://ko-fi.com/ozicom23"><img src="https://ko-fi.com/img/githubbutton_sm.svg" alt="Support me on Ko-fi"></a></p>

# neXt-Ray Engine

neXt-Ray is a new engine for S.T.A.L.K.E.R. Anomaly and [G.A.M.M.A.](https://github.com/Grokitach/Stalker_GAMMA)
It replaces the game's exes and leaves your modlist as it is. You get more fps, fewer stutters, faster loading and
lower memory use.

It is built on [Modded Exes](https://github.com/themrdemonized/xray-monolith) by themrdemonized, the engine GAMMA
ships with, so everything Modded Exes has is still here. neXt-Ray 0.3.0 is based on the Modded Exes of GAMMA 0.9.5.1
with Screen Space Shaders 24 (branch `dev-mt`, commit
[`f72d391f`](https://github.com/themrdemonized/xray-monolith/commit/f72d391f2b3c4de8e8013470dc0ae9ecc888f062),
15 December 2026).

## Compatibility

- **Mods** (scripts, configs, textures, shaders): anything that works with GAMMA should work with neXt-Ray, since it
  is the same game with a different engine.
- **Mods that ship their own exes** (for example xrRazom co-op): these won't work. They need their own engine, and
  installing them would replace neXt-Ray.

## Install

neXt-Ray 0.3.0 needs GAMMA 0.9.5.1 with Screen Space Shaders 24, as the GAMMA launcher installs it since
14 December 2026. On the Steam Deck or a Mac, follow the
[Steam Deck guide](docs/steam-deck/README.md) or the [Mac guide](docs/mac/README.md) instead (GAMMA and neXt-Ray from
scratch).

1. Download the latest zip from [Releases](../../releases).
2. Move two things out of your `Anomaly` folder into a backup folder outside it: `bin\AnomalyDX11AVX.exe` and the
   `gamedata` folder. GAMMA keeps its engine's scripts and shaders loose in `gamedata`, and loose files override
   neXt-Ray's.
3. Extract the zip into your `Anomaly` folder. It adds `bin\AnomalyDX11AVX.exe`, Streamline's DLLs, a newer
   `d3dcompiler_47.dll` and the engine's gamedata (`db\mods\00_modded_exes_gamedata.db0`).
4. Start `Anomaly (DX11-AVX)` from Mod Organizer, as before.

Your saves, settings and modlist stay as they are. Only AVX exes are included.

**After a GAMMA update:** it can put GAMMA's own engine and its `gamedata` folder back. Move the new `gamedata` folder
into your backup (replacing the older one) and do step 3 again.

**Uninstall:** delete `db\mods\00_modded_exes_gamedata.db0`, then put the backed-up exe and `gamedata` folder back.

neXt-Ray is not part of GAMMA: please don't report its problems to GAMMA's support, open an issue here instead.

## Features

### More fps, smoother frames
<p align="center"><img src="docs/img/engine_comparison.png" width="900" alt="The same place on GAMMA's engine and on neXt-Ray, with the performance overlay of each"></p>

Same place, settings and machine (1720x1046, full textures, no upscaler), GAMMA 0.9.5.1's engine against neXt-Ray,
averages of 7 screenshots over 30 s:

| | GAMMA engine | neXt-Ray | |
|---|---|---|---|
| FPS | 77 | 93 | +21% |
| 1% low FPS | 60 | 77 | +28% |
| CPU time per frame | 9.36 ms | 8.07 ms | -14% |
| Draw calls | 3900 | 2485 | -36% |
| VRAM | 10.94 GB | 3.36 GB | -69% |

GPU occlusion culling, tree batching, cached shadows, multithreaded culling, A-Life work spread over several frames,
background Lua garbage collection and a faster LuaJIT. The heaviest scripts and shaders of GAMMA's mods run cheaper
versions, without touching the mods' files. The picture stays the same.

### A third of the video memory
Textures load at full size only when they are drawn, and the sky textures of GAMMA's weathers (about 4 GB, every
weather and hour) only when the weather needs them. Above that's 3.36 GB instead of 10.94 GB. On the Steam Deck it
decides whether the game runs at all: with full textures GAMMA's engine fills the Deck's memory while loading a save.
Both are also offered to Modded Exes
([pull request](https://github.com/themrdemonized/xray-monolith/pull/956)).

### Faster loading and level transitions
<p align="center"><a href="docs/img/transition_comparison.mp4"><img src="docs/img/transition_comparison.gif" width="720" alt="The same level transition on GAMMA's engine and on neXt-Ray"></a></p>

Level transitions fade to black instead of a loading screen and take about a third of the time: 9 s instead of 25 s
from Army Warehouses to Garbage. Loading a save from the game's start: 36 s instead of 51 s. Both with GAMMA 0.9.5.1
on the same machine, medians of 3 to 5 runs. The video above is from an older version (GAMMA 0.9.5).

### Steam Deck
<p align="center"><a href="https://www.youtube.com/watch?v=iWOeuRe3ifY"><img src="docs/img/steam_deck_video.jpg" width="720" alt="Video: STALKER GAMMA with neXt-Ray on a Steam Deck (opens on YouTube)"></a></p>

The video is from an older version (GAMMA 0.9.5). Full textures fit, see above. The Steam Deck preset (Options > Video >
Advanced) lowers the settings whose loss is hard to see on the 800p screen; turning it off puts your values back. It
is being reworked for GAMMA 0.9.5.1 (Screen Space Shaders 24). Setup: the [Steam Deck guide](docs/steam-deck/README.md).

### Performance overlay
<p align="center"><img src="docs/img/performance_overlay.png" width="720" alt="The detailed performance overlay: FPS, frame times, CPU, GPU and memory, the GPU passes, the Lua time of each mod and script loading times"></p>

FPS, frame times, CPU and GPU time and video memory (`perf_overlay compact`, `graph` or `detailed` in the console).
`perf_overlay_mods` adds the Lua time of each mod per frame and how long each took to load.

### Upscaling
neXt-Ray's own upscaler was dropped: Screen Space Shaders 24 has FSR 3 and DLSS built in
(MCM > Screen Space Shaders > Upscalers). For DLSS on Linux (Proton), add `PROTON_ENABLE_NVAPI=1 %command%` to the
game's Steam launch options.

### Gamepad (in progress)
Every button can be rebound in Options > Modded Exes > Controls > Gamepad.

<p align="center"><img src="docs/img/gamepad_wheel.png" width="720" alt="The radial wheel in game: weapon and device slots around the ring, mod actions on the buttons listed beside it"></p>

<p align="center"><img src="docs/img/gamepad_controls.png" width="900" alt="The default gamepad layout: what each button does pressed, held, tapped twice and with LT held, and the controls in menus"></p>

## More
- [Features](docs/FEATURES.md): the full list, with console commands and defaults
- [Steam Deck guide](docs/steam-deck/README.md), [Mac guide](docs/mac/README.md)

## License

The X-Ray engine source is GSC Game World's, under its [license](License.txt): non-commercial use only. Third-party
code keeps its own license (`src/3rd party`).
