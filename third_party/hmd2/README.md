# hmd2: PS VR2 output, poses and Sense controllers (from photo-splat-vr)

Copied from Patryk's own **Papyszoo/photo-splat-vr** at commit `eddd5b7` (v0.1.1, 2026-10-27),
`platform/ps5/hmd2/`. Licence: GPL-3.0-or-later, the same as this repo. The code it ports from
theghostonline's PS5VR and HLA-PSVR2 (PS5XR) is credited in `THIRD_PARTY_NOTICES.md` here. Keep
that file when the copy changes.

photo-splat-vr is a PSVR2 title for jailbroken PS5s (firmware 13.60 tested). Patryk reports it
tested and working on his console with the PS VR2 Sense controllers and with a DualSense.

## What's here

- **`hmd2.h`, `hmd2.cpp`, `hmd2_exports.h`:** the library.
  - Loads libSceHmd2, libSceVrTracker2 and libSceVrHand at runtime. It finds their functions with
    `sceKernelDlsym`, or with export tables for firmware 14.23 (14.00, 14.42), 13.60, 12.40 (12.20), 11.60,
    10.x, 9.00, 8.40, 7.61 (7.20), 6.50, 6.02 and 5.50. VrHand has tables for 12.20 and later only.
  - Opens the VideoOut bus-32 port and registers the eye buffers.
  - Does the per-frame BeginFrame / predicted display time / SetParam / SubmitFlip sequence, with
    HLA-PSVR2's pacing and re-submit of abandoned frames.
  - **External mode** (`Config::external`): you hand it 3 linear RGBA8 side-by-side images, each a
    `vkMapMemory` pointer of a RADV host-visible buffer. This is the path a Vulkan app (Cemu) uses.
  - Gives you the head and per-eye predicted poses (`predicted_poses()`), the FOV tangents
    (`field_of_view()`) and the refresh rate.
  - Gives you the Sense controller poses through VrTracker2 (`register_controller`,
    `controller_pose`). A comment in photo-splat-vr's `vr_mode.cpp` still marks the controller pose
    path "UNVERIFIED on hardware", so ask Patryk before relying on it.
- **`Makefile`:** photo-splat-vr's build of `libhmd2.a`, for reference. PS5-ECAM's build has to
  compile `hmd2.cpp` its own way.
- **`reference/`:** how photo-splat-vr's viewer uses the library. Read these; don't build them.
  - `pad_input.h`: one button/stick/trigger table for the DualSense and the two Sense controllers.
    The button word is at +0x00 for both. A Sense controller's 0x68-byte
    `scePadVrControllerReadState` state has the stick at +0x04/+0x05 and the triggers at
    +0x08/+0x09.
  - `eye_buffers.*`: allocating, mapping and filling the three host-visible eye buffers.
- **The rest of the viewer** (`platform/ps5/viewer/vr_mode.cpp`: the frame loop, controller
  reading, recentring) is in photo-splat-vr. Clone it at `eddd5b7` when you need it. It's a public
  GitHub repo, so cloud sessions can clone it.

## Changed here

- Firmware 14.00/14.23/14.42, 6.50 and 6.02 tables (2026-12-28): libSceHmd2 and libSceVrTracker2 tables
  from Ghost-VR 1.5.0, with byte anchors for the 6.50 and 6.02 VrTracker2 builds, the same tags in the
  gaze and headset-vibration tables, and the 14.23 libScePad trigger row. Nothing here has run on a
  console; the attribution is in `THIRD_PARTY_NOTICES.md`.

- Wider firmware coverage (2026-11-21): the headset motor and the gaze probe now also bind on 9.00's
  libSceHmd2 (PS5VR's `vr_exports_900.h` rows, under our existing anchor); the labels for the 13.60
  and 11.60 tables say that 13.00/13.20/13.42 and 11.40 ship the same builds (selection is still by
  anchor). The Sense setters are link-time NID imports as well as table rows: the table wins when its
  anchor matches (13.60 for the three rows it has, 12.40 for the both-hands triggers under HLA-PSVR2
  PR 5's `"/dev/ctrlp_sync"` anchor at 0x1b630 and its 0x84c0 row), else the import is used only when
  its address is inside libScePad's executable segment, else the setter stays off. One line per
  setter logs the table address, the import address and the one used: `hmd2: Sense <name>: table
  ..., import ..., using ...`. The four names' NIDs are checked on a PC
  (`tools/tests/test-bettervr-nids.py`). The two vibration exports are missing from the SDK's
  libScePad stub, so `tools/gen-scepad-stub.py` adds them to a stub with the SDK's own export list
  and SONAME (`tools/link.sh`, `tools/package.sh`). Nothing here has run on a console.

- `hmd2::submit(const Pose&)` (2026-11-04): `submit()` with the head pose the image was rendered
  from, in place of the one `begin_frame()` predicted. The OpenXR runtime over hmd2
  (`port/bettervr/xr`) takes that pose from the views BetterVR submits. `submit()` itself is
  unchanged.

- Adaptive triggers (2026-11-18): `pad_set_trigger_effect` (`scePadSetTriggerEffect`, imported at link
  time under its NID `2JgFB2n9oUM`) for the DualSense, and `sense_set_trigger_effects` for the
  Sense controllers (by name, else `scePadVrControllerSetTriggerEffects` at the 13.60 table's
  `0xa730` after the existing anchor check). It takes the caller's 0x78-byte DualSense layout,
  command[0] on the left controller and command[1] on the right; the one-hand export is bound and
  logged but not called. Nothing here has run on a console.

- Export tables for 12.40, 11.60, 10.x, 9.00, 8.40 and 5.50 (2026-11-08): `hmd2_exports.h` is the
  one regenerated in photo-splat-vr at commit `143d355`, which adds those firmware to Hmd2 and
  VrTracker2 (and 12.40 to VrHand). Fixes issue #2 (12.40: "no export table for this firmware").
  Only 13.60 and 12.40 have run on a console, by PS5VR; the rest are checked against that firmware's
  libraries, not run.

## RADV versions

photo-splat-vr links PS5_Vulkan `f410e67`'s Mesa. PS5-ECAM links PS5_Mesa `75238ae4`, built with
PS5_Vulkan `fde9e37`. Both are Mihawk's RADV port. The external-buffer path depends on RADV mapping
direct memory at the same address for the CPU and the GPU, which PS5XR's code also relies on. If
the M2 picture is garbage or black, check this difference first.
