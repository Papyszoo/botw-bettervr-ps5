# Findings, 2026-11-01

What was checked in the code before this repo was set up. "Checked" means it was read in the
source or built. Nothing here has been run on a console.

## PS5-ECAM (this repo's base)

- **Base:** this repo starts from premohq/PS5-ECAM `269e273` (2026-10-31). The `upstream` branch
  tracks that.
- **Cemu version:** Cemu is pinned to cemu-project/Cemu `cc6fea12` (2026-10-04). That pin already
  includes Exzap's June 2026 Latte/Vulkan CPU-side optimizations ("widen conditions for fast draw
  mode", "incremental state update checking"). Exzap's fork has 10 newer commits (2026-10-28), all
  of them fixes, not speedups.
- **Build:** Ubuntu 24.04, clang-18. All pinned dependencies are git repos or release assets on
  GitHub (`tools/deps.json`). The Vulkan driver is Mihawk's RADV port, linked into the app.
- **Vulkan entry points:** `port/cemu/VulkanPS5.cpp` says the driver's `vkGetInstanceProcAddr`
  stands in for a loader. Cemu gets every Vulkan function through `PS5_VulkanGetGlobalProc`, which
  makes it one place to hand out wrapped functions in place of BetterVR's Vulkan layer.
- **Existing present-time hooks:** PS5-ECAM already hooks presentation for frame generation
  (MihawkGen) and ReShade (`patches/cemu/0042`, `0043`, `0047`, `port/cemu/FrameGenPS5.*`,
  `ReShadePS5.*`). Both must be off in VR.
- **App basics:** title ID PPSA99360 (`sce_sys/param.json`, `tools/package.sh`, `Makefile`). The
  boot log is `/data/ps5cemu/logs/boot.log`.
- **BotW status:** v208 is "Playable, about 60 fps at 1440p" (`docs/COMPATIBILITY.md`). Recent
  releases say it holds 60 at 4K more often.

## BetterVR upstream (Crementif/BotW-BetterVR)

- **Version and licence:** 0.9.23 = `main` = `2e06b31` (2026-08-24). MIT.
- **Size:** about 24.5k lines of its own source plus 2.1k in the Windows launcher.
  - Game hooks (camera, controls, bow, weapons, skeleton, entity controller): about 10.8k lines,
    essentially no Windows API.
  - Graphic pack `resources/BreathOfTheWild_BetterVR`: 32 PowerPC `.asm` patch files, about 8.7k
    lines. It needs the FPS++ graphic pack.
  - Rendering and OpenXR (`src/rendering/*`): about 4.8k lines. This is where Windows lives.
- **Connection to Cemu** (`src/hooking/cemu_hooks.h`): `GetProcAddress` on the Cemu module for
  `gameMeta_getTitleId`, `memory_getBase` and `osLib_registerHLEFunction`, then 74
  `osLib_registerHLEFunction("coreinit", "hook_…")` calls. It accepts title IDs
  00050000-101C9300/9400/9500.
- **Vulkan layer** (vkroots, `src/hooking/layer.cpp`):
  - Instance-level overrides: CreateInstance, EnumeratePhysicalDevices,
    GetPhysicalDeviceProperties, GetPhysicalDeviceQueueFamilyProperties, CreateDevice,
    DestroyInstance.
  - Device-level overrides: CreateImage, DestroyImage, CmdClearColorImage,
    CmdClearDepthStencilImage, CreateSwapchainKHR, QueuePresentKHR, QueueSubmit, DestroyDevice.
  - Frame capture works through the clear-image hooks (`src/hooking/framebuffer.cpp`).
- **D3D12 is still in use:** the 0.9.21 release notes say BetterVR "gets rid of D3D12 and only
  uses Vulkan now", but the public 0.9.23 code still creates its OpenXR session with
  `XrGraphicsBindingD3D12KHR` (`src/instance.h`). It also shares textures and fences with Vulkan
  through Win32 handles (`src/rendering/texture.cpp`). If a Vulkan-only upstream appears, compare
  it with the Linux backend.
