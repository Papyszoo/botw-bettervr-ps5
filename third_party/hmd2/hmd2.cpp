// hmd2 - PS VR2 output for a PS5 payload. See hmd2.h.
//
// Ported from PS5VR (GPL-3.0-or-later, Copyright (C) 2026 Husam Osman):
// app/src/app_vr.c for the module loading, the tracker/reprojection setup, the
// per-frame layer and the shutdown order, and app/engine/media/src/
// eng_agc_writer.c for the texture descriptors. The tiled-address formula is
// from PS5_Vulkan's CPU renderer (src/demo_renderer.cpp). The predicted-time
// pacing, the vblank gate after EnableVrMode, the re-submit of begun-but-
// unsubmitted frames and the linear RGBA8 eye descriptor are HLA-PSVR2's
// (GPL-3.0-or-later, Copyright (C) 2026 theghostonline; ps5xr/runtime/src/
// psvr2.c and xr_session.c). See THIRD_PARTY_NOTICES.md.
//
// The eye buffers here are plain direct memory filled from the CPU, not AGC
// render targets: that is the difference from PS5VR and the reason a payload
// can use this without linking AGC or RADV.
//
// SPDX-License-Identifier: GPL-3.0-or-later
#include "hmd2.h"

#include <algorithm>
#include <cstdarg>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <unistd.h>

// System functions, declared here as PS5VR declares them: the payload SDK has
// stubs for all of them but no headers.
extern "C" {
int sceSysmoduleLoadModule(uint32_t id);
const char *sceKernelGetFsSandboxRandomWord(void);
int sceKernelLoadStartModule(const char *path, size_t argc, const void *argv, uint32_t flags,
                             void *opt, int *res);
int sceKernelDlsym(int handle, const char *name, void **addr);
// The DualSense's adaptive-trigger setter: a libScePad export imported at link time. The packaging tool turns the
// stub's symbol into its NID (2JgFB2n9oUM), and the loader binds that from libScePad, so the name table
// sceKernelDlsym reads is not involved (it cannot see the name on 13.60).
int scePadSetTriggerEffect(int handle, const void *param);
// The Sense controllers' four setters, imported at link time (tools/link.sh builds their libScePad
// stub): the loader binds each by the NID its name hashes to (Wf6-PNCyY20, DGCwN1Lmmys, v8P+9PRqg10,
// 6Cdc9bbjrRY), so the name table sceKernelDlsym reads is not involved. The GOT holds the bound
// address; bind_sense() takes it only when it lies in libScePad's executable segment, and only where
// no anchor-checked table has a row.
int scePadVrControllerSetVibrationMode(int handle, int mode);
int scePadVrControllerSetVibration(int handle, uint8_t intensity);
int scePadVrControllerSetTriggerEffect(int handle, const void *param);
int scePadVrControllerSetTriggerEffects(int left_handle, int right_handle, const void *param);
int sceKernelGetModuleList(int32_t *handles, size_t num, size_t *actual);
int sceKernelGetModuleInfo(int handle, void *info);
int sceKernelAllocateDirectMemory(int64_t start, int64_t end, size_t len, size_t align, int type,
                                  int64_t *offset);
int sceKernelMapDirectMemory(void **addr, size_t len, int prot, int flags, int64_t offset,
                             size_t align);
int sceKernelMunmap(void *addr, size_t len);
int sceKernelReleaseDirectMemory(int64_t start, size_t len);
int sceKernelUsleep(unsigned usec);
uint64_t sceKernelGetProcessTime(void);
int sceUserServiceInitialize(const void *params);
int sceUserServiceGetLoginUserIdList(int user_ids[4]);
int sceUserServiceGetInitialUser(int *user_id);

// libSceVideoOut. On bus type 32 the port is Hmd2's "VR driver".
struct Hmd2VideoOutBuffer {
    void *data, *metadata, *reserved0, *reserved1;
};
int sceVideoOutOpen(int user_id, int bus_type, int index, const void *param);
int sceVideoOutClose(int handle);
void sceVideoOutSetBufferAttribute2(void *attr, uint64_t format, uint32_t tiling, uint32_t width,
                                    uint32_t height, uint64_t option, uint32_t reserved0,
                                    uint64_t reserved1);
int sceVideoOutRegisterBuffers2(int handle, int set_index, int start_index, void *buffers,
                                int count, void *attr, int category, void *option);
int sceVideoOutUnregisterBuffers(int handle, int set_index);
int sceVideoOutSubmitFlip(int handle, int index, int flip_mode, int64_t flip_arg);
int sceVideoOutConfigureOutput(int handle, uint64_t mode, const void *options, const void *r0,
                               uint64_t r1);
int sceVideoOutGetFlipStatus(int handle, uint64_t status[16]);
int sceVideoOutIsFlipPending(int handle);
int sceVideoOutGetVblankStatus(int handle, void *status);
}

namespace hmd2 {

// Defined with the export tables it reads (after bind_headset_vibration); setup() logs the probe
// once, as soon as libSceHmd2 is loaded and before any optional function is called.
void log_resolve_probe(int hmd2_handle);

namespace {

// -- constants --------------------------------------------------------------
constexpr uint32_t kSysmoduleHmd2 = 0x12a;
constexpr uint32_t kSysmoduleVrTracker2 = 0x12b;
// The output mode and VR mode PS5VR asks for: 120 Hz with half-rate rendering,
// so every submitted frame is shown for exactly two refreshes.
constexpr uint64_t kVrMode120Hz = 0x2000f;
constexpr uint64_t kFrameUs = 16667;       // 60 Hz frame cadence
// HLA-PSVR2's pacing constants: the flip latency it measured at 120 Hz output
// and the margin before the predicted display time (xr_session.c:601-621).
constexpr uint64_t kLatencyUs = 4160;
constexpr uint64_t kLeadUs = kFrameUs + kLatencyUs + 1500;
constexpr int kPendingFrames = 4;
constexpr int kMaxPendingQueueFull = 60;
constexpr int kVrQueueFull = (int)0x8A72001A;
constexpr int kVideoOutBusy = (int)0x80290009;
constexpr uint64_t kVideoOutFormatB8G8R8A8 = 0x8000000000000000ull;
constexpr uint32_t kAttrBytes = 80;
constexpr uint32_t kLayerBytes = 0x130;
constexpr uint32_t kParamLayerBytes = 0x148;
constexpr int kMaxBuffers = 3;

struct SizeAlign {
    uint64_t size, align;
};
struct LayerSet {
    void *layers;
    uint32_t count;
    uint32_t pad;
};

// -- Hmd2 and VrTracker2, resolved at runtime -------------------------------
#define HMD2_FUNCS(X)                                                                           \
    X(int, sceHmd2Initialize, (const void *param))                                              \
    X(int, sceHmd2Terminate, (void))                                                            \
    X(int, sceHmd2Open, (int user_id, int type, int index, const void *param))                  \
    X(int, sceHmd2Close, (int handle))                                                          \
    X(int, sceHmd2GetDeviceInformation, (void *info))                                           \
    X(int, sceHmd2GetFieldOfViewWithoutHandle, (void *fov))                                     \
    X(SizeAlign, sceHmd2ReprojectionQueryBufferSizeAlign, (void))                                \
    X(SizeAlign, sceHmd2ReprojectionQueryDisplayBufferSizeAlign, (void))                         \
    X(int, sceHmd2ReprojectionInitialize, (const void *param, const void *reserved))            \
    X(int, sceHmd2ReprojectionEnableVrMode, (uint64_t mode))                                    \
    X(int, sceHmd2ReprojectionDisableVrMode, (void))                                            \
    X(int, sceHmd2ReprojectionBeginFrame, (uint64_t frame))                                     \
    X(int, sceHmd2ReprojectionGetPredictedDisplayTime, (uint64_t frame, uint64_t *time))        \
    X(int, sceHmd2ReprojectionSetParam, (uint32_t buffer, uint64_t frame, const void *param,     \
                                         const void *trace))                                   \
    X(int, sceHmd2ReprojectionSetRenderConfig, (uint64_t half_rate, uint64_t r0, uint64_t r1))  \
    X(int, sceHmd2ReprojectionTerminate, (void))
// The TV mirror's five exports are optional: a library without them costs the
// TV, not the VR session, so they are resolved (only when Config::mirror asks
// for them) apart from the required slots above.
#define HMD2_MIRROR_FUNCS(X)                                                                    \
    X(SizeAlign, sceHmd2ReprojectionGetMirroringWorkMemorySizeAlign, (void))                     \
    X(SizeAlign, sceHmd2ReprojectionGetMirroringDisplayBufferSizeAlign, (void))                  \
    X(int, sceHmd2ReprojectionSetMirroringOption, (const void *option))                          \
    X(int, sceHmd2ReprojectionEnableMirroring, (const void *param))                              \
    X(int, sceHmd2ReprojectionDisableMirroring, (void))
#define VRTRACKER2_FUNCS(X)                                                                     \
    X(int, sceVrTracker2QueryMemory, (const void *param, void *out))                            \
    X(int, sceVrTracker2Initialize, (const void *param))                                        \
    X(int, sceVrTracker2Finalize, (void))                                                       \
    X(int, sceVrTracker2RegisterDevice, (int type, int handle))                                 \
    X(int, sceVrTracker2UnregisterDevice, (int handle))                                         \
    X(int, sceVrTracker2GetResult, (const void *param, void *result))
#define VRHAND_FUNCS(X)                                                                         \
    X(int, sceVrHandInitialize, (const void *param))                                            \
    X(int, sceVrHandFinalize, (void))                                                           \
    X(int, sceVrHandStart, (void))                                                              \
    X(int, sceVrHandStop, (void))                                                               \
    X(int, sceVrHandGetResult, (const void *param, void *result))

#define DECLARE_PTR(ret, name, args) ret (*name) args = nullptr;
HMD2_FUNCS(DECLARE_PTR)
HMD2_MIRROR_FUNCS(DECLARE_PTR)
VRTRACKER2_FUNCS(DECLARE_PTR)
VRHAND_FUNCS(DECLARE_PTR)
#undef DECLARE_PTR

// Eye tracking, the probe. libSceHmd2 does not export these names on 13.60, so they are bound at
// PS5VR's table offsets after the library's own anchor matched, exactly like the headset motor
// (bind_headset_vibration). The full result is 0x38 bytes; only +4 status, +8 a per-sample stamp,
// +0x10 the valid flag and +0x14 the direction are known. The stream is started once and every
// sample is logged; this build does not hand a sample to gameplay.
int (*sceHmd2GazeGetResult)(const void *param, void *result) = nullptr;
int (*sceHmd2InternalGazeStart)() = nullptr;
int (*sceHmd2InternalGazeStop)() = nullptr;

// The parameter is AnyPS5's reverse-engineered 0x10-byte libSceHmd2 form: size, the opened headset's
// handle, eight reserved bytes. The 0x38 result is kept as raw bytes, so its dump is the whole struct.
struct GazeResultParameter {
    uint32_t size;
    int32_t handle;
    uint8_t reserved[8];
};
static_assert(sizeof(GazeResultParameter) == 0x10, "gaze parameter size");

struct Slot {
    const char *name;
    void **slot;
};
#define SLOT(ret, name, args) {#name, reinterpret_cast<void **>(&name)},
const Slot kHmd2Slots[] = {HMD2_FUNCS(SLOT)};
const Slot kHmd2MirrorSlots[] = {HMD2_MIRROR_FUNCS(SLOT)};
const Slot kVrTracker2Slots[] = {VRTRACKER2_FUNCS(SLOT)};
const Slot kVrHandSlots[] = {VRHAND_FUNCS(SLOT)};
#undef SLOT

template <size_t N>
constexpr size_t kSlots(const Slot (&)[N]) {
    return N;
}

// -- export tables ----------------------------------------------------------
// The tables hmd2_exports.h holds, generated from tools/export-tables.
struct export_sig_t {
    const char *name;
    uint32_t offset;
};
struct export_anchor_t {
    uint32_t va;
    const char *text;
    uint32_t len = 0;   // bytes compared; 0 takes text as a NUL-terminated string
};
struct export_table_t {
    int fw;
    const export_sig_t *exports;
    size_t count;
    const export_anchor_t *anchor;
};
#include "hmd2_exports.h"

// -- a loaded library's module info -----------------------------------------
// sceKernelGetModuleInfo's 0x160-byte record: size, name, up to four segments,
// and a 20-byte fingerprint.
struct ModuleSegment {
    uint64_t addr;
    uint32_t size;
    int32_t prot;
};
struct ModuleInfo {
    uint64_t size;
    char name[256];
    ModuleSegment seg[4];
    uint32_t nseg;
    uint8_t fingerprint[20];
};

// -- state ------------------------------------------------------------------
struct State {
    Logger log = nullptr;
    bool inited = false;
    bool failed = false;   // last init() attempt failed; informational, not a latch
    bool active = false;
    bool hmd2_up = false;      // sceHmd2Initialize succeeded
    bool tracker_inited = false;  // sceVrTracker2Initialize succeeded
    bool tracker_up = false;   // sceVrTracker2RegisterDevice succeeded (needs inited)
    bool reproj_up = false;    // sceHmd2ReprojectionInitialize succeeded
    bool vr_mode = false;      // sceHmd2ReprojectionEnableVrMode succeeded
    bool registered = false;   // sceVideoOutRegisterBuffers2 succeeded
    int user = 0xff;
    int hmd = -1;
    int vh = -1;
    // Sense controller pad handles registered with VrTracker2, one per hand
    // (slot 0 right, slot 1 left; -1 = none). Unregistered in teardown().
    int controllers[2] = {-1, -1};
    int fw = 0;               // the export table that bound the modules, 0 for dlsym
    float fov[4] = {0, 0, 0, 0};
    // Per-eye size. PSVR2's is not square: 1984 wide (the panel's 2000 pixels
    // rounded down to whole 64-texel blocks) by 2048 high, so the side-by-side
    // image is 3968x2048. The library's own buffers are square (Config).
    uint32_t eye_w = 1024;
    uint32_t eye_h = 1024;
    int buffers = kMaxBuffers;
    size_t image_bytes = 0;   // one side-by-side image
    void *eye_mem = nullptr;
    size_t eye_mem_bytes = 0;
    int64_t eye_mem_off = -1;
    void *tracker_mem = nullptr;
    size_t tracker_mem_bytes = 0;
    int64_t tracker_mem_off = -1;
    void *reproj_work = nullptr;
    void *reproj_display = nullptr;
    size_t reproj_work_bytes = 0;
    size_t reproj_display_bytes = 0;
    int64_t reproj_work_off = -1;
    int64_t reproj_display_off = -1;
    // The TV mirror (Config::mirror): Hmd2's work and display memory, and
    // whether the module took them. `_bytes` is what direct_alloc mapped (the
    // free needs it); `mirror_display_query` is Hmd2's own size, which is the
    // only thing it says about the mirror's geometry.
    bool mirror = false;
    bool mirror_on = false;
    void *mirror_work = nullptr;
    void *mirror_display = nullptr;
    size_t mirror_work_bytes = 0;
    size_t mirror_display_bytes = 0;
    size_t mirror_display_query = 0;
    int64_t mirror_work_off = -1;
    int64_t mirror_display_off = -1;
    // External eye images (Config::external), copied out of the config so the
    // Config may be a temporary.
    bool external = false;
    void *ext_address[kMaxBuffers] = {};
    size_t ext_bytes[kMaxBuffers] = {};
    uint32_t image_width = 0;
    uint32_t image_height = 0;
    alignas(16) uint8_t layers[kMaxBuffers][kLayerBytes] = {};
    LayerSet sets[kMaxBuffers] = {};
    int buf = 0;
    uint64_t frame = 0;
    uint64_t display_time = 0;
    Pose pose = {{0, 0, 0}, {0, 0, 0, 1}, false};
    // Per-eye poses from the same tracker result; untracked until one carries
    // two plausible eye points (see hmd2.h: Poses).
    Pose eye[2] = {{{0, 0, 0}, {0, 0, 0, 1}, false}, {{0, 0, 0}, {0, 0, 0, 1}, false}};
    // The last tracked sample, handed back (untracked) when the tracker drops
    // out: the submitted pose must stay the pose the image was drawn from.
    Pose held = {{0, 0, 0}, {0, 0, 0, 1}, false};
    Pose held_eye[2] = {{{0, 0, 0}, {0, 0, 0, 1}, false}, {{0, 0, 0}, {0, 0, 0, 1}, false}};
    bool frame_open = false;
    int submits = 0;
    int errors = 0;
    uint64_t worn_checked = 0;
    DeviceState device = {0, true, 0};
    Error error = {"", 0};