- **Stereo rewrite:** the 0.9.21 notes describe the new stereo rendering as 10–30% faster.

## Linux backend (`patches/bettervr/0001-*.patch`)

- **Origin:** asingleoat/BotW-BetterVR-Linux `linux-port` (2026-05-28), merged into upstream 0.9.23
  using the conflict-resolution and post-merge patches from mitch030504/BotW-BetterVR-Linux
  `integration/upstream-0.9.23` (2026-09-30). That fork's CI never committed the merged result. It
  was reproduced here, and every hunk applied cleanly.
- **Build check:** compiles with clang 18 on Ubuntu 24.04 into `libBetterVR_Layer.so` with no
  errors. The dependencies were OpenXR-SDK 1.1.49 headers, glm 1.0.1, Vulkan-Headers 1.4.328,
  imgui 1.91.9 and implot 0.16, built as small shims rather than via vcpkg. Not run on a headset.
- **Main pieces:**
  - `src/rendering/renderer_vulkan.cpp` (about 2.2k lines)
  - `src/hooking/layer_linux.*`
  - D3D12 code behind `_WIN32`
- **Requirements:**
  - It requests `XR_KHR_vulkan_enable` and `XR_KHR_composition_layer_depth`, the latter
    unconditionally.
  - It asks for 2 extra queues: queue 0 for Cemu, 1 for the OpenXR runtime, 2 for its copies,
    synchronised with a timeline semaphore.
  - It expects Cemu to export the hook symbols (`DLLEXPORT` as visibility default plus
    `--export-dynamic`). Not needed when built into Cemu.
- **Status doc** (`LINUX_PORT_STATUS.md`, 2026-05-27), with SteamVR on Linux and NVIDIA:
  - **Working:** stereo, head tracking, HUD, menus, depth composition, late-latched pose, and an
    async submit thread that re-presents at the headset's refresh rate.
  - **Open:** a SteamVR compositor hang on NVIDIA, being watched.
  - **Untested:** whether the Linux capture path works with the 0.9.21 stereo rewrite. It was
    written against the older capture flow.

## PS5XR (theghostonline/HLA-PSVR2, `ps5xr/`)

- **Licence and firmware:** GPL-3.0. The files are `runtime/src/{ps5xr_host.h, psvr2.c, psvr2.h,
  vr_exports_1360.h, xr_debug.c, xr_exports.c, xr_input.c, xr_instance.c, xr_internal.h, xr_log.*,
  xr_session.c, xr_vulkan.c}`, `third_party/openxr/include/openxr` and `tools`.
  `vr_exports_1360.h` ties it to firmware 13.60.
- **Extensions advertised** (`xr_instance.c`, `kExtensions`): `XR_KHR_vulkan_enable2`,
  `XR_KHR_vulkan_enable`, `XR_KHR_convert_timespec_time`, `XR_EXT_local_floor`,
  `XR_FB_display_refresh_rate`, `XR_EXT_debug_utils`. Any other extension is rejected at
  `xrCreateInstance`. No depth layer, no D3D, no Win32 time.
- **Vulkan side** (`xr_vulkan.c`):
  - Uses the application's own instance, device and queue.
  - Swapchain images are device-local.
  - On submit it copies both eyes side by side into one of three host-visible buffers on the app's
    queue, then hands the buffer to Hmd2's reprojection with the render pose.
  - Formats: RGBA/BGRA in sRGB and UNORM, A2B10G10R10, R16G16B16A16_SFLOAT, plus depth formats.
- **Unconfirmed:** which interaction profiles it accepts. HLA-PSVR2 maps the Sense controllers to
  the Oculus Touch layout (through OpenComposite).
- **Not reachable from cloud sessions:** `git clone https://theghostonline.dev/...` gets a 403 from
  the egress proxy.

## photo-splat-vr's hmd2 (Patryk's own, `third_party/hmd2/`)

- **Source:** Papyszoo/photo-splat-vr `eddd5b7` (v0.1.1, 2026-10-27), `platform/ps5/hmd2/`.
  GPL-3.0-or-later. A public GitHub repo, so cloud sessions can clone it.
- **Status:** Patryk reports photo-splat-vr tested and working on his PS5 (13.60) with PSVR2, the
  Sense controllers and a DualSense.
- **What it is:** a PSVR2 library with no OpenXR and no GPU API of its own.
  - Its frame path is ported from theghostonline's PS5VR. Its pacing, the RADV buffer hand-off and
    the texture descriptor are ported from HLA-PSVR2's PS5XR (`psvr2.c`, `xr_session.c`,
    `xr_vulkan.c`).
  - In external mode it takes three linear RGBA8 side-by-side images that are RADV host-visible
    `vkMapMemory` pointers.
  - API: `init`/`wait_slot`/`begin_frame`/`acquire`/`submit`, `predicted_poses()` (head plus per-eye
    poses), `field_of_view()`, and `register_controller`/`controller_pose` for the Sense controllers
    through VrTracker2. A code comment marks the controller pose path "UNVERIFIED on hardware".
- **Controller input:** read with `scePadVrControllerReadState` (Sense) and the pad API
  (DualSense), using one table (`reference/pad_input.h`).
- **What it means for this project:** M2 doesn't need PS5XR. For M3, BetterVR still expects OpenXR,
  so either a small OpenXR layer goes on top of hmd2, or BetterVR calls hmd2 directly (see
  `PLAN.md`, M3).

## Firmware coverage of hmd2's optional exports (2026-11-21)

Checked in the code, not on a console.

- **The headset motor and the gaze probe bind on eight libSceHmd2 tables.** The tables for
  `sceHmd2SetVibration` and the three gaze exports (`third_party/hmd2/hmd2.cpp`) carry 13.60, 12.40,
  11.60, 10.00, 9.00, 8.40, 7.61 and 5.50. The rows are PS5VR's (`app/src/vr_exports_*.h` in
  <https://github.com/theghostonline/PS5VR>; the clone used here is the mtp-24 fork), GPL-3.0-or-later,
  Copyright (C) 2026 Husam Osman. 9.00's rows are `vr_exports_900.h`'s (`sceHmd2SetVibration`
  0x2aa90, gaze 0x35ec0/0x31870/0x31890) under the 9.00 anchor our core table already has. Each
  table uses the anchor string `hmd2_exports.h` has for that build, at the same offset, so a build is
  used only when its anchor sits exactly where the table says. A build with no matching anchor stays
  off as before, with its one `off on this firmware` line.
- **The log says which builds share a table.** PS5VR 1.3.4 reports that 13.00, 13.20, 13.42 and
  13.60 ship one libSceHmd2 build, and 11.40 one with 11.60's. Selection is still by anchor; only the
  line changed: `firmware table 13.60 (13.00, 13.20 and 13.42 share this build)` and
  `firmware table 11.60 (11.40 shares this build)`. That is libSceHmd2's label alone; the same tags on
  VrTracker2, VrHand or libScePad do not imply those libraries are shared.
- **The Sense setters have two routes per function, table first.** The firmware table wins where its
  anchor sits exactly: 13.60's `scePadVrControllerSetVibrationMode` 0x100b0, `SetVibration` 0x5610 and
  both-hands `SetTriggerEffects` 0xa730 (Ghost-VR's `psvr2.c`, GPL-3.0), and 12.40's both-hands
  `SetTriggerEffects` 0x84c0 behind HLA-PSVR2 PR 5's own `"/dev/ctrlp_sync"` anchor at 0x1b630 (its
  author had not run it on a console with triggers on). The singular `SetTriggerEffect` has no table
  row. Where the anchor does not match, the setter is a link-time NID import, used only when its
  address lies in libScePad's executable segment (the loader's unbound slot is not); otherwise off.
  One INFO line per setter:
  `hmd2: Sense <name>: table <addr|-> (+0x...), import <addr|->, using <table|import|off>[, import
  matches|differs from the table]`. On 13.60 the first three should match their table address.