    // Eye tracking (the gaze probe): the three exports bound at the table's offsets, the stream
    // started once, and a sample logged twice a second for the first minute, then every 10 s.
    bool gaze_checked = false;
    bool gaze_bound = false;
    bool gaze_active = false;
    uint64_t gaze_started_us = 0;
    uint64_t gaze_logged_us = 0;
    uint64_t gaze_last_stamp = 0;
    bool gaze_rate_logged = false;
    int gaze_logs = 0;
    uint64_t gaze_polls = 0;
    uint64_t gaze_new_samples = 0;

    // Pacing (HLA-PSVR2's rules): the previous BeginFrame and its predicted
    // display, the caller's measured work, and the frames Hmd2 has opened but
    // not had an image for.
    uint64_t last_begin_us = 0;
    uint64_t last_display_us = 0;
    uint64_t last_work_us = 0;
    uint64_t frame_started_us = 0;
    bool live_logged = false;
    struct PendingFrame {
        uint64_t frame;
        uint64_t display;
    } pending[kPendingFrames] = {};
    int npending = 0;
    bool have_last = false;
    uint32_t last_buf = 0;
    Pose last_pose = {{0, 0, 0}, {0, 0, 0, 1}, false};
    uint64_t last_time = 0;  // the display time last_pose was submitted with (0: the slot's own)
    int repeated = 0;
    int queue_full = 0;
    int missed = 0;
    uint64_t pace_nap = 0, pace_call = 0, pace_ahead = 0, pace_step = 0, pace_n = 0;
};

State s;

void logf(const char *fmt, ...) {
    if (s.log == nullptr)
        return;
    char msg[384];
    va_list args;
    va_start(args, fmt);
    std::vsnprintf(msg, sizeof msg, fmt, args);
    va_end(args);
    s.log(msg);
}

bool fail(const char *step, int32_t rc) {
    s.error.step = step;
    s.error.rc = rc;
    logf("hmd2: %s -> 0x%08x (failed)", step, (unsigned)rc);
    return false;
}

// -- direct memory ----------------------------------------------------------
// WB_ONION, laid out the way PS5VR and PS5_Vulkan do it: the mapping's address
// is also the address the GPU samples through.
void *direct_alloc(size_t size, size_t align, const char *what, int64_t *off_out, size_t *bytes_out) {
    size = (size + 0xffff) & ~(size_t)0xffff;
    int64_t off = -1;
    void *va = nullptr;
    int rc = sceKernelAllocateDirectMemory(0, (int64_t)16 << 30, size, align, 12 /* WB_ONION */, &off);
    if (rc == 0)
        rc = sceKernelMapDirectMemory(&va, size, 0x33 /* CPU+GPU RW */, 0, off, align);
    if (rc != 0 || va == nullptr) {
        if (off >= 0)
            sceKernelReleaseDirectMemory(off, size);
        logf("hmd2: direct memory %s (0x%zx bytes) -> 0x%08x", what, size, (unsigned)rc);
        return nullptr;
    }
    std::memset(va, 0, size);
    *off_out = off;
    *bytes_out = size;
    logf("hmd2: direct memory %s: 0x%zx bytes at %p (offset 0x%llx)", what, size, va,
         (unsigned long long)off);
    return va;
}

void direct_free(void **va, size_t bytes, int64_t off) {
    if (*va != nullptr)
        sceKernelMunmap(*va, bytes);
    if (off >= 0)
        sceKernelReleaseDirectMemory(off, bytes);
    *va = nullptr;
}

// -- cache -----------------------------------------------------------------
// The GPU and the display controller read direct memory straight from DRAM, so
// CPU writes have to be written back before Hmd2 samples them: the same
// clflush-per-line + mfence PS5VR's eng_agc_runtime_cache_flush and
// PS5_Vulkan's ps5vk_flush_cpu_cache do.
void flush_cpu_writes(const void *address, size_t bytes) {
#if defined(__x86_64__) || defined(__amd64__)
    const uintptr_t first = reinterpret_cast<uintptr_t>(address) & ~static_cast<uintptr_t>(63);
    const uintptr_t end = reinterpret_cast<uintptr_t>(address) + bytes;
    for (uintptr_t at = first; at < end; at += 64)
        __asm__ volatile("clflush (%0)" ::"r"(reinterpret_cast<const void *>(at)) : "memory");
    __asm__ volatile("mfence" ::: "memory");
#else
    (void)address;
    (void)bytes;
#endif
}

// -- module loading ---------------------------------------------------------
uintptr_t module_base(int handle, const char *file, ModuleInfo *info);

// id 0: no sysmodule to load, only the library path (libSceVrHand).
int load_sysmodule(uint32_t id, const char *name) {
    const int rc = id != 0 ? sceSysmoduleLoadModule(id) : 0;
    char path[160];
    std::snprintf(path, sizeof path, "/%s/common/lib/%s.sprx", sceKernelGetFsSandboxRandomWord(), name);
    int res = 0;
    int handle = sceKernelLoadStartModule(path, 0, nullptr, 0, nullptr, &res);
    if (id != 0)
        logf("hmd2: %s: sysmodule 0x%x -> 0x%08x", name, id, (unsigned)rc);
    logf("hmd2: %s: load \"%s\" -> handle 0x%x (res 0x%08x)", name, path, handle,
         (unsigned)res);
    const char *found = handle >= 0 ? "sandbox path" : nullptr;
    if (handle < 0) {
        // A process outside the app's sandbox has no /<sandbox word>/ view of the system libraries;
        // they are at their plain paths there. Which ones exist is logged once.
        char plain[2][160];
        std::snprintf(plain[0], sizeof plain[0], "/system/common/lib/%s.sprx", name);
        std::snprintf(plain[1], sizeof plain[1], "/system_ex/common_ex/lib/%s.sprx", name);
        const bool here[3] = {access(path, F_OK) == 0, access(plain[0], F_OK) == 0,
                              access(plain[1], F_OK) == 0};
        static uint32_t said = 0;
        const uint32_t bit = 1u << (id & 31);
        if (!(said & bit)) {
            said |= bit;
            logf("hmd2: %s: euid %d, sandbox \"%s\" (%s), %s (%s), %s (%s)", name, (int)geteuid(),
                 sceKernelGetFsSandboxRandomWord(), here[0] ? "exists" : "missing", plain[0],
                 here[1] ? "exists" : "missing", plain[1], here[2] ? "exists" : "missing");
        }
        for (int i = 0; i < 2 && handle < 0; i++) {
            if (!here[i + 1])
                continue;
            handle = sceKernelLoadStartModule(plain[i], 0, nullptr, 0, nullptr, &res);
            logf("hmd2: %s: load \"%s\" -> handle 0x%x (res 0x%08x)", name, plain[i], handle,
                 (unsigned)res);
            if (handle >= 0)
                found = "plain path";
        }
        // Last step, as Ghost-VR's PS5XR: a module the process already holds, found by file name
        // (a title that loaded it before it changed its credentials).
        if (handle < 0) {
            char file[96];
            std::snprintf(file, sizeof file, "%s.sprx", name);
            int32_t handles[256];
            size_t count = 0;
            if (sceKernelGetModuleList(handles, 256, &count) == 0)
                for (size_t i = 0; i < count && i < 256 && handle < 0; i++) {
                    ModuleInfo info;
                    if (module_base(handles[i], file, &info) != 0) {
                        handle = handles[i];
                        found = "already loaded";
                    }
                }
        }
    }
    logf("hmd2: %s: found by: %s (handle 0x%x)", name, found ? found : "none", handle);
    return handle;
}

uintptr_t module_base(int handle, const char *file, ModuleInfo *info) {
    std::memset(info, 0, sizeof *info);
    info->size = sizeof *info;
    if (sceKernelGetModuleInfo(handle, info) != 0 || std::strcmp(info->name, file) != 0)
        return 0;
    uintptr_t base = 0;
    for (uint32_t i = 0; i < info->nseg && i < 4; i++)
        if (base == 0 || info->seg[i].addr < base)
            base = info->seg[i].addr;
    return base;
}

bool anchor_matches(const ModuleInfo *info, uintptr_t base, const export_anchor_t *anchor) {
    const uintptr_t want = base + anchor->va;
    const size_t len = anchor->len != 0 ? anchor->len : std::strlen(anchor->text) + 1;
    for (uint32_t i = 0; i < info->nseg && i < 4; i++) {
        const uintptr_t lo = info->seg[i].addr;
        const uintptr_t hi = lo + info->seg[i].size;
        if (want >= lo && want + len <= hi && (info->seg[i].prot & 1))
            return std::memcmp(reinterpret_cast<const void *>(want), anchor->text, len) == 0;
    }
    return false;
}

// The anchor did not sit at its offset. Log the module's segments, then look for the anchor's bytes
// (its string with the terminator, or len bytes for a byte anchor) in the readable ones (execute-only
// code is never read). A match found exactly once gives the offset delta; the base moves by it so the
// table's export offsets land where this build has them.
const export_table_t *module_table_scan(const ModuleInfo *info, const char *file,
                                        const export_table_t *tables, size_t tables_n,
                                        uintptr_t *base) {
    for (uint32_t i = 0; i < info->nseg && i < 4; i++)
        logf("hmd2: %s: segment %u at +0x%llx size 0x%x prot %d", file, (unsigned)i,
             (unsigned long long)(info->seg[i].addr - *base), (unsigned)info->seg[i].size,
             (int)info->seg[i].prot);
    for (size_t k = 0; k < tables_n; k++) {
        const export_anchor_t *anchor = tables[k].anchor;
        const size_t len = anchor->len != 0 ? anchor->len : std::strlen(anchor->text) + 1;
        const uintptr_t want = *base + anchor->va;
        bool shown = false;
        for (uint32_t i = 0; i < info->nseg && i < 4 && !shown; i++) {
            const uintptr_t lo = info->seg[i].addr;
            if (want >= lo && want < lo + info->seg[i].size && (info->seg[i].prot & 1)) {
                // up to 64 bytes of what sits there, as text (the anchor string is expected) and as hex
                const size_t n = std::min<size_t>(64, lo + info->seg[i].size - want);
                const uint8_t *p = reinterpret_cast<const uint8_t *>(want);
                char text[65], hex[64 * 3 + 1];
                size_t same = 0;
                while (same < n && same < len && p[same] == static_cast<uint8_t>(anchor->text[same]))
                    same++;
                for (size_t b = 0; b < n; b++) {
                    text[b] = p[b] >= 0x20 && p[b] < 0x7f ? static_cast<char>(p[b]) : '.';
                    std::snprintf(hex + b * 3, 4, "%02x ", p[b]);
                }
                text[n] = 0;
                if (anchor->len != 0)
                    logf("hmd2: %s: at anchor +0x%x: %zu byte(s) match the expected %u bytes: \"%s\" %s",
                         file, (unsigned)anchor->va, same, (unsigned)len, text, hex);
                else
                    logf("hmd2: %s: at anchor +0x%x: %zu byte(s) match the expected string (%zu with its end): \"%s\" %s",
                         file, (unsigned)anchor->va, same, len, text, hex);
                shown = true;
            }
        }
        if (!shown)
            logf("hmd2: %s: anchor +0x%x is not in a readable segment", file, (unsigned)anchor->va);
        for (size_t j = 0; j < tables[k].count; j++) {
            const uintptr_t at = *base + tables[k].exports[j].offset;
            bool readable = false;
            for (uint32_t i = 0; i < info->nseg && i < 4; i++)
                if (at >= info->seg[i].addr && at + 8 <= info->seg[i].addr + info->seg[i].size &&
                    (info->seg[i].prot & 1))
                    readable = true;
            if (readable) {
                const uint8_t *p = reinterpret_cast<const uint8_t *>(at);
                logf("hmd2: %s: %s +0x%x: %02x %02x %02x %02x %02x %02x %02x %02x", file,
                     tables[k].exports[j].name, (unsigned)tables[k].exports[j].offset, p[0], p[1],
                     p[2], p[3], p[4], p[5], p[6], p[7]);
            } else
                logf("hmd2: %s: %s +0x%x is execute-only, bytes not read", file,
                     tables[k].exports[j].name, (unsigned)tables[k].exports[j].offset);
        }
        int hits = 0;
        uintptr_t found = 0;
        for (uint32_t i = 0; i < info->nseg && i < 4; i++) {
            if (!(info->seg[i].prot & 1) || info->seg[i].size < len)
                continue;
            const uint8_t *seg = reinterpret_cast<const uint8_t *>(info->seg[i].addr);
            for (size_t off = 0; off + len <= info->seg[i].size; off++)
                if (seg[off] == static_cast<uint8_t>(anchor->text[0]) &&
                    std::memcmp(seg + off, anchor->text, len) == 0) {
                    if (hits++ == 0)
                        found = info->seg[i].addr + off;
                }
        }
        logf("hmd2: %s: anchor %s found %d time(s)%s", file, anchor->len != 0 ? "bytes" : "string",
             hits, hits == 1 ? "" : ", offsets kept");
        if (hits == 1) {
            const intptr_t delta = static_cast<intptr_t>(found - want);
            logf("hmd2: %s: anchor %s at base+0x%llx (expected +0x%x), offsets move by %lld", file,
                 anchor->len != 0 ? "bytes" : "string", (unsigned long long)(found - *base),
                 (unsigned)anchor->va, (long long)delta);
            *base += delta;
            return &tables[k];
        }
    }
    return nullptr;
}

// The table tags are builds, not console versions: PS5VR 1.3.4 checked that 13.00, 13.20, 13.42 and
// 13.60 ship one libSceHmd2 build, and 11.40 one with 11.60's; Ghost-VR 1.5.0 checked that 14.00,
// 14.23 and 14.42 ship one (read with JohninNL's ps5-self-pager). The label says so, since selection
// is by anchor and a console has no other way to know which build it supplied. No other file is
// labelled: the same tags on VrTracker2, VrHand or libScePad do not imply those libraries are shared
// too.
const char *firmware_label(const char *file, int fw) {
    if (std::strcmp(file, "libSceHmd2.sprx") == 0) {
        if (fw == 1423)
            return " (14.00, 14.23 and 14.42 share this build)";
        if (fw == 1360)
            return " (13.00, 13.20 and 13.42 share this build)";
        if (fw == 1160)
            return " (11.40 shares this build)";
    }
    return "";
}

// The table of the firmware whose anchor sits in this library, or nullptr. `scan` allows the
// anchor string to have moved: the offsets then move with it. Off for a library whose code
// offsets are only right where its own table has the anchor.
const export_table_t *module_table(int handle, const char *file, const export_table_t *tables,
                                size_t tables_n, uintptr_t *base, bool scan = true) {
    ModuleInfo info;
    *base = module_base(handle, file, &info);
    if (*base == 0) {
        logf("hmd2: %s: no module info (handle 0x%x)", file, handle);
        return nullptr;
    }
    for (size_t k = 0; k < tables_n; k++) {
        if (anchor_matches(&info, *base, tables[k].anchor)) {
            logf("hmd2: %s: firmware table %d.%02d%s, base %p", file, tables[k].fw / 100,
                 tables[k].fw % 100, firmware_label(file, tables[k].fw),
                 reinterpret_cast<void *>(*base));
            return &tables[k];
        }
    }
    // A caller that never scans gets its one "... off on this firmware" line instead: an exact
    // mismatch here is expected on other firmware, not a diagnostic to repeat.
    if (scan)
        logf("hmd2: %s: no export table for this firmware (base %p)", file,
             reinterpret_cast<void *>(*base));
    // Only a library with a single known build is scanned, and only when its caller allows it:
    // with several tables a shifted match could pick the wrong firmware's offsets.
    return scan && tables_n == 1 ? module_table_scan(&info, file, tables, tables_n, base) : nullptr;
}

// sceKernelDlsym first; at the export offsets of the firmware's table when the
// library does not export the name. `required` logs each missing export; an
// optional call returns false quietly, so its caller logs one line instead of
// one per missing export.
bool resolve_module(int handle, const char *file, const Slot *slots, size_t n,
                    const export_table_t *tables, size_t tables_n, const char **failed_name,
                    bool required = true, bool scan = true) {
    uintptr_t base = 0;
    const export_table_t *table = nullptr;
    bool tried_table = false;
    for (size_t i = 0; i < n; i++) {
        *slots[i].slot = nullptr;
        if (sceKernelDlsym(handle, slots[i].name, slots[i].slot) == 0 && *slots[i].slot != nullptr)
            continue;
        if (!tried_table) {
            table = module_table(handle, file, tables, tables_n, &base, scan);
            tried_table = true;
            if (table != nullptr && s.fw == 0)
                s.fw = table->fw;
        }
        for (size_t j = 0; table != nullptr && j < table->count; j++)
            if (std::strcmp(table->exports[j].name, slots[i].name) == 0)
                *slots[i].slot = reinterpret_cast<void *>(base + table->exports[j].offset);
        if (*slots[i].slot == nullptr) {
            if (failed_name != nullptr)
                *failed_name = slots[i].name;
            if (!required)
                return false;
            logf("hmd2: %s: %s not resolved", file, slots[i].name);
            return false;
        }
    }
    return true;
}

// -- the resolution probe (log only) -----------------------------------------
// A startup probe: for each optional function, ask sceKernelDlsym for its NID
// spelling and for the loader's "NID#lib#module" spelling, and print the address the firmware table
// has. The three addresses side by side say whether userland resolution by NID can work at all.
// Nothing here fills a slot or calls an address: the binds and the session are what they were.
struct ProbeFunction {
    const char *name;
    const char *nid;
};

const char *probe_address(char *text, size_t size, const void *address) {
    if (address == nullptr)
        return "fail";
    std::snprintf(text, size, "%p", address);
    return text;
}

// The table's address for `name`, or 0 when this build's anchor does not sit exactly where a table
// says. Quiet: module_table and resolve_module have already logged the build's lines.
uintptr_t probe_table(const ModuleInfo &info, uintptr_t base, const export_table_t *tables,
                      size_t tables_n, const char *name, uint32_t *offset) {
    if (base == 0)
        return 0;
    for (size_t k = 0; k < tables_n; k++) {
        if (!anchor_matches(&info, base, tables[k].anchor))
            continue;
        for (size_t j = 0; j < tables[k].count; j++)
            if (std::strcmp(tables[k].exports[j].name, name) == 0) {
                *offset = tables[k].exports[j].offset;
                return base + tables[k].exports[j].offset;
            }
    }
    return 0;
}

void probe_one(int handle, const char *file, const char *module, const ProbeFunction &function,
               const export_table_t *tables, size_t tables_n) {
    void *by_nid = nullptr;
    void *by_library = nullptr;
    char spelling[128];
    std::snprintf(spelling, sizeof spelling, "%s#%s#%s", function.nid, module, module);
    if (handle < 0 || sceKernelDlsym(handle, function.nid, &by_nid) != 0)
        by_nid = nullptr;
    if (handle < 0 || sceKernelDlsym(handle, spelling, &by_library) != 0)
        by_library = nullptr;
    ModuleInfo info;
    const uintptr_t base = handle >= 0 ? module_base(handle, file, &info) : 0;
    uint32_t offset = 0;
    const uintptr_t table = probe_table(info, base, tables, tables_n, function.name, &offset);
    char by_nid_text[24], by_library_text[24], table_text[40];
    if (table != 0)
        std::snprintf(table_text, sizeof table_text, "%p (+0x%x)", reinterpret_cast<void *>(table),
                      (unsigned)offset);
    else
        std::snprintf(table_text, sizeof table_text, "-");
    logf("hmd2: resolve %s dlsym-nid %s dlsym-lib %s table %s", function.name,
         probe_address(by_nid_text, sizeof by_nid_text, by_nid),
         probe_address(by_library_text, sizeof by_library_text, by_library), table_text);
}

// -- eye tracking (the probe) -----------------------------------------------
// The three exports the probe needs, at PS5VR's offsets for every build it has a table for (GPL-3.0,
// app/src/vr_exports.h and vr_exports_*.h; the same library's SetVibration row from that source runs
// on the console), and Ghost-VR 1.5.0's for 14.23 (14.00, 14.42), 6.50 and 6.02 (GPL-3.0,
// pc/ps5xr/runtime/src/vr_exports.h). Our anchors are those sources', so the build is pinned exactly.
// No scan: a build without the anchor leaves gaze off rather than guess an address, and the probe
// logs one line.
const Slot kGazeSlots[] = {
    {"sceHmd2GazeGetResult", reinterpret_cast<void **>(&sceHmd2GazeGetResult)},
    {"sceHmd2InternalGazeStart", reinterpret_cast<void **>(&sceHmd2InternalGazeStart)},
    {"sceHmd2InternalGazeStop", reinterpret_cast<void **>(&sceHmd2InternalGazeStop)},
};
const export_sig_t kExports_libSceHmd2Gaze_1423[] = {
    {"sceHmd2GazeGetResult", 0x35090u},
    {"sceHmd2InternalGazeStart", 0x316b0u},
    {"sceHmd2InternalGazeStop", 0x316d0u},
};
const export_sig_t kExports_libSceHmd2Gaze_1360[] = {
    {"sceHmd2GazeGetResult", 0x35510u},
    {"sceHmd2InternalGazeStart", 0x31b60u},
    {"sceHmd2InternalGazeStop", 0x31b80u},
};
const export_sig_t kExports_libSceHmd2Gaze_1240[] = {
    {"sceHmd2GazeGetResult", 0x35110u},
    {"sceHmd2InternalGazeStart", 0x31760u},
    {"sceHmd2InternalGazeStop", 0x31780u},
};
const export_sig_t kExports_libSceHmd2Gaze_1160[] = {
    {"sceHmd2GazeGetResult", 0x34f50u},
    {"sceHmd2InternalGazeStart", 0x315a0u},
    {"sceHmd2InternalGazeStop", 0x315c0u},
};
const export_sig_t kExports_libSceHmd2Gaze_1000[] = {
    {"sceHmd2GazeGetResult", 0x34de0u},
    {"sceHmd2InternalGazeStart", 0x31400u},
    {"sceHmd2InternalGazeStop", 0x31420u},
};
// PS5VR's vr_exports_900.h rows, under the 9.00 anchor our core table already has (0x13b4e2).
const export_sig_t kExports_libSceHmd2Gaze_900[] = {
    {"sceHmd2GazeGetResult", 0x35ec0u},
    {"sceHmd2InternalGazeStart", 0x31870u},
    {"sceHmd2InternalGazeStop", 0x31890u},
};
const export_sig_t kExports_libSceHmd2Gaze_840[] = {
    {"sceHmd2GazeGetResult", 0x34950u},
    {"sceHmd2InternalGazeStart", 0x30a60u},
    {"sceHmd2InternalGazeStop", 0x30a80u},
};
const export_sig_t kExports_libSceHmd2Gaze_761[] = {
    {"sceHmd2GazeGetResult", 0x2e0a0u},
    {"sceHmd2InternalGazeStart", 0x29b50u},
    {"sceHmd2InternalGazeStop", 0x29b70u},
};
const export_sig_t kExports_libSceHmd2Gaze_650[] = {
    {"sceHmd2GazeGetResult", 0x2edd0u},
    {"sceHmd2InternalGazeStart", 0x2b440u},
    {"sceHmd2InternalGazeStop", 0x2b460u},
};
const export_sig_t kExports_libSceHmd2Gaze_602[] = {
    {"sceHmd2GazeGetResult", 0x27b60u},
    {"sceHmd2InternalGazeStart", 0x241d0u},
    {"sceHmd2InternalGazeStop", 0x241f0u},
};
const export_sig_t kExports_libSceHmd2Gaze_550[] = {
    {"sceHmd2GazeGetResult", 0x24e60u},
    {"sceHmd2InternalGazeStart", 0x21690u},
    {"sceHmd2InternalGazeStop", 0x216b0u},
};
const export_table_t kTables_libSceHmd2Gaze[] = {
    {1423, kExports_libSceHmd2Gaze_1423, 3, &kAnchor_libSceHmd2_1423},
    {1360, kExports_libSceHmd2Gaze_1360, 3, &kAnchor_libSceHmd2_1360},
    {1240, kExports_libSceHmd2Gaze_1240, 3, &kAnchor_libSceHmd2_1240},
    {1160, kExports_libSceHmd2Gaze_1160, 3, &kAnchor_libSceHmd2_1160},
    {1000, kExports_libSceHmd2Gaze_1000, 3, &kAnchor_libSceHmd2_1000},
    {900, kExports_libSceHmd2Gaze_900, 3, &kAnchor_libSceHmd2_900},
    {840, kExports_libSceHmd2Gaze_840, 3, &kAnchor_libSceHmd2_840},
    {761, kExports_libSceHmd2Gaze_761, 3, &kAnchor_libSceHmd2_761},
    {650, kExports_libSceHmd2Gaze_650, 3, &kAnchor_libSceHmd2_650},
    {602, kExports_libSceHmd2Gaze_602, 3, &kAnchor_libSceHmd2_602},
    {550, kExports_libSceHmd2Gaze_550, 3, &kAnchor_libSceHmd2_550},
};

bool bind_gaze_exports() {
    if (s.gaze_checked)
        return s.gaze_bound;
    const int handle = load_sysmodule(kSysmoduleHmd2, "libSceHmd2");
    if (handle < 0) {
        // not latched: a later session may load the library where this one could not
        return false;
    }
    s.gaze_checked = true;
    s.gaze_bound = resolve_module(handle, "libSceHmd2.sprx", kGazeSlots, kSlots(kGazeSlots),
                                  kTables_libSceHmd2Gaze,
                                  sizeof kTables_libSceHmd2Gaze / sizeof *kTables_libSceHmd2Gaze,
                                  nullptr, false /* optional */, false /* never scan */);
    if (!s.gaze_bound) {
        sceHmd2GazeGetResult = nullptr;
        sceHmd2InternalGazeStart = nullptr;
        sceHmd2InternalGazeStop = nullptr;
    }
    return s.gaze_bound;
}

// Called once after sceHmd2Open: start the stream. A valid sample is offered to the runtime as the
// OpenXR gaze space while this stream runs (gaze_available); the probe's own lines still log it.
void gaze_start() {
    if (!bind_gaze_exports()) {
        logf("hmd2: [gaze] unavailable on this firmware (no verified libSceHmd2 table)");
        return;
    }
    if (s.fw != 0)
        logf("hmd2: [gaze] bound at the %d.%02d table (anchor checked): GetResult %p, Start %p, "
             "Stop %p",
             s.fw / 100, s.fw % 100, reinterpret_cast<void *>(sceHmd2GazeGetResult),
             reinterpret_cast<void *>(sceHmd2InternalGazeStart),
             reinterpret_cast<void *>(sceHmd2InternalGazeStop));
    else
        logf("hmd2: [gaze] bound by name: GetResult %p, Start %p, Stop %p",
             reinterpret_cast<void *>(sceHmd2GazeGetResult),
             reinterpret_cast<void *>(sceHmd2InternalGazeStart),
             reinterpret_cast<void *>(sceHmd2InternalGazeStop));

    const int rc = sceHmd2InternalGazeStart();
    s.gaze_active = rc == 0;
    s.gaze_started_us = sceKernelGetProcessTime();
    logf("hmd2: [gaze] InternalGazeStart -> 0x%08x (%s)", (unsigned)rc,
         rc == 0 ? "stream started" : "stream not started");
}

// One line: the whole 0x38 result as raw bytes, then the fields this probe reads.
void log_gaze_sample(int rc, const uint8_t *bytes, const float direction[3], bool valid,
                     int32_t status) {
    char hex[0x38 * 3 + 1];
    size_t at = 0;
    for (size_t i = 0; i < 0x38 && at + 4 <= sizeof hex; i++)
        at += (size_t)std::snprintf(hex + at, sizeof hex - at, "%02x ", bytes[i]);
    logf("hmd2: [gaze] 0x38 rc 0x%08x: %s| dir %.4f %.4f %.4f valid %d status %d",
         (unsigned)rc, hex, (double)direction[0], (double)direction[1], (double)direction[2],
         valid ? 1 : 0, (int)status);
}

bool gaze_direction(const float raw[3], float out[3]) {
    float length2 = 0.0f;
    for (int i = 0; i < 3; i++) {
        if (!(raw[i] == raw[i]) || raw[i] < -4.0f || raw[i] > 4.0f)
            return false;
        length2 += raw[i] * raw[i];
    }
    if (length2 < 0.25f || length2 > 4.0f)
        return false;
    const float inverse = 1.0f / std::sqrt(length2);
    for (int i = 0; i < 3; i++)
        out[i] = raw[i] * inverse;
    return true;
}

// libSceVrHand is loaded for the state report only (hand tracking is not part
// of C7 yet); failing to bind it is not fatal.
void bind_vrhand() {
    const int handle = load_sysmodule(0, "libSceVrHand");
    if (handle < 0) {
        logf("hmd2: libSceVrHand unavailable (handle 0x%x)", handle);
        return;
    }
    const char *missing = nullptr;
    if (resolve_module(handle, "libSceVrHand.sprx", kVrHandSlots, kSlots(kVrHandSlots),
                       kTables_libSceVrHand,
                       sizeof kTables_libSceVrHand / sizeof *kTables_libSceVrHand, &missing))
        logf("hmd2: libSceVrHand bound (%u exports)", (unsigned)kSlots(kVrHandSlots));
    else
        logf("hmd2: libSceVrHand not usable here, hand tracking stays off");
}

// -- the Sense controllers' own setters --------------------------------------
// libScePad's scePadSetVibrationMode / scePadSetVibration refuse a Sense controller's handle
// (0x80920003); the Sense has exports of its own that take the scePadVrControllerReadState handle.
// There are two routes per function, tried in this order:
//   1. the firmware table whose anchor string sits exactly where it says. 13.60's three rows and
//      14.23's both-hands row are Ghost-VR's psvr2.c facts (GPL-3.0); 12.40's both-hands row is
//      HLA-PSVR2 PR 5's, which read it from that firmware's decrypted libScePad. The 12.40 build's
//      anchor is its own string, not a moved 13.60 one: a 12.40 console had the 13.60 anchor 0x4050
//      lower and the first call at a moved offset aborted (signal 6, issue #2). So libScePad is
//      never scanned.
//   2. the link-time import (the four externs above), when the loader's address lies in libScePad's
//      executable segment. A slot left unbound by the loader (it keeps the file's value when the
//      firmware lacks the NID) is not executable memory, so it is refused rather than called.
// Off when neither holds. Every function logs one line with both addresses and the one used.
int (*sense_vibration_mode)(int handle, int mode) = nullptr;
int (*sense_vibration)(int handle, uint8_t intensity) = nullptr;
// Bound and logged like the others, but not called: only the both-hands setter has a caller here.
int (*sense_trigger_effect)(int handle, const void *param) = nullptr;
int (*sense_trigger_effects)(int left_handle, int right_handle, const void *param) = nullptr;

const export_sig_t kExports_libScePad_1423[] = {
    {"scePadVrControllerSetTriggerEffects", 0xa7f0u},
};
const export_anchor_t kAnchor_libScePad_1423 = {0x1f720u, "scePadCtrlpSyncInit Error : cannot open [%08x]\n"};
const export_sig_t kExports_libScePad_1360[] = {
    {"scePadVrControllerSetVibrationMode", 0x100b0u},
    {"scePadVrControllerSetVibration", 0x5610u},
    {"scePadVrControllerSetTriggerEffects", 0xa730u},
};
// the string ends in a line feed (read on a 13.60 console: 5d 0a 00)
const export_anchor_t kAnchor_libScePad_1360 = {0x1f650u, "scePadCtrlpSyncInit Error : cannot open [%08x]\n"};
const export_sig_t kExports_libScePad_1240[] = {
    {"scePadVrControllerSetTriggerEffects", 0x84c0u},
};
const export_anchor_t kAnchor_libScePad_1240 = {0x1b630u, "/dev/ctrlp_sync"};
const export_table_t kTables_libScePad[] = {
    {1423, kExports_libScePad_1423, 1, &kAnchor_libScePad_1423},
    {1360, kExports_libScePad_1360, 3, &kAnchor_libScePad_1360},
    {1240, kExports_libScePad_1240, 1, &kAnchor_libScePad_1240},
};

// PS5_KERNEL_PROT_CPU_EXEC: the module info's segment flags are read=1, write=2, execute=4.
constexpr int32_t kSegmentExecutable = 4;

struct SenseModule {
    bool tried = false;
    int handle = -1;
    uintptr_t base = 0;
    ModuleInfo info = {};
    const export_table_t *table = nullptr;
};
SenseModule g_sense;

// libScePad's loaded image, and the table whose anchor sits in it. Once per process.
bool sense_module() {
    if (g_sense.tried)
        return g_sense.handle >= 0 && g_sense.base != 0;
    g_sense.tried = true;
    g_sense.handle = load_sysmodule(0, "libScePad");
    if (g_sense.handle < 0)
        return false;
    g_sense.base = module_base(g_sense.handle, "libScePad.sprx", &g_sense.info);
    if (g_sense.base == 0)
        return false;
    uintptr_t base = g_sense.base;
    g_sense.table = module_table(g_sense.handle, "libScePad.sprx", kTables_libScePad,
                                 sizeof kTables_libScePad / sizeof *kTables_libScePad, &base,
                                 false /* never scan */);
    return true;
}

// The table's address for `name`, or 0 when this build's table has no row for it.
uintptr_t sense_table(const char *name, uint32_t *offset) {
    if (g_sense.table == nullptr)
        return 0;
    for (size_t i = 0; i < g_sense.table->count; i++)
        if (std::strcmp(g_sense.table->exports[i].name, name) == 0) {
            *offset = g_sense.table->exports[i].offset;
            return g_sense.base + g_sense.table->exports[i].offset;
        }
    return 0;
}

// Whether `address` is inside one of libScePad's executable segments.
bool sense_in_code(uintptr_t address) {
    if (address == 0)
        return false;
    for (uint32_t i = 0; i < g_sense.info.nseg && i < 4; i++)
        if ((g_sense.info.seg[i].prot & kSegmentExecutable) &&
            address >= g_sense.info.seg[i].addr &&
            address - g_sense.info.seg[i].addr < g_sense.info.seg[i].size)
            return true;
    return false;
}

// One line per setter: the table's address (or -) with its offset, the loader's import address (or
// -), which one is used, and, when both exist, whether they are the same address.
void log_sense_bind(const char *name, uintptr_t table, uint32_t offset, uintptr_t imported,
                    uintptr_t used) {
    char table_text[40], import_text[32];
    if (table != 0)
        std::snprintf(table_text, sizeof table_text, "%p (+0x%x)", reinterpret_cast<void *>(table),
                      (unsigned)offset);
    else
        std::snprintf(table_text, sizeof table_text, "-");
    if (imported != 0)
        std::snprintf(import_text, sizeof import_text, "%p", reinterpret_cast<void *>(imported));
    else
        std::snprintf(import_text, sizeof import_text, "-");
    const char *source = used == 0 ? "off" : used == table ? "table" : "import";
    char note[96];
    if (table != 0 && imported != 0)
        std::snprintf(note, sizeof note, ", import %s the table",
                      imported == table ? "matches" : "differs from");
    else if (table != 0)
        std::snprintf(note, sizeof note, ", no import to compare");
    else if (imported != 0 && !sense_in_code(imported))
        std::snprintf(note, sizeof note, ", import not in libScePad's code");
    else if (imported != 0)
        std::snprintf(note, sizeof note, ", no table row for this build");
    else
        std::snprintf(note, sizeof note, ", no table row and no import");
    logf("hmd2: Sense %s: table %s, import %s, using %s%s", name, table_text, import_text, source,
         note);
}

// The address to call for `name`: the anchor-checked table's, else the guarded import, else 0.
uintptr_t sense_choice(const char *name, uintptr_t imported) {
    uint32_t offset = 0;
    const uintptr_t table = sense_table(name, &offset);
    const uintptr_t used = table != 0 ? table : sense_in_code(imported) ? imported : 0;
    log_sense_bind(name, table, offset, imported, used);
    return used;
}

// Binds and logs the four setters once. setup() calls it after the resolution probe; the setters
// themselves call it again, which is a no-op when it already ran.
void bind_sense() {
    static bool bound = false;
    if (bound)
        return;
    bound = true;
    if (!sense_module()) {
        logf("hmd2: Sense setters: libScePad unavailable (handle 0x%x), off", g_sense.handle);
        return;
    }
    sense_vibration_mode = reinterpret_cast<int (*)(int, int)>(sense_choice(
        "scePadVrControllerSetVibrationMode",
        reinterpret_cast<uintptr_t>(&scePadVrControllerSetVibrationMode)));
    sense_vibration = reinterpret_cast<int (*)(int, uint8_t)>(sense_choice(
        "scePadVrControllerSetVibration",
        reinterpret_cast<uintptr_t>(&scePadVrControllerSetVibration)));
    sense_trigger_effect = reinterpret_cast<int (*)(int, const void *)>(sense_choice(
        "scePadVrControllerSetTriggerEffect",
        reinterpret_cast<uintptr_t>(&scePadVrControllerSetTriggerEffect)));
    sense_trigger_effects = reinterpret_cast<int (*)(int, int, const void *)>(sense_choice(
        "scePadVrControllerSetTriggerEffects",
        reinterpret_cast<uintptr_t>(&scePadVrControllerSetTriggerEffects)));
}

// -- adaptive triggers --------------------------------------------------------
// The DualSense's setter is a public libScePad export, imported at link time: the packaging tool turns the stub's
// symbol into its NID (2JgFB2n9oUM), which the loader binds from libScePad at load. That is the same NID AstroBotVR2
// resolves at runtime, and the reason to use it here: sceKernelDlsym matches the name table, which on 13.60 does not
// see this export. The import cannot be missing on a firmware the app runs on: libScePad has exported the DualSense
// setter at this NID from 5.50 through 13.60 (AstroBotVR2's profiles and the public NID tables), and a title with a
// missing import would not load at all. The Sense controllers' both-hands setter is one of the four bound above
// (its 13.60 and 12.40 rows and its import); the singular one-hand export is bound and logged but not called.
int g_pad_trigger = 0;   // 0 not logged yet, 1 the link-time import is in use

bool bind_pad_trigger() {
    if (g_pad_trigger > 0)
        return true;
    g_pad_trigger = 1;
    logf("hmd2: DualSense trigger effects bound by NID 2JgFB2n9oUM (link-time import, %p)",
         reinterpret_cast<void *>(scePadSetTriggerEffect));
    return true;
}

// -- textures ---------------------------------------------------------------
// GFX10 texture-descriptor codes, as PS5VR's eng_agc_writer.c names them.
constexpr uint32_t kFormat8_8_8_8Unorm = 56;
constexpr uint32_t kSelX = 4, kSelY = 5, kSelZ = 6, kSelW = 7;
constexpr uint32_t kRsrcImg2D = 9;
constexpr uint32_t kSw64kbRX = 27;

// A 2D texture descriptor pointing at a tiled B8G8R8A8 surface: format
// 8_8_8_8_UNORM with the Z,Y,X,W swizzle (memory B,G,R,A -> shader R,G,B,A)
// and the colour block's SW_64KB_R_X tiling, which is what the eye buffers
// below are laid out in. The field placement is eng_agc_writer.c's
// build_tsharp_2d_internal, unchanged except for the swizzle and the tiling.
bool build_eye_descriptor(uint32_t out[8], uint64_t address, uint32_t width, uint32_t height) {
    if (address == 0 || (address & 0xffffu) != 0 || width == 0 || height == 0)
        return false;
    const uint32_t wm1 = width - 1;
    std::memset(out, 0, 8 * sizeof(uint32_t));
    out[0] = static_cast<uint32_t>(address >> 8);
    out[1] = static_cast<uint32_t>(address >> 40) | (kFormat8_8_8_8Unorm << 20) | ((wm1 & 3u) << 30);
    out[2] = ((wm1 >> 2) & 0xfffu) | ((height - 1u) << 14);
    out[3] = kSelZ | (kSelY << 3) | (kSelX << 6) | (kSelW << 9) | (kRsrcImg2D << 28) |
             (kSw64kbRX << 20);
    out[5] = 7u << 20;
    return true;
}

// A 2D descriptor for a linear RGBA8 surface with pitch == width: the same
// fields HLA-PSVR2's tsharp_rgba8 fills (psvr2.c:1230-1237), which is their
// hardware-validated encoding. No tiling bits and the X,Y,Z,W swizzle (memory
// R,G,B,A -> shader R,G,B,A); a RADV host-visible buffer from vkMapMemory is
// exactly this, and the mapped address is what the console samples.
bool build_linear_descriptor(uint32_t out[8], uint64_t address, uint32_t width, uint32_t height) {
    if (address == 0 || (address & 0xffu) != 0 || width == 0 || height == 0 || width > 16384 ||
        height > 16384)
        return false;
    const uint32_t wm1 = width - 1;
    std::memset(out, 0, 8 * sizeof(uint32_t));
    out[0] = static_cast<uint32_t>(address >> 8);
    out[1] = static_cast<uint32_t>(address >> 40) | (kFormat8_8_8_8Unorm << 20) | ((wm1 & 3u) << 30);
    out[2] = (((wm1 >> 2) & 0xfffu) | ((height - 1u) << 14));
    out[3] = kSelX | (kSelY << 3) | (kSelZ << 6) | (kSelW << 9) | (kRsrcImg2D << 28);
    return true;
}

// The per-frame layer Hmd2 reads in SetParam: the layer type, the texture size,
// the sampler and the per-eye viewports (left half, right half of one
// side-by-side image), both eyes' field of view, the device pose and the
// predicted display time. Field placement as PS5VR's app_vr.c submit() writes
// it; that file is the only description of this structure.
void build_frame_layer(uint8_t out[kParamLayerBytes], const Pose &pose, uint64_t time,
                       uint64_t frame, const float fov[4]) {
    std::memset(out, 0, kParamLayerBytes);
    uint32_t *u = reinterpret_cast<uint32_t *>(out);
    const uint32_t tw = 2 * s.eye_w, th = s.eye_h;
    // The headset's own field of view, not an inflated one: HLA-PSVR2 passes
    // the render FOV with plain viewports (no overscan) and the headset fills
    // the edges itself. The right eye has out/in swapped.
    const float right[4] = {fov[1], fov[0], fov[2], fov[3]};

    u[0x00 / 4] = 0x10;                              // layer type: SBS eye pair
    u[0x08 / 4] = tw;
    u[0x0c / 4] = th;
    u[0x10 / 4] = tw;
    u[0x14 / 4] = th;
    u[0x18 / 4] = 0x92;                              // sampler: clamp modes
    u[0x1c / 4] = 0x00fff000;                        // sampler: max LOD
    u[0x20 / 4] = 0x05500000;                        // sampler: bilinear
    u[0x28 / 4] = s.eye_w;                           // left half: w, h
    u[0x2c / 4] = s.eye_h;
    u[0x38 / 4] = s.eye_w;                           // right half: w, h, x offset
    u[0x3c / 4] = s.eye_h;
    u[0x40 / 4] = s.eye_w;
    std::memcpy(out + 0x48, fov, 16);                // left eye tangents
    std::memcpy(out + 0x58, right, 16);              // right eye tangents
    std::memcpy(out + 0x68, pose.pos, 12);
    std::memcpy(out + 0x74, pose.quat, 16);
    std::memcpy(out + 0x88, &time, 8);               // predicted display time
    std::memcpy(out + 0x90, &frame, 8);
    u[0x98 / 4] = 100;
    u[0xa0 / 4] = s.eye_w;                           // render (output) size per eye
    u[0xa4 / 4] = s.eye_h;
    u[0xa8 / 4] = s.eye_w;
    u[0xac / 4] = s.eye_h;
}

// -- pose -------------------------------------------------------------------
// One eye pose at result+pos_off/quat_off. Valid only when the twelve bytes are
// finite metres inside the tracking volume; a tracker that reports zeroes or
// garbage leaves it untracked and the caller falls back to the head pose plus
// its own IPD.
bool read_eye_pose(const uint8_t *result, size_t pos_off, size_t quat_off, Pose *out) {
    float pos[3];
    float quat[4];
    std::memcpy(pos, result + pos_off, sizeof pos);
    std::memcpy(quat, result + quat_off, sizeof quat);
    for (int i = 0; i < 3; i++)
        if (!(pos[i] == pos[i]) || pos[i] > 20.0f || pos[i] < -20.0f)
            return false;
    for (int i = 0; i < 4; i++)
        if (!(quat[i] == quat[i]))
            return false;
    const float length = quat[0] * quat[0] + quat[1] * quat[1] + quat[2] * quat[2] +
                         quat[3] * quat[3];
    if (!(length > 0.25f) || length > 4.0f)
        return false;
    std::memcpy(out->pos, pos, sizeof pos);
    std::memcpy(out->quat, quat, sizeof quat);
    out->tracked = true;
    return true;
}

Pose query_pose(uint64_t time) {
    // An untracked result is reported as such, but with the last good values
    // rather than the origin: those are also the pose submitted with the frame
    // Hmd2 reprojects, and the caller holds its render pose. HLA-PSVR2 does the
    // same in sess_head() (xr_session.c:64-80): the last device and eye poses
    // stand in for a dropped tracker, so the image is warped from where it was
    // drawn, not from the tracking origin.
    Pose pose = s.held;
    pose.tracked = false;
    s.eye[0] = s.held_eye[0];
    s.eye[1] = s.held_eye[1];
    if (sceVrTracker2GetResult == nullptr || s.hmd < 0)
        return pose;
    uint8_t result[0x400];
    uint8_t param[0x20];
    std::memset(param, 0, sizeof param);
    *reinterpret_cast<uint32_t *>(param + 0x00) = 0x20;
    *reinterpret_cast<int32_t *>(param + 0x04) = s.hmd;
    *reinterpret_cast<uint64_t *>(param + 0x10) = time;
    std::memset(result, 0, sizeof result);
    if (sceVrTracker2GetResult(param, result) != 0)
        return pose;
    // +4 valid, +0x60 position, +0x70 orientation (x,y,z,w).
    if (*reinterpret_cast<uint32_t *>(result + 4) == 0)
        return pose;
    std::memcpy(pose.pos, result + 0x60, 12);
    std::memcpy(pose.quat, result + 0x70, 16);
    pose.tracked = true;

    // The eye poses are free, the tracker fills them in the same block: left at
    // +0xa0/+0xb0, right at +0xe0/+0xf0 (HLA-PSVR2 psvr2.c:681-718). Only kept
    // when both are valid and the pair is a head's width apart.
    Pose left = {{0, 0, 0}, {0, 0, 0, 1}, false};
    Pose right = left;
    if (read_eye_pose(result, 0xa0, 0xb0, &left) && read_eye_pose(result, 0xe0, 0xf0, &right)) {
        const float dx = right.pos[0] - left.pos[0];
        const float dy = right.pos[1] - left.pos[1];
        const float dz = right.pos[2] - left.pos[2];
        const float separation = dx * dx + dy * dy + dz * dz;
        if (separation >= 0.02f * 0.02f && separation <= 0.12f * 0.12f) {
            s.eye[0] = left;
            s.eye[1] = right;
            s.held_eye[0] = left;
            s.held_eye[1] = right;
        }
    }
    s.held = pose;
    return pose;
}

int pick_user() {
    // The user service answers nothing until it is initialised; without this
    // the lookups fail, the fallback 0xff reaches sceHmd2Open and it returns
    // 0x809b0001 (HLA-PSVR2 psvr2.c:1110-1112 initialises first). A second
    // initialise just returns "already initialised", which is fine.
    sceUserServiceInitialize(nullptr);
    int users[4] = {-1, -1, -1, -1};
    if (sceUserServiceGetLoginUserIdList(users) == 0 && users[0] >= 0)
        return users[0];
    int user = -1;
    if (sceUserServiceGetInitialUser(&user) == 0 && user >= 0)
        return user;
    return 0xff;  // what PS5VR passes when it has no user
}

// -- teardown ---------------------------------------------------------------
// Undoes setup() in reverse order. Every step is guarded by the flag that says
// it succeeded, so it is safe on a half-initialised session (an init that
// failed part-way) and safe to call twice (the init error path and shutdown()).
void teardown() {
    s.active = false;
    s.frame_open = false;

    // The TV mirror goes first and on its own: while it is on, Hmd2 owns the
    // two work areas, so they are only given back after a disable that
    // succeeded (a failed one leaves them to the process's end, like every
    // other leak-on-timeout here). Before VR mode off, so the TV returns to the
    // console's own output while reprojection still runs.
    if (s.mirror_on) {
        const int rc = sceHmd2ReprojectionDisableMirroring();
        logf("hmd2: TV mirror off (0x%08x)", (unsigned)rc);
        if (rc == 0) s.mirror_on = false;
    }

    // Leave VR mode first, and independently of the VideoOut port: setup()
    // enables VR mode before it opens the port, so a failed open still has VR
    // mode to disable. Reprojection keeps sampling the last buffer, so it has
    // to stop before the buffers are unregistered.
    const bool had_port = s.vh >= 0;
    const bool had_vr_mode = s.vr_mode;
    int disable_rc = 0;
    if (had_vr_mode) {
        disable_rc = sceHmd2ReprojectionDisableVrMode();
        s.vr_mode = false;
    }

    int unregister_rc = 0;
    int close_rc = 0;
    if (had_port) {
        if (s.registered) {
            for (int i = 0; i < 50; i++) {
                unregister_rc = sceVideoOutUnregisterBuffers(s.vh, 0);
                if (unregister_rc != kVideoOutBusy)
                    break;
                sceKernelUsleep(10000);
            }
            s.registered = false;
        }
        close_rc = sceVideoOutClose(s.vh);
        s.vh = -1;
    }
    if (had_port) {
        logf("hmd2: stopped after %d frames (unregister 0x%08x close 0x%08x disable VR mode "
             "0x%08x)", s.submits, (unsigned)unregister_rc, (unsigned)close_rc,
             (unsigned)disable_rc);
    } else if (had_vr_mode) {
        logf("hmd2: VR mode off without a VideoOut port (disable 0x%08x)", (unsigned)disable_rc);
    }

    if (s.tracker_up || s.tracker_inited) {
        // Unregister the Sense controllers first: their pad handles are the
        // GetResult handles register_controller() took, and the tracker is
        // finalized below.
        for (int slot = 0; slot < 2; ++slot) {
            if (s.controllers[slot] >= 0 && sceVrTracker2UnregisterDevice != nullptr) {
                const int rc = sceVrTracker2UnregisterDevice(s.controllers[slot]);
                logf("hmd2: UnregisterDevice(%s Sense pad 0x%x) -> 0x%08x",
                     slot == 0 ? "right" : "left", s.controllers[slot], (unsigned)rc);
            }
            s.controllers[slot] = -1;
        }
        const int r1 = s.tracker_up ? sceVrTracker2UnregisterDevice(s.hmd) : 0;
        const int r2 = s.tracker_inited ? sceVrTracker2Finalize() : 0;
        logf("hmd2: tracker down (unregister 0x%08x finalize 0x%08x)", (unsigned)r1,
             (unsigned)r2);
        s.tracker_up = false;
        s.tracker_inited = false;
    }
    if (s.reproj_up) {
        const int r = sceHmd2ReprojectionTerminate();
        logf("hmd2: reprojection down (0x%08x)", (unsigned)r);
        s.reproj_up = false;
    }
    if (s.gaze_active && sceHmd2InternalGazeStop != nullptr) {
        const int r = sceHmd2InternalGazeStop();
        logf("hmd2: [gaze] InternalGazeStop -> 0x%08x", (unsigned)r);
    }
    // the exports stay bound (the library is still loaded); a later session starts the stream again
    s.gaze_active = false;
    s.gaze_started_us = s.gaze_logged_us = 0;
    s.gaze_last_stamp = 0;
    s.gaze_rate_logged = false;
    s.gaze_logs = 0;
    s.gaze_polls = s.gaze_new_samples = 0;
    if (s.hmd >= 0) {
        const int r = sceHmd2Close(s.hmd);
        logf("hmd2: sceHmd2Close(0x%x) -> 0x%08x", s.hmd, (unsigned)r);
        s.hmd = -1;
    }
    if (s.hmd2_up) {
        const int r = sceHmd2Terminate();
        logf("hmd2: sceHmd2Terminate -> 0x%08x", (unsigned)r);
        s.hmd2_up = false;
    }
    s.inited = false;
    s.active = false;
    direct_free(&s.reproj_display, s.reproj_display_bytes, s.reproj_display_off);
    direct_free(&s.reproj_work, s.reproj_work_bytes, s.reproj_work_off);
    direct_free(&s.eye_mem, s.eye_mem_bytes, s.eye_mem_off);
    direct_free(&s.tracker_mem, s.tracker_mem_bytes, s.tracker_mem_off);
    s.reproj_display_bytes = s.reproj_work_bytes = s.eye_mem_bytes = s.tracker_mem_bytes = 0;
    s.reproj_display_off = s.reproj_work_off = s.eye_mem_off = s.tracker_mem_off = -1;
    // The mirror's work areas are Hmd2's while mirroring is on; a disable that
    // failed above means they are left to the process's end.
    if (!s.mirror_on) {
        direct_free(&s.mirror_display, s.mirror_display_bytes, s.mirror_display_off);
        direct_free(&s.mirror_work, s.mirror_work_bytes, s.mirror_work_off);
        s.mirror_display_bytes = s.mirror_work_bytes = 0;
        s.mirror_display_off = s.mirror_work_off = -1;
        s.mirror_display_query = 0;
    } else {
        logf("hmd2: TV mirror would not turn off; its work and display memory stay allocated");
    }
    s.mirror = false;
    s.image_bytes = 0;
    s.submits = 0;
    s.npending = 0;
    s.have_last = false;
    s.held = Pose{{0, 0, 0}, {0, 0, 0, 1}, false};
    s.held_eye[0] = s.held_eye[1] = s.held;
    s.eye[0] = s.eye[1] = s.held;
    s.last_begin_us = s.last_display_us = s.last_work_us = s.frame_started_us = 0;
    s.repeated = s.queue_full = s.missed = 0;
    s.pace_nap = s.pace_call = s.pace_ahead = s.pace_step = s.pace_n = 0;
    s.external = false;
    s.image_width = s.image_height = 0;
    for (int i = 0; i < kMaxBuffers; i++) {
        s.ext_address[i] = nullptr;
        s.ext_bytes[i] = 0;
    }
}

// -- setup ------------------------------------------------------------------
// After EnableVrMode the headset's USB-C DisplayPort link retrains for about a
// second; flips sent before the display scans out wedged Hmd2's queue for the
// rest of the process (HLA-PSVR2 saw it in a hosted title that flipped 1 ms
// after EnableVrMode). Wait until the VR port counts three vblanks, at most
// 5 s, and carry on either way: a display that never counts is still worth
// reporting and the rest of the run is bounded.
void wait_display_live() {
    uint64_t status[32] = {};
    const uint64_t started = sceKernelGetProcessTime();
    uint64_t first = ~0ull, count = 0;
    int rc = -1;
    while (sceKernelGetProcessTime() - started < 5000000) {
        std::memset(status, 0, sizeof status);
        rc = sceVideoOutGetVblankStatus(s.vh, status);
        count = status[0];
        if (rc == 0 && first == ~0ull)
            first = count;
        if (rc == 0 && count >= first + 3)
            break;
        sceKernelUsleep(5000);
    }
    logf("hmd2: display live after %.0f ms (vblank rc 0x%08x count %llu -> %llu)",
         (double)(sceKernelGetProcessTime() - started) / 1000.0, (unsigned)rc,
         (unsigned long long)(first == ~0ull ? 0 : first), (unsigned long long)count);
}

bool open_video_out() {
    const uint32_t tw = 2 * s.eye_w;
    for (int i = 0; i < s.buffers; i++) {
        uint32_t descriptor[8];
        if (s.external) {
            if (!build_linear_descriptor(descriptor,
                                         reinterpret_cast<uint64_t>(s.ext_address[i]), tw, s.eye_h))
                return fail("texture descriptor (linear RGBA8)", -1);
        } else {
            uint8_t *image =
                static_cast<uint8_t *>(s.eye_mem) + static_cast<size_t>(i) * s.image_bytes;
            if (!build_eye_descriptor(descriptor, reinterpret_cast<uint64_t>(image), tw, s.eye_h))
                return fail("texture descriptor", -1);
        }
        std::memset(s.layers[i], 0, kLayerBytes);
        *reinterpret_cast<uint32_t *>(s.layers[i]) = 0x10;   // the same texture twice
        std::memcpy(s.layers[i] + 0x04, descriptor, sizeof descriptor);
        std::memcpy(s.layers[i] + 0x24, descriptor, sizeof descriptor);
        s.sets[i].layers = s.layers[i];
        s.sets[i].count = 1;
    }
    Hmd2VideoOutBuffer buffers[kMaxBuffers];
    std::memset(buffers, 0, sizeof buffers);
    for (int i = 0; i < s.buffers; i++)
        buffers[i].data = &s.sets[i];

    uint8_t attribute[kAttrBytes];
    std::memset(attribute, 0, sizeof attribute);
    sceVideoOutSetBufferAttribute2(attribute, kVideoOutFormatB8G8R8A8, 0 /* 64 KiB R_X tiles */, tw,
                                   s.eye_h, 0, 0, 0);
    int rc = sceVideoOutRegisterBuffers2(s.vh, 0, 0, buffers, s.buffers, attribute, 0x10, nullptr);
    logf("hmd2: RegisterBuffers2 (%d x %ux%u) -> 0x%08x", s.buffers, tw, s.eye_h, (unsigned)rc);
    if (rc != 0)
        return fail("sceVideoOutRegisterBuffers2", rc);
    s.registered = true;

    const int c1 = sceVideoOutConfigureOutput(s.vh, kVrMode120Hz, nullptr, nullptr, 0);
    const int c2 = sceHmd2ReprojectionSetRenderConfig(1, 0, 0);   // half-rate rendering
    logf("hmd2: ConfigureOutput (120 Hz) -> 0x%08x, SetRenderConfig(half rate) -> 0x%08x",
         (unsigned)c1, (unsigned)c2);
    // The link has to be live before the first flip, not merely VR mode on.
    wait_display_live();
    return true;
}

// The TV mirror, Hmd2's social screen: the compositor puts the headset's view
// on the TV, so it also reaches the system's own recording. It is the sequence
// both reference runtimes use -- HLA-PSVR2's mirror_apply (psvr2.c:1239) and
// PS5VR's app_vr.c:529-566 -- with the same option word ({1}: the view, as
// Horizon Call of the Mountain sets it) and the two work areas Hmd2 asks to be
// handed. Applied before VR mode, as both do.
//
// Not fatal: a mirror that Hmd2 refuses costs the TV, not the session. Every
// pointer is checked (the exports are optional, and setup() only resolves them
// when MIRROR=1), every return code is checked, and each failure leaves the
// mirror off, logs one line and lets VR run.
void mirror_start() {
    if (s.mirror_on)
        return;
    if (sceHmd2ReprojectionGetMirroringWorkMemorySizeAlign == nullptr ||
        sceHmd2ReprojectionGetMirroringDisplayBufferSizeAlign == nullptr ||
        sceHmd2ReprojectionSetMirroringOption == nullptr ||
        sceHmd2ReprojectionEnableMirroring == nullptr ||
        sceHmd2ReprojectionDisableMirroring == nullptr) {
        s.mirror = false;
        logf("hmd2: TV mirror off: the mirroring exports are not resolved; VR continues");
        return;
    }
    const SizeAlign work = sceHmd2ReprojectionGetMirroringWorkMemorySizeAlign();
    const SizeAlign display = sceHmd2ReprojectionGetMirroringDisplayBufferSizeAlign();
    logf("hmd2: mirror memory work 0x%llx (align 0x%llx), display 0x%llx (align 0x%llx)",
         (unsigned long long)work.size, (unsigned long long)work.align,
         (unsigned long long)display.size, (unsigned long long)display.align);
    if (work.size == 0 || display.size == 0) {
        s.mirror = false;
        logf("hmd2: TV mirror off: Hmd2 reported a zero work or display size; VR continues");
        return;
    }
    s.mirror_display_query = display.size;
    // PS5VR's alignment guard: the queried alignment is a hint, and direct
    // memory wants at least 64 KiB.
    const size_t work_align = work.align > 0x10000 ? work.align : 0x10000;
    const size_t display_align = display.align > 0x10000 ? display.align : 0x10000;
    if (s.mirror_work == nullptr)
        s.mirror_work = direct_alloc(work.size, work_align, "mirror work", &s.mirror_work_off,
                                     &s.mirror_work_bytes);
    if (s.mirror_display == nullptr)
        s.mirror_display = direct_alloc(display.size, display_align, "mirror display",
                                        &s.mirror_display_off, &s.mirror_display_bytes);
    if (s.mirror_work == nullptr || s.mirror_display == nullptr) {
        s.mirror = false;
        logf("hmd2: TV mirror off: its work or display memory is unavailable; VR continues");
        return;
    }
    const uint32_t option[8] = {1, 0, 0, 0, 0, 0, 0, 0};
    const int option_rc = sceHmd2ReprojectionSetMirroringOption(option);
    void *param[2] = {s.mirror_work, s.mirror_display};
    const int enable_rc = sceHmd2ReprojectionEnableMirroring(param);
    s.mirror_on = enable_rc == 0;   // EnableMirroring owns the work areas, so it decides
    s.mirror = s.mirror_on;
    if (!s.mirror_on) {
        logf("hmd2: TV mirror off: option 0x%08x enable 0x%08x; VR continues",
             (unsigned)option_rc, (unsigned)enable_rc);
        return;
    }
    logf("hmd2: TV mirror on: option 0x%08x enable 0x%08x", (unsigned)option_rc,
         (unsigned)enable_rc);
}

bool setup(const Config &config) {
    if (s.inited)
        return true;
    s.failed = false;
    s.error = {"", 0};
    s.fw = 0;
    s.submits = 0;
    s.errors = 0;
    s.external = config.external != nullptr && config.external_count > 0;
    if (s.external) {
        if (config.external_count > kMaxBuffers) {
            s.error = {"external eye buffers", -1};
            logf("hmd2: %d external eye buffers, at most %d", config.external_count, kMaxBuffers);
            return false;
        }
        s.image_width = config.image_width;
        s.image_height = config.image_height;
        s.eye_w = s.image_width / 2;
        s.eye_h = s.image_height;
        s.buffers = config.external_count;
        s.image_bytes = static_cast<size_t>(s.image_width) * s.image_height * 4;
        bool ok = s.image_width >= 2 && s.image_height > 0 && (s.image_width & 1u) == 0;
        for (int i = 0; ok && i < s.buffers; i++) {
            s.ext_address[i] = config.external[i].address;
            s.ext_bytes[i] = config.external[i].bytes;
            if (s.ext_address[i] == nullptr || s.ext_bytes[i] < s.image_bytes ||
                (reinterpret_cast<uintptr_t>(s.ext_address[i]) & 0xffu) != 0)
                ok = false;
        }
        if (!ok) {
            s.error = {"external eye buffers (address or size)", -1};
            logf("hmd2: external eye buffers need %ux%u RGBA8, 256-byte aligned, %zu bytes each",
                 2 * s.eye_w, s.eye_h, s.image_bytes);
            return false;
        }
    } else {
        uint32_t eye = config.eye_size;
        if (eye < 128)
            eye = 128;
        eye = (eye + 127u) & ~127u;              // whole tiles
        if (eye > 4096)
            eye = 4096;
        s.eye_w = s.eye_h = eye;
        s.buffers =
            config.buffers < 1 ? 1 : config.buffers > kMaxBuffers ? kMaxBuffers : config.buffers;
    }
    s.user = config.user_id >= 0 ? config.user_id : pick_user();
    s.mirror = config.mirror;
    logf("hmd2: user %d, eye %ux%u x%d buffers%s", s.user, 2 * s.eye_w, s.eye_h, s.buffers,
         s.external ? " (external, linear RGBA8)" : "");

    // From here on every failure unwinds the steps that already succeeded, so
    // init() leaves no direct memory or driver state behind and can be retried
    // in the same process.
    auto abort_setup = []() -> bool {
        teardown();
        s.failed = true;
        return false;
    };

    const char *missing = nullptr;
    int handle = load_sysmodule(kSysmoduleHmd2, "libSceHmd2");
    // Log only: what each resolution route sees for the optional functions. It runs even when the
    // required resolve below fails, so a firmware without a table still says why. No address is used.
    log_resolve_probe(handle);
    // The four Sense setters: one line each with the table's address, the import's and the one used.
    // Bound here so every run has the lines, whether or not a controller moves.
    bind_sense();
    if (handle < 0 || !resolve_module(handle, "libSceHmd2.sprx", kHmd2Slots, kSlots(kHmd2Slots),
                                      kTables_libSceHmd2,
                                      sizeof kTables_libSceHmd2 / sizeof *kTables_libSceHmd2,
                                      &missing)) {
        s.error.step = missing != nullptr ? missing : "load libSceHmd2";
        s.error.rc = handle < 0 ? handle : 0;    // the resolve log has the detail
        return abort_setup();
    }
    // The mirroring exports are optional: MIRROR=0 does not resolve them at
    // all, and a library or firmware without them leaves the mirror off rather
    // than aborting the session. One line says why; VR continues.
    if (s.mirror) {
        const char *mirror_missing = nullptr;
        if (!resolve_module(handle, "libSceHmd2.sprx", kHmd2MirrorSlots,
                            kSlots(kHmd2MirrorSlots), kTables_libSceHmd2,
                            sizeof kTables_libSceHmd2 / sizeof *kTables_libSceHmd2, &mirror_missing,
                            false /* optional */)) {
            s.mirror = false;
            logf("hmd2: TV mirror off: libSceHmd2 does not provide %s; VR continues",
                 mirror_missing != nullptr ? mirror_missing : "the mirroring exports");
        }
    }
    handle = load_sysmodule(kSysmoduleVrTracker2, "libSceVrTracker2");
    if (handle < 0 || !resolve_module(handle, "libSceVrTracker2.sprx", kVrTracker2Slots,
                                      kSlots(kVrTracker2Slots), kTables_libSceVrTracker2,
                                      sizeof kTables_libSceVrTracker2 / sizeof *kTables_libSceVrTracker2,
                                      &missing)) {
        s.error.step = missing != nullptr ? missing : "load libSceVrTracker2";
        s.error.rc = handle < 0 ? handle : 0;
        return abort_setup();
    }

    uint8_t init_param[16];
    std::memset(init_param, 0, sizeof init_param);
    int rc = sceHmd2Initialize(init_param);
    logf("hmd2: sceHmd2Initialize -> 0x%08x", (unsigned)rc);
    if (rc != 0) {
        fail("sceHmd2Initialize", rc);
        return abort_setup();
    }
    s.hmd2_up = true;

    float fov[16];
    std::memset(fov, 0, sizeof fov);
    rc = sceHmd2GetFieldOfViewWithoutHandle(fov);
    std::memcpy(s.fov, fov, sizeof s.fov);
    logf("hmd2: GetFieldOfViewWithoutHandle -> 0x%08x: out %.4f in %.4f top %.4f bottom %.4f",
         (unsigned)rc, (double)fov[0], (double)fov[1], (double)fov[2], (double)fov[3]);
    if (rc != 0 || s.fov[0] <= 0.0f || s.fov[2] <= 0.0f) {
        fail("sceHmd2GetFieldOfViewWithoutHandle", rc);
        return abort_setup();
    }

    s.hmd = sceHmd2Open(s.user, 0, 0, nullptr);
    uint8_t info[64];
    std::memset(info, 0, sizeof info);
    rc = sceHmd2GetDeviceInformation(info);
    logf("hmd2: sceHmd2Open -> handle 0x%x, GetDeviceInformation -> 0x%08x (status %u worn %u "
         "lens %u mm)", s.hmd, (unsigned)rc, *reinterpret_cast<uint32_t *>(info), info[20], info[21]);
    if (s.hmd < 0) {
        fail("sceHmd2Open", s.hmd);
        return abort_setup();
    }
    s.device.status = *reinterpret_cast<uint32_t *>(info);
    s.device.worn = info[20] != 0;
    s.device.lens_mm = info[21];
    gaze_start();

    // Tracker, profile 0 (the only profile open to apps).
    uint32_t query[8] = {0x20, 0};
    uint32_t answer[8] = {0};
    rc = sceVrTracker2QueryMemory(query, answer);
    if (rc != 0) {
        fail("sceVrTracker2QueryMemory", rc);
        return abort_setup();
    }
    logf("hmd2: tracker work memory 0x%x bytes, align 0x%x", answer[1], answer[2]);
    s.tracker_mem = direct_alloc(answer[1], answer[2] > 0x10000 ? answer[2] : 0x10000, "tracker",
                                 &s.tracker_mem_off, &s.tracker_mem_bytes);
    if (s.tracker_mem == nullptr) {
        fail("tracker direct memory", -1);
        return abort_setup();
    }
    uint8_t ip[0x48];
    std::memset(ip, 0, sizeof ip);
    *reinterpret_cast<uint32_t *>(ip + 0x00) = 0x48;
    *reinterpret_cast<int32_t *>(ip + 0x08) = 700;
    *reinterpret_cast<int32_t *>(ip + 0x0c) = 700;
    *reinterpret_cast<uint64_t *>(ip + 0x10) = 0x1f00;
    *reinterpret_cast<uint64_t *>(ip + 0x18) = 0x1f00;
    *reinterpret_cast<void **>(ip + 0x20) = s.tracker_mem;
    *reinterpret_cast<uint32_t *>(ip + 0x28) = answer[1];
    *reinterpret_cast<uint32_t *>(ip + 0x2c) = answer[2];
    rc = sceVrTracker2Initialize(ip);
    if (rc == 0)
        s.tracker_inited = true;
    const int rc2 = rc == 0 ? sceVrTracker2RegisterDevice(0, s.hmd) : -1;
    logf("hmd2: sceVrTracker2Initialize -> 0x%08x, RegisterDevice(0, headset) -> 0x%08x",
         (unsigned)rc, (unsigned)rc2);
    if (rc != 0) {
        fail("sceVrTracker2Initialize", rc);
        return abort_setup();
    }
    if (rc2 != 0) {
        fail("sceVrTracker2RegisterDevice", rc2);
        return abort_setup();   // the tracker is initialized: Finalize it
    }
    s.tracker_up = true;

    // Reprojection: work and display memory, then Initialize (once per process).
    const SizeAlign work = sceHmd2ReprojectionQueryBufferSizeAlign();
    const SizeAlign display = sceHmd2ReprojectionQueryDisplayBufferSizeAlign();
    logf("hmd2: reprojection memory work 0x%llx (align 0x%llx), display 0x%llx (align 0x%llx)",
         (unsigned long long)work.size, (unsigned long long)work.align,
         (unsigned long long)display.size, (unsigned long long)display.align);
    s.reproj_work = direct_alloc(work.size, 0x10000, "reprojection work", &s.reproj_work_off,
                                 &s.reproj_work_bytes);
    s.reproj_display = direct_alloc(display.size, 0x10000, "reprojection display",
                                    &s.reproj_display_off, &s.reproj_display_bytes);
    if (s.reproj_work == nullptr || s.reproj_display == nullptr) {
        fail("reprojection direct memory", -1);
        return abort_setup();
    }
    uint8_t rp[72];
    std::memset(rp, 0, sizeof rp);
    *reinterpret_cast<void **>(rp + 0x00) = s.reproj_work;
    *reinterpret_cast<void **>(rp + 0x08) = s.reproj_display;
    *reinterpret_cast<uint32_t *>(rp + 0x10) = 256;
    *reinterpret_cast<int32_t *>(rp + 0x14) = 0x1f00;
    *reinterpret_cast<uint32_t *>(rp + 0x18) = 1;
    rc = sceHmd2ReprojectionInitialize(rp, nullptr);
    logf("hmd2: sceHmd2ReprojectionInitialize -> 0x%08x", (unsigned)rc);
    if (rc != 0) {
        fail("sceHmd2ReprojectionInitialize", rc);
        return abort_setup();
    }
    s.reproj_up = true;

    // Eye buffers: one direct-memory block, one side-by-side image per buffer.
    // In external mode the caller's mapped RADV buffers take their place.
    if (s.external) {
        for (int i = 0; i < s.buffers; i++)
            logf("hmd2: eye buffer %d: %ux%u linear RGBA8 at %p (%zu bytes)", i, 2 * s.eye_w,
                 s.eye_h, s.ext_address[i], s.ext_bytes[i]);
    } else {
        const size_t per_row_tiles = (2 * static_cast<size_t>(s.eye_w) + 127u) / 128u;
        const size_t rows = (s.eye_h + 127u) / 128u;
        s.image_bytes = per_row_tiles * rows * 0x10000u;
        s.eye_mem = direct_alloc(s.image_bytes * static_cast<size_t>(s.buffers), 0x10000,
                                 "eye buffers", &s.eye_mem_off, &s.eye_mem_bytes);
        if (s.eye_mem == nullptr) {
            fail("eye buffer direct memory", -1);
            return abort_setup();
        }
        logf("hmd2: eye image %zu bytes (%ux%u, 64 KiB R_X), %d buffers", s.image_bytes, 2 * s.eye_w,
             s.eye_h, s.buffers);
    }

    bind_vrhand();

    // The TV mirror, before VR mode (HLA-PSVR2 psvr2_output_start does the same,
    // "as Horizon does"). Harmless to skip or to fail: VR does not depend on it.
    if (s.mirror) mirror_start();

    // The VideoOut side, after VR mode is enabled - as Horizon and PS5VR do.
    rc = sceHmd2ReprojectionEnableVrMode(kVrMode120Hz);
    s.vr_mode = rc == 0;
    s.vh = sceVideoOutOpen(0xff, 32, 0, nullptr);
    logf("hmd2: ReprojectionEnableVrMode -> 0x%08x, VideoOutOpen(0xff, bus 32) -> 0x%x",
         (unsigned)rc, s.vh);
    if (s.vh < 0) {
        fail("sceVideoOutOpen(bus 32)", s.vh);
        return abort_setup();   // VR mode is on: teardown disables it
    }
    if (!open_video_out())
        return abort_setup();   // registered buffers and the port are undone

    s.buf = 0;
    s.frame = 0;
    s.last_begin_us = s.last_display_us = s.last_work_us = s.frame_started_us = 0;
    s.npending = 0;
    s.have_last = false;
    s.live_logged = false;
    s.repeated = s.queue_full = s.missed = 0;
    s.pace_nap = s.pace_call = s.pace_ahead = s.pace_step = s.pace_n = 0;
    s.submits = 0;
    s.errors = 0;
    s.frame_open = false;
    s.error = {"", 0};
    s.failed = false;
    s.inited = true;
    s.active = true;
    logf("hmd2: ready (firmware table %d, %u exports)", s.fw,
         (unsigned)(kSlots(kHmd2Slots) + (s.mirror ? kSlots(kHmd2MirrorSlots) : 0)));
    return true;
}

// -- frame submission -------------------------------------------------------
uint64_t now_us() {
    return sceKernelGetProcessTime();
}

void drop_pending(uint64_t frame) {
    for (int i = 0; i < s.npending; i++)
        if (s.pending[i].frame == frame) {
            s.pending[i] = s.pending[--s.npending];
            return;
        }
}

// SetParam + SubmitFlip for one frame. In external mode the image was written
// by the GPU and the caller waited on its fence, so there is no cache
// writeback (HLA-PSVR2 flushes nothing after vkCmdCopyImageToBuffer + fence).
bool submit_flip(uint32_t buf, uint64_t frame, uint64_t display, const Pose &pose) {
    alignas(16) uint8_t layer[kParamLayerBytes];
    build_frame_layer(layer, pose, display, frame, s.fov);
    struct {
        void *layers;
        int32_t count;
        int32_t pad;
        void *ext;
    } param = {layer, 1, 0, nullptr};
    if (!s.external && s.eye_mem != nullptr)
        flush_cpu_writes(static_cast<uint8_t *>(s.eye_mem) + static_cast<size_t>(buf) * s.image_bytes,
                         s.image_bytes);
    const int r1 = sceHmd2ReprojectionSetParam(buf, frame, &param, nullptr);
    const int r2 = sceVideoOutSubmitFlip(s.vh, static_cast<int>(buf), 2, static_cast<int64_t>(frame));
    if (r1 != 0 || r2 != 0) {
        if (s.errors++ < 20)
            logf("hmd2: frame %llu SetParam 0x%08x SubmitFlip 0x%08x", (unsigned long long)frame,
                 (unsigned)r1, (unsigned)r2);
        s.error = {r1 != 0 ? "sceHmd2ReprojectionSetParam" : "sceVideoOutSubmitFlip",
                   r1 != 0 ? r1 : r2};
    }
    return r1 == 0 && r2 == 0;
}

// A frame Hmd2 opened that will get no image of its own: show the last image
// again with the pose it was drawn for. Left in the queue, such a frame never
// frees its slot and every later BeginFrame waits out its retries (HLA-PSVR2:
// 66 ms and 12 fps in HL:A).
void show_last(uint64_t frame, uint64_t display) {
    drop_pending(frame);
    s.repeated++;
    if (s.have_last) {
        submit_flip(s.last_buf, frame, s.last_time != 0 ? s.last_time : display, s.last_pose);
        return;
    }
    const Pose still = {{0, 0, 0}, {0, 0, 0, 1}, false};
    submit_flip(0, frame, display, still);
}

}  // namespace

// -- public API -------------------------------------------------------------
void set_logger(Logger logger) {
    s.log = logger;
}

bool init(const Config &config) {
    return setup(config);
}

bool active() {
    return s.active;
}

bool wait_slot() {
    if (!s.active)
        return false;
    // The cadence starts from the previous BeginFrame, not a free-running
    // timer: a slow frame is not held back and a fast one is not queued
    // (HLA-PSVR2 psvr2.c:1431-1447, whose 18 ms-work case fell to 14.6 fps
    // when the wait was anchored anywhere else).
    const uint64_t entered = now_us();
    uint64_t nap = 0;
    if (s.last_begin_us != 0) {
        const uint64_t start = s.last_begin_us + kFrameUs - 300;
        if (start > entered) {
            nap = start - entered;
            if (nap > 3 * kFrameUs)
                nap = 3 * kFrameUs;
            sceKernelUsleep(static_cast<unsigned>(nap));
        }
    }
    s.pace_nap += nap;
    return true;
}

bool begin_frame() {
    if (!s.active)
        return false;
    // The gaze probe polls here: once a frame is plenty for its own throttle, and it keeps
    // logging when no application asks for a gaze pose.
    gaze();
    if (s.frame_open)   // the last frame was never submitted: draw it again
        return true;
    const uint64_t frame = s.frame + 1;
    // Frames two or more behind this one that were begun and never submitted
    // are abandoned; give them the last image so Hmd2's queue keeps moving.
    for (int i = 0; i < s.npending;) {
        if (s.pending[i].frame + 2 <= frame)
            show_last(s.pending[i].frame, s.pending[i].display);
        else
            i++;
    }
    const uint64_t entered = now_us();
    int rc = sceHmd2ReprojectionBeginFrame(frame);
    for (int tries = 0; rc == kVrQueueFull && tries < kMaxPendingQueueFull; tries++) {
        s.queue_full++;
        sceKernelUsleep(1000);
        rc = sceHmd2ReprojectionBeginFrame(frame);
    }
    if (rc != 0) {
        if (s.errors++ < 20)
            logf("hmd2: BeginFrame(%llu) -> 0x%08x", (unsigned long long)frame, (unsigned)rc);
        s.error = {"sceHmd2ReprojectionBeginFrame", rc};
        return false;
    }
    s.frame = frame;
    uint64_t display = 0;
    sceHmd2ReprojectionGetPredictedDisplayTime(frame, &display);
    if (display == 0)
        display = now_us() + 20000;
    s.display_time = display;
    s.pose = query_pose(display);
    if (!s.live_logged && display > now_us() + 2000) {
        s.live_logged = true;
        logf("hmd2: Hmd2 live at frame %llu (display %+lld us)",
             (unsigned long long)frame, (long long)(display - now_us()));
    }
    const uint64_t done = now_us();
    s.pace_call += done - entered;
    s.pace_ahead += display > done ? display - done : 0;
    s.pace_step += (s.last_display_us != 0 && display > s.last_display_us)
                       ? display - s.last_display_us
                       : 0;
    if (s.last_display_us != 0 && display > s.last_display_us + kFrameUs * 3 / 2)
        s.missed += static_cast<int>((display - s.last_display_us) / kFrameUs) - 1;
    // Pace against Hmd2's display time when this app has slack: wake a period
    // plus the flip latency before it, so the frame is rendered just in time
    // and not queued. A frame that needs most of the period is not held at
    // all (HLA-PSVR2 xr_session.c:601-621).
    const bool slack = s.last_work_us == 0 || s.last_work_us * 5 / 4 < kFrameUs * 8 / 10;
    if (slack && display > done + kLeadUs) {
        uint64_t nap = display - kLeadUs - done;
        if (nap > 3 * kFrameUs)
            nap = 3 * kFrameUs;
        sceKernelUsleep(static_cast<unsigned>(nap));
        s.pace_nap += nap;
    }
    s.pace_n++;
    s.last_display_us = display;
    s.last_begin_us = entered;
    s.frame_started_us = now_us();
    if (s.npending == kPendingFrames)
        show_last(s.pending[0].frame, s.pending[0].display);
    s.pending[s.npending].frame = frame;
    s.pending[s.npending].display = display;
    s.npending++;
    s.frame_open = true;
    return true;
}

EyeBuffer acquire() {
    EyeBuffer buffer = {s.buf, nullptr, 2 * s.eye_w, s.eye_h};
    if (s.external && s.ext_address[s.buf] != nullptr) {
        buffer.pixels = static_cast<uint8_t *>(s.ext_address[s.buf]);
    } else if (s.eye_mem != nullptr) {
        buffer.pixels = static_cast<uint8_t *>(s.eye_mem) + static_cast<size_t>(s.buf) * s.image_bytes;
    }
    return buffer;
}

bool submit() {
    return submit(s.pose);
}

bool submit(const Pose &render_pose) {
    return submit(render_pose, 0);
}

bool submit(const Pose &render_pose, uint64_t render_time_us) {
    if (!s.frame_open)
        return false;
    s.frame_open = false;
    const bool ok = submit_flip(static_cast<uint32_t>(s.buf), s.frame, render_time_us != 0 ? render_time_us : s.display_time, render_pose);
    drop_pending(s.frame);
    s.have_last = true;
    s.last_buf = static_cast<uint32_t>(s.buf);
    s.last_pose = render_pose;
    s.last_time = render_time_us;
    s.last_work_us = now_us() - s.frame_started_us;
    s.submits++;
    s.buf = (s.buf + 1) % s.buffers;
    return ok;
}

Pose predicted_pose() {
    return s.pose;
}

Poses predicted_poses() {
    Poses poses = {s.pose, s.eye[0], s.eye[1]};
    return poses;
}

Pose predicted_pose(uint64_t display_time_us) {
    if (!s.active)
        return Pose{{0, 0, 0}, {0, 0, 0, 1}, false};
    return query_pose(display_time_us);
}

bool register_controller(int tracker_handle, bool right_hand) {
    if (!s.tracker_inited || sceVrTracker2RegisterDevice == nullptr || tracker_handle < 0)
        return false;
    const int slot = right_hand ? 0 : 1;
    if (s.controllers[slot] == tracker_handle) return true;
    if (s.controllers[slot] >= 0) {
        if (sceVrTracker2UnregisterDevice != nullptr)
            sceVrTracker2UnregisterDevice(s.controllers[slot]);
        s.controllers[slot] = -1;
    }
    // The device ids are HLA-PSVR2's: 1 for the right Sense controller and 2 for
    // the left, registered against the scePad handle that GetResult then takes
    // (psvr2.c:469). UNVERIFIED on hardware (see hmd2.h).
    const int type = right_hand ? 1 : 2;
    const int rc = sceVrTracker2RegisterDevice(type, tracker_handle);
    logf("hmd2: RegisterDevice(%d, %s Sense pad 0x%x) -> 0x%08x", type,
         right_hand ? "right" : "left", tracker_handle, (unsigned)rc);
    if (rc != 0) return false;
    s.controllers[slot] = tracker_handle;
    return true;
}

int sense_set_vibration_mode(int handle, int mode) {
    bind_sense();
    if (sense_vibration_mode == nullptr)
        return kSenseVibrationUnavailable;
    return sense_vibration_mode(handle, mode);
}

int sense_set_vibration(int handle, uint8_t intensity) {
    bind_sense();
    if (sense_vibration == nullptr)
        return kSenseVibrationUnavailable;
    return sense_vibration(handle, intensity);
}

// -- the headset's own motor -------------------------------------------------
// sceHmd2SetVibration(handle, level): 0..25, one motor (AnyPS5 checks a level against 25 on a connected headset;
// AstroBotVR2 uses 1..25 and holds no longer than 2 s). libSceHmd2 does not export it by name on 13.60, and its
// offset is Ghost-VR's, HLA-PSVR2's and PS5VR's tables', not our own dump. PS5VR (GPL-3.0, app/src/vr_exports_*.h)
// has the row for every build it carries, and Ghost-VR 1.5.0 (GPL-3.0, pc/ps5xr/runtime/src/vr_exports.h) for
// 14.23 (14.00, 14.42), 6.50 and 6.02, so the offset comes from there wherever our anchor matches it: bound like
// the Sense exports, optional, and only through a table whose anchor matched (libSceHmd2's own, so the build
// is pinned before the offset is believed). Other firmware stays unbound and the motor stays still.
int (*sceHmd2SetVibration)(int handle, uint32_t level) = nullptr;
const Slot kHeadsetVibrationSlots[] = {
    {"sceHmd2SetVibration", reinterpret_cast<void **>(&sceHmd2SetVibration)},
};
const export_sig_t kExports_libSceHmd2Vibration_1423[] = {
    {"sceHmd2SetVibration", 0x2a9b0u},
};
const export_sig_t kExports_libSceHmd2Vibration_1360[] = {
    {"sceHmd2SetVibration", 0x2ae00u},
};
const export_sig_t kExports_libSceHmd2Vibration_1240[] = {
    {"sceHmd2SetVibration", 0x2a9f0u},
};
const export_sig_t kExports_libSceHmd2Vibration_1160[] = {
    {"sceHmd2SetVibration", 0x2a850u},
};
const export_sig_t kExports_libSceHmd2Vibration_1000[] = {
    {"sceHmd2SetVibration", 0x2a6c0u},
};
// PS5VR's vr_exports_900.h row, under the 9.00 anchor our core table already has (0x13b4e2).
const export_sig_t kExports_libSceHmd2Vibration_900[] = {
    {"sceHmd2SetVibration", 0x2aa90u},
};
const export_sig_t kExports_libSceHmd2Vibration_840[] = {
    {"sceHmd2SetVibration", 0x2a1b0u},
};
const export_sig_t kExports_libSceHmd2Vibration_761[] = {
    {"sceHmd2SetVibration", 0x236e0u},
};
const export_sig_t kExports_libSceHmd2Vibration_650[] = {
    {"sceHmd2SetVibration", 0x24fe0u},
};
const export_sig_t kExports_libSceHmd2Vibration_602[] = {
    {"sceHmd2SetVibration", 0x1dd70u},
};
const export_sig_t kExports_libSceHmd2Vibration_550[] = {
    {"sceHmd2SetVibration", 0x1c640u},
};
const export_table_t kTables_libSceHmd2Vibration[] = {
    {1423, kExports_libSceHmd2Vibration_1423, 1, &kAnchor_libSceHmd2_1423},
    {1360, kExports_libSceHmd2Vibration_1360, 1, &kAnchor_libSceHmd2_1360},
    {1240, kExports_libSceHmd2Vibration_1240, 1, &kAnchor_libSceHmd2_1240},
    {1160, kExports_libSceHmd2Vibration_1160, 1, &kAnchor_libSceHmd2_1160},
    {1000, kExports_libSceHmd2Vibration_1000, 1, &kAnchor_libSceHmd2_1000},
    {900, kExports_libSceHmd2Vibration_900, 1, &kAnchor_libSceHmd2_900},
    {840, kExports_libSceHmd2Vibration_840, 1, &kAnchor_libSceHmd2_840},
    {761, kExports_libSceHmd2Vibration_761, 1, &kAnchor_libSceHmd2_761},
    {650, kExports_libSceHmd2Vibration_650, 1, &kAnchor_libSceHmd2_650},
    {602, kExports_libSceHmd2Vibration_602, 1, &kAnchor_libSceHmd2_602},
    {550, kExports_libSceHmd2Vibration_550, 1, &kAnchor_libSceHmd2_550},
};
int g_headset_vibration = 0; // 0 not tried, 1 bound, -1 unavailable
int g_headset_vibration_logged = 0;
int g_headset_vibration_failures = 0;

bool bind_headset_vibration() {
    if (g_headset_vibration != 0)
        return g_headset_vibration > 0;
    g_headset_vibration = -1;
    const int handle = load_sysmodule(kSysmoduleHmd2, "libSceHmd2");
    if (handle >= 0 &&
        resolve_module(handle, "libSceHmd2.sprx", kHeadsetVibrationSlots, kSlots(kHeadsetVibrationSlots),
                       kTables_libSceHmd2Vibration, sizeof kTables_libSceHmd2Vibration / sizeof *kTables_libSceHmd2Vibration,
                       nullptr, false /* optional */, false /* never scan */)) {
        g_headset_vibration = 1;
        if (s.fw != 0)
            logf("hmd2: headset vibration bound at %p (sceHmd2SetVibration, %d.%02d table, anchor "
                 "checked)",
                 reinterpret_cast<void *>(sceHmd2SetVibration), s.fw / 100, s.fw % 100);
        else
            logf("hmd2: headset vibration bound at %p (sceHmd2SetVibration, by name)",
                 reinterpret_cast<void *>(sceHmd2SetVibration));
    } else {
        sceHmd2SetVibration = nullptr;
        logf("hmd2: sceHmd2SetVibration off on this firmware (no verified libSceHmd2 table), the headset stays still");
    }
    return g_headset_vibration > 0;
}

// The startup probe, once libSceHmd2 is loaded and before its required exports resolve: the lines
// appear even on a build whose core table does not match. It asks for the eight optional functions;
// the tables passed are the ones each bind uses, so a "table" address here is the address that bind
// takes, and a build without the anchor prints "-".
void log_resolve_probe(int hmd2_handle) {
    static bool logged = false;
    if (logged)
        return;
    logged = true;
    probe_one(hmd2_handle, "libSceHmd2.sprx", "libSceHmd2", {"sceHmd2SetVibration", "Al4qjNREVQQ"},
              kTables_libSceHmd2Vibration,
              sizeof kTables_libSceHmd2Vibration / sizeof *kTables_libSceHmd2Vibration);
    probe_one(hmd2_handle, "libSceHmd2.sprx", "libSceHmd2",
              {"sceHmd2InternalGazeStart", "r93FLEZ3BBk"}, kTables_libSceHmd2Gaze,
              sizeof kTables_libSceHmd2Gaze / sizeof *kTables_libSceHmd2Gaze);
    probe_one(hmd2_handle, "libSceHmd2.sprx", "libSceHmd2",
              {"sceHmd2InternalGazeStop", "IdYURdEdNFo"}, kTables_libSceHmd2Gaze,
              sizeof kTables_libSceHmd2Gaze / sizeof *kTables_libSceHmd2Gaze);
    probe_one(hmd2_handle, "libSceHmd2.sprx", "libSceHmd2",
              {"sceHmd2GazeGetResult", "lAoFUedcfqA"}, kTables_libSceHmd2Gaze,
              sizeof kTables_libSceHmd2Gaze / sizeof *kTables_libSceHmd2Gaze);
    const int pad_handle = load_sysmodule(0, "libScePad");
    probe_one(pad_handle, "libScePad.sprx", "libScePad",
              {"scePadVrControllerSetVibrationMode", "Wf6-PNCyY20"}, kTables_libScePad,
              sizeof kTables_libScePad / sizeof *kTables_libScePad);
    probe_one(pad_handle, "libScePad.sprx", "libScePad",
              {"scePadVrControllerSetVibration", "DGCwN1Lmmys"}, kTables_libScePad,
              sizeof kTables_libScePad / sizeof *kTables_libScePad);
    probe_one(pad_handle, "libScePad.sprx", "libScePad",
              {"scePadVrControllerSetTriggerEffect", "6Cdc9bbjrRY"}, kTables_libScePad,
              sizeof kTables_libScePad / sizeof *kTables_libScePad);
    probe_one(pad_handle, "libScePad.sprx", "libScePad",
              {"scePadVrControllerSetTriggerEffects", "v8P+9PRqg10"}, kTables_libScePad,
              sizeof kTables_libScePad / sizeof *kTables_libScePad);
}

int set_vibration(int level) {
    level = level < 0 ? 0 : level > 25 ? 25 : level;
    if (!s.hmd2_up || s.hmd < 0)
        return kHmd2VibrationUnavailable;
    if (!bind_headset_vibration())
        return kHmd2VibrationUnavailable;
    const int rc = sceHmd2SetVibration(s.hmd, (uint32_t)level);
    if (g_headset_vibration_logged < 6 || rc != 0) {
        if (rc == 0 || g_headset_vibration_failures++ < 20) {
            logf("hmd2: headset vibration level %d -> 0x%08x (%s)", level, (unsigned)rc,
                 rc == 0 ? (g_headset_vibration_logged < 6 ? "one of the first" : "ok") : "failed");
        }
        g_headset_vibration_logged++;
    }
    return rc;
}

int pad_set_trigger_effect(int handle, const void *param) {
    if (!bind_pad_trigger())
        return kPadTriggerUnavailable;
    return scePadSetTriggerEffect(handle, param);
}

int sense_set_trigger_effects(int left_handle, int right_handle, const void *param) {
    bind_sense();
    if (sense_trigger_effects == nullptr)
        return kPadTriggerUnavailable;
    return sense_trigger_effects(left_handle, right_handle, param);
}

bool controller_pose(int tracker_handle, float pos[3], float quat[4]) {
    if (pos != nullptr) pos[0] = pos[1] = pos[2] = 0.0f;
    if (quat != nullptr) {
        quat[0] = quat[1] = quat[2] = 0.0f;
        quat[3] = 1.0f;
    }
    if (pos == nullptr || quat == nullptr || !s.tracker_inited ||
        sceVrTracker2GetResult == nullptr || tracker_handle < 0) {
        return false;
    }

    // The query block is the head pose's (query_pose above, HLA-PSVR2's
    // tracker_get at psvr2.c:672-682): size 0x20, handle at +4, time at +0x10.
    // A Sense controller's handle is its scePad handle, after
    // register_controller() registers that same handle.
    const uint64_t time = s.display_time != 0 ? s.display_time : sceKernelGetProcessTime();
    uint8_t param[0x20];
    std::memset(param, 0, sizeof param);
    *reinterpret_cast<uint32_t *>(param + 0x00) = 0x20;
    *reinterpret_cast<int32_t *>(param + 0x04) = tracker_handle;
    *reinterpret_cast<uint64_t *>(param + 0x10) = time;
    uint8_t result[0x400];
    std::memset(result, 0, sizeof result);
    if (sceVrTracker2GetResult(param, result) != 0) return false;
    // +4 valid, +0x60 position, +0x70 orientation (x, y, z, w): the same
    // offsets HLA-PSVR2 reads for the controller pose (psvr2.c:843-851).
    if (*reinterpret_cast<uint32_t *>(result + 4) == 0) return false;
    Pose decode;
    if (!read_eye_pose(result, 0x60, 0x70, &decode)) return false;
    const float length = std::sqrt(decode.quat[0] * decode.quat[0] + decode.quat[1] * decode.quat[1] +
                                   decode.quat[2] * decode.quat[2] + decode.quat[3] * decode.quat[3]);
    for (int i = 0; i < 4; ++i) quat[i] = decode.quat[i] / length;
    for (int i = 0; i < 3; ++i) pos[i] = decode.pos[i];
    return true;
}

uint64_t display_time_us() {
    return s.display_time;
}

Fov field_of_view() {
    Fov fov = {s.fov[0], s.fov[1], s.fov[2], s.fov[3]};
    return fov;
}

DeviceState device_state() {
    if (s.hmd < 0)
        return s.device;
    const uint64_t now = sceKernelGetProcessTime();
    if (now - s.worn_checked >= 500000) {
        s.worn_checked = now;
        uint8_t info[64];
        std::memset(info, 0, sizeof info);
        if (sceHmd2GetDeviceInformation(info) == 0) {
            s.device.status = *reinterpret_cast<uint32_t *>(info);
            const bool worn = info[20] != 0;
            if (worn != s.device.worn)
                logf("hmd2: headset %s", worn ? "put on" : "taken off");
            s.device.worn = worn;
            s.device.lens_mm = info[21];
        }
    }
    return s.device;
}

bool worn() {
    return device_state().worn;
}

bool pad_triggers_available() {
    return bind_pad_trigger();
}

bool gaze_available() {
    if (!bind_gaze_exports())
        return false;
    // Before a session only the exports can be checked; gaze_start() activates them and records
    // whether the stream took. A session whose activation failed does not offer eye tracking.
    if (s.gaze_started_us == 0)
        return true;
    return s.gaze_active;
}

Gaze gaze() {
    Gaze out = {{0, 0, 0}, false, -1};
    if (!s.gaze_bound || !s.gaze_active || s.hmd < 0)
        return out;

    GazeResultParameter param = {0x10, s.hmd, {}};
    uint8_t result[0x38] = {};
    const uint32_t result_size = 0x38;
    std::memcpy(result, &result_size, sizeof result_size);
    const int rc = sceHmd2GazeGetResult(&param, result);

    int32_t status = -1;
    uint32_t valid_flag = 0;
    uint64_t stamp = 0;
    float raw[3] = {0, 0, 0};
    std::memcpy(&status, result + 0x04, sizeof status);
    std::memcpy(&stamp, result + 0x08, sizeof stamp);
    std::memcpy(&valid_flag, result + 0x10, sizeof valid_flag);
    std::memcpy(raw, result + 0x14, sizeof raw);

    // PS5VR's validity: the call returned 0, +4 is 0 and the +0x10 flag is 1; the direction must
    // also be finite and unit length. The direction is in the firmware's headset frame, -z forward.
    out.status = status;
    out.valid = rc == 0 && status == 0 && valid_flag == 1 && gaze_direction(raw, out.direction);

    const uint64_t now = sceKernelGetProcessTime();
    s.gaze_polls++;
    if (stamp != s.gaze_last_stamp) {
        s.gaze_last_stamp = stamp;
        s.gaze_new_samples++;
    }

    // Two lines a second for the first minute of VR, then one every 10 s, and the measured
    // new-sample rate once after that minute.
    const uint64_t since_us = s.gaze_started_us != 0 ? now - s.gaze_started_us : 0;
    const bool first_minute = since_us < 60'000'000;
    const uint64_t interval = first_minute ? 500'000 : 10'000'000;
    if (s.gaze_logged_us == 0 || now - s.gaze_logged_us >= interval) {
        s.gaze_logged_us = now;
        s.gaze_logs++;
        log_gaze_sample(rc, result, out.direction, out.valid, status);
    }
    if (!first_minute && !s.gaze_rate_logged) {
        s.gaze_rate_logged = true;
        const double seconds = (double)since_us / 1'000'000.0;
        const double rate = seconds > 0.0 ? (double)s.gaze_new_samples / seconds : 0.0;
        logf("hmd2: [gaze] sample rate %.1f new +8 stamps/s over %.1f s (%llu changes in %llu polls)",
             rate, seconds, (unsigned long long)s.gaze_new_samples, (unsigned long long)s.gaze_polls);
    }
    return out;
}

int eye_size() {
    return static_cast<int>(s.eye_w);
}

int eye_height() {
    return static_cast<int>(s.eye_h);
}

int buffer_count() {
    return s.buffers;
}

size_t image_bytes() {
    return s.image_bytes;
}

bool mirroring() {
    return s.mirror_on;
}

size_t mirror_display_bytes() {
    return s.mirror_display_query;
}

int refresh_hz() {
    return 120;
}

int frames_submitted() {
    return s.submits;
}

int frame_errors() {
    return s.errors;
}

int repeated_frames() {
    return s.repeated;
}

int queue_full_waits() {
    return s.queue_full;
}

int missed_frames() {
    return s.missed;
}

PaceStats take_pace() {
    const float n = s.pace_n != 0 ? static_cast<float>(s.pace_n) : 1.0f;
    PaceStats stats = {static_cast<float>(s.pace_nap) / n / 1000.0f,
                       static_cast<float>(s.pace_call) / n / 1000.0f,
                       static_cast<float>(s.pace_ahead) / n / 1000.0f,
                       static_cast<float>(s.pace_step) / n / 1000.0f};
    s.pace_nap = s.pace_call = s.pace_ahead = s.pace_step = s.pace_n = 0;
    return stats;
}

FlipInfo flip_status() {
    FlipInfo info = {0, -1, -1};
    if (s.vh < 0)
        return info;
    uint64_t status[16] = {};
    info.rc = sceVideoOutGetFlipStatus(s.vh, status);
    if (info.rc == 0)
        info.shown = status[3];   // the argument of the latest flip shown
    info.pending = sceVideoOutIsFlipPending(s.vh);
    return info;
}

int firmware_table() {
    return s.fw;
}

int user_id() {
    return s.user;
}

Error error() {
    return s.error;
}

void shutdown() {
    // Undo every step setup() got to, in reverse order: VR mode even when the
    // VideoOut port never opened, registered buffers, the port, tracker,
    // reprojection, Hmd2, then the direct memory. teardown() is also the init
    // error path, so a failed init leaves nothing behind and can be retried.
    teardown();
}

// -- eye buffer drawing -----------------------------------------------------
// 64 KiB tiles of 128x128 pixels, tile index row-major, then the in-tile
// address of the colour block's SW_64KB_R_X swizzle (the formula PS5_Vulkan's
// CPU renderer uses to fill VideoOut buffers, src/demo_renderer.cpp).
size_t pixel_offset(uint32_t x, uint32_t y, uint32_t width) {
    const uint32_t offset = ((y << 4) & 0x70u) ^ ((y << 5) & 0xf00u) ^ ((y << 9) & 0x1000u) ^
                            ((y << 8) & 0x4000u) ^ ((x << 2) & 0xcu) ^ ((x << 5) & 0x380u) ^
                            ((x << 4) & 0x400u) ^ ((x << 6) & 0x800u) ^ ((x << 9) & 0xa000u);
    const uint32_t tiles_per_row = (width + 127u) >> 7;
    const uint32_t tile = (y >> 7) * tiles_per_row + (x >> 7);
    return (static_cast<size_t>(tile) << 16) + offset;
}

uint32_t pixel(uint8_t r, uint8_t g, uint8_t b) {
    return static_cast<uint32_t>(b) | (static_cast<uint32_t>(g) << 8) |
           (static_cast<uint32_t>(r) << 16) | 0xff000000u;
}

uint32_t get_pixel(const EyeBuffer &buffer, uint32_t x, uint32_t y) {
    if (buffer.pixels == nullptr || x >= buffer.width || y >= buffer.height)
        return 0;
    uint32_t value;
    std::memcpy(&value, buffer.pixels + pixel_offset(x, y, buffer.width), sizeof value);
    return value;
}

void put_pixel(const EyeBuffer &buffer, uint32_t x, uint32_t y, uint32_t value) {
    if (buffer.pixels == nullptr || x >= buffer.width || y >= buffer.height)
        return;
    std::memcpy(buffer.pixels + pixel_offset(x, y, buffer.width), &value, sizeof value);
}

void fill_rect(const EyeBuffer &buffer, uint32_t x, uint32_t y, uint32_t w, uint32_t h,
               uint32_t value) {
    if (x >= buffer.width || y >= buffer.height)
        return;
    const uint32_t right = w > buffer.width - x ? buffer.width : x + w;
    const uint32_t bottom = h > buffer.height - y ? buffer.height : y + h;
    for (uint32_t row = y; row < bottom; row++)
        for (uint32_t column = x; column < right; column++)
            put_pixel(buffer, column, row, value);
}

}  // namespace hmd2