- **The two vibration NIDs need a stub.** The SDK's libScePad stub exports the trigger setters but
  not the vibration ones, so `tools/gen-scepad-stub.py` makes a stub with the SDK's export list plus
  the two names (same SONAME, one libScePad module), used by `tools/link.sh` and `tools/package.sh`.
  The four names' NIDs are checked on a PC (`tools/tests/test-bettervr-nids.py`).
- **A startup probe logs, and never calls, every resolution route.** For the motor, the three gaze
  functions and the four Sense setters it prints one line each:
  `hmd2: resolve <name> dlsym-nid <addr|fail> dlsym-lib <addr|fail> table <addr> (+0x<offset>)`.
  `dlsym-nid` is `sceKernelDlsym` with the NID spelling; `dlsym-lib` is the loader's
  `NID#lib#module` spelling. `table` is the address the bind itself would take, or `-` when no
  table's anchor matches. The probe fills no slot and calls no address. If any spelling returns the
  table address, userland resolution by NID works.
- **Not in this build:** the elevation-helper resolver (`research-firmware.md` option 4). The headset
  motor and gaze are not link-time imports: the report gives no NIDs for them and the SDK has no
  libSceHmd2 stub, so their coverage is the tables above.

## Reference: RE7-PSVR2 and HLA-PSVR2 behaviour

- **RE7:** about 35–60 fps at full resolution, with lock modes of 60 or 40 fps reprojected to
  120 Hz. TAA has to stay on, because turning it off causes bright dot grain in the headset.
- **HLA:** locked 60 fps at 1984×2048 per eye, filled to 120 Hz.

## Performance expectation (estimate, not measured)

- **BetterVR is CPU-bound.** Upstream recommends at least a recent i5 or Ryzen 5, and the author's
  own PCs used frame interpolation.
- **The PS5 CPU is Zen 2 at up to 3.5 GHz.** Flat BotW is about 60 fps at 1440p.
- **Expected VR frame rate:** roughly 30–40 fps, perhaps 40–50 with the 0.9.21 stereo speedup.
  That's enough for a 40 fps lock with reprojection, probably not 60 in the open world. M1's
  uncapped flat measurement will replace this guess.

## Graphic packs in VR: the two keys and the forced list

Checked in the code, not on a console.

- **A community pack has two keys.** A pack's saved state is keyed by `GraphicPack2::GetNormalizedPathString()`
  (`GraphicPack2.cpp:644-656`): the title page's downloaded copy is
  `graphicPacks/downloadedGraphicPacks/BreathOfTheWild/<rel>/rules.txt`, and BetterVR's bundled copy is
  `bundled/BreathOfTheWild/<rel>/rules.txt` once the host module has registered its directories
  (`host_module.cpp:318`). `LoadGraphicPack` looks an entry up by absolute path, normalised key, or user-data-relative
  key (`GraphicPack2.cpp:168-181`), and none of those maps one form onto the other. With bundles registered,
  `LoadAll` also skips the downloaded `BreathOfTheWild` tree (`GraphicPack2.cpp:108-115`), so a switch saved for the
  downloaded copy never reaches "The game in 3D".
- **The mirror is the bridge.** `SaveState` keeps the entries of packs that are not loaded and writes a bundled copy's
  change under the downloaded key the title page edits, a forced copy under its own bundled key (`pack_keys.h:125-183`);
  `PrepareVrPackChoices` (`graphic_packs.cpp:348-379`) copies the downloaded entries onto the bundled keys in memory
  before `GraphicPack2::LoadAll` (`emulator.cpp:471-473`) and logs
  `[packs] N title choices mirrored, M have no VR copy`.
- **The forced list is Graphics, FPS++, and Reshade Compatibility.** BetterVR keeps its own copy of each in VR, so the
  title page's choice is not mirrored (`pack_keys.h:106-115`, `:197-234`), and all three are drawn with
  " · TV only" (`pages.cpp:304`, `ingame.cpp:261-262`), as are the seven Settings > Graphics picture rows
  (`settings.cpp:446`, `:535-585`). Their in-game toggles are refused and logged (`graphic_packs.cpp:235-241`).
- **The eight packs this console cannot activate** are filtered by `DeadOnThisConsole` (`pack_keys.h:52-62`): a
  `rendererFilter` of OpenGL or Metal, or a `vendorFilter` of AMD, Intel, NVIDIA or Apple, which is what `Activate()`
  refuses (`GraphicPack2.cpp:1043-1057`). `RunsHere` applies that filter to every list (`graphic_packs.cpp:37-55`).

## The pack's `patch_compiled.asm`: regenerating and checking it

`resources/BreathOfTheWild_BetterVR/patch_compiled.asm` is a build product of the pack's `src/`
(`src/*.cpp`), but it is shipped inside the pack and committed in `patches/bettervr`. Upstream
generates it with **Cemu-Patch-Compiler v1.1.0** (Crementif/Cemu-Patch-Compiler at tag `v1.1.0`,
`dc181ad`): a small C++ program that embeds LLVM/Clang 18.1.6 and libc++, compiles the pack's
sources for `powerpc-eabi -mcpu=750`, and rewrites Clang's assembly into Cemu's `[AutoGenerated]`
syntax. BetterVR's `src/CMakeLists.txt` runs it as `CemuPatchCompiler . ../patch_compiled.asm`
**from the pack's `src` directory**; the input `"."` is part of the output bytes (the private
labels are prefixed with `xxh3_64(".")`), so do not pass an absolute path.

On a Mac with Homebrew `llvm@18` (18.1.8 has the ppc32 backend) the tool builds from the tag with
its Windows-only pieces guarded for POSIX (three files: no vcpkg, `_NSGetExecutablePath`, POSIX
resource paths). A copy built that way in the scratch area reproduces the shipped file byte for
byte:

```sh
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_C_COMPILER=/usr/bin/clang -DCMAKE_CXX_COMPILER=/usr/bin/clang++ \
  -DLLVM_DIR=/opt/homebrew/opt/llvm@18/lib/cmake/llvm \
  -DClang_DIR=/opt/homebrew/opt/llvm@18/lib/cmake/clang
cmake --build build -j 8
```

```sh
pack=.deps/BotW-BetterVR/resources/BreathOfTheWild_BetterVR
cp "$pack/patch_compiled.asm" /tmp/patch_compiled.before
(cd "$pack/src" && <cpc>/CemuPatchCompiler-release . ../patch_compiled.asm)
cmp "$pack/patch_compiled.asm" /tmp/patch_compiled.before   # silent = source and asm agree
```

The official Windows exe (`CemuPatchCompiler-v1.1.0-windows-x64.zip`, SHA-256
`01c4ffbbf2bdc399ad52c5d0b0d2fe422e388d3149b3d8caeb9c156ed81a7713`) under Wine is the shipping
path on other hosts; the four `referenced but not defined` warnings (`capturedXLow`, `printToLog`,
`sFrameCounter`, `sModelRenderContextPtr`) are normal and are resolved by the pack's hand-written
`.asm` files.

After a pack source change, regenerate and commit the asm **with** the source, then run the three
validators the BetterVR target runs:

```sh
cd .deps/BotW-BetterVR
cmake -DPACK_DIR=$PWD/resources/BreathOfTheWild_BetterVR -P cmake/validate_asm_relocs.cmake
cmake -DPACK_DIR=$PWD/resources/BreathOfTheWild_BetterVR -P cmake/validate_asm_labels.cmake
cmake -DPACK_DIR=$PWD/resources/BreathOfTheWild_BetterVR -P cmake/validate_patch_compiled.cmake
```

They check address materialization, cross-file label references and the absence of `.string` output
from old compilers; none of them compares the asm with the sources. Only `cmp` does that, so an asm
that was not regenerated passes all three. `tools/package.sh` ships the committed file.

## BetterVR 1.0.3 on the PS5 (2026-12-20)

The earlier sections are the 0.9.23 setup notes; these are the current facts after the 1.0.3 merge.

- **Pins and layout:** BetterVR is 1.0.3 (`59f61930`) and Cemu is the fork commit it uses
  (`3b873769`), both in `tools/deps.json`. 1.0.3 builds into Cemu as a host module and has no
  D3D12/Vulkan-layer source; its 33 pack `.asm` files replace the 32 counted above. The old Linux
  patch section describes the 0.9.23 port; upstream now ships `platform_linux.cpp` and
  `vk_backend.cpp`, and `patches/bettervr/0001` only makes it a CEMU_PS5 host module.
- **Build inputs:** `src/CMakeLists.txt` lists every 1.0.3 source, including `particle_shaders.*`,
  `mesh_detail.*`, `flurry_rush.*`, `guide_images.*` and `window_view.*`. The `CEMU_PS5` branch
  takes `port/bettervr/module.cmake`: `PlatformPS5.cpp`, `xr/runtime.cpp` and upstream's
  `utils/embedded_resources_linux.S`. Cemu's PS5 CMake already exports `zstd::zstd` (its own
  `Cafe` target links it and uses `<zstd.h>`), and BetterVR's link line names it. The Cemu pin has
  `HostModule::WriteLog`, `FlushLog` and `GetGuestMemoryArea`; 1.0.3's logger calls the first two
  and its particle replacement asks for the 32 MiB `HOSTMODULE_AREA`. 1.0.3's new `mesh_detail.cpp` used
  `std::ranges::contains`, which libc++ 18 lacks; the PS5 patch uses `std::ranges::find` as `game.cpp` does.
- **Particle shader resource:** `Platform::GetParticleShaderResource()` in
  `port/bettervr/PlatformPS5.cpp` returns the symbols from `embedded_resources_linux.S`, assembled
  with `BETTERVR_PARTICLE_SHADERS_PATH` pointing at
  `resources/eft-shaders/particle_shaders.bin`. The blob is in the ELF like the Linux build's; it
  is not loaded from a path. `tools/package.sh` still copies only the three pack folders (no
  `resources/eft-shaders` or `resources/shaders`).
- **Shaders:** all seven `resources/shaders/prebuilt/*.spv` (including the new `world_guide.vert`
  and `world_guide.frag`, and our opaque-alpha `present_depth.frag` at 4,432 bytes) equal
  `glslc -O --target-env=vulkan1.0` output from their source files.
- **Pack `patch_compiled.asm`:** regenerating 1.0.3's pack sources reproduces upstream's checked-in
  file byte for byte with the POSIX Cemu-Patch-Compiler v1.1.0; regenerating the merged PS5
  sources includes the effect-diagnostics and Divine Beast star changes, and the three pack
  validators (`validate_asm_relocs`, `validate_asm_labels`, `validate_patch_compiled`) pass.
- **Logger:** the new `__PROSPERO__` `CurrentThreadId()` keeps the `std::hash<std::thread::id>`
  stand-in (the PS5 libc has no `gettid`); `Log::submit` calls `CemuHost::WriteLog` and then
  `BetterVR_PS5_LogBatch` so the same `[bettervr]` lines still reach the app's `boot.log`.
  `Log::Flush` calls `CemuHost::FlushLog`.
- **Desktop-window settings:** the new Display page's `Field Of View` and `Steady Camera` rows are
  hidden under `__PROSPERO__`; the older `Recording View` row is unchanged. The settings remain in
  `BetterVR_settings.ini` for compatibility but do nothing on the PS5.
