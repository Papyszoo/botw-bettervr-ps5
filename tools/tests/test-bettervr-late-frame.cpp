// SPDX-License-Identifier: GPL-3.0-or-later
// Host model of a late game frame's display time (BetterVR's renderer.cpp and the runtime's open Hmd2
// frame). A game frame that starts while the frame pump's xrWaitFrame is outstanding draws for the last
// state's time plus one period; the runtime can begin that Hmd2 frame during the drawing, and the frame
// that is open when the game frame ends is the one its picture is shown on. The model covers the five
// sequences from the LF1G brief: on time, late within a period, late across one slot boundary, two late
// frames in a row and an Hmd2 display slot skipped at the late frame. It runs the pre-LF1G state machine
// beside the new one and checks the text the build applies, so the model cannot drift from it.

#include <cstdint>
#include <cstdio>
#include <string>

using Ns = std::int64_t;

static constexpr Ns kPeriod = 16'666'667; // ns, one declared 60 Hz headset frame (runtime.cpp's kFramePeriod)
static constexpr Ns kT0 = 1'000'000'000;  // the previous picture's display time
static constexpr Ns kT1 = kT0 + kPeriod;
static constexpr Ns kT2 = kT1 + kPeriod;
static constexpr Ns kT3 = kT2 + kPeriod;

static int s_failures = 0;

static void Check(bool condition, const char* what) {
    std::printf("%s %s\n", condition ? "PASS" : "FAIL", what);
    if (!condition) s_failures++;
}

static bool FileContains(const char* path, const char* needle) {
    std::FILE* file = std::fopen(path, "rb");
    if (file == nullptr) return false;
    std::string text;
    char buffer[4096];
    std::size_t read = 0;
    while ((read = std::fread(buffer, 1, sizeof(buffer), file)) > 0) text.append(buffer, read);
    std::fclose(file);
    return text.find(needle) != std::string::npos;
}

// renderer.cpp's pre-LF1G rule: the pumped state is the frame's own when the two times are within half a
// period. The state's time is Hmd2's microsecond clock and the drawn time was advanced by the nanosecond
// period, so a few microseconds of rounding is expected; a following frame is a whole period away.
static bool SameFrameStateTime(Ns pumped, Ns drawn, Ns period) {
    const Ns tolerance = period / 2;
    return pumped >= drawn - tolerance && pumped <= drawn + tolerance;
}

// The runtime's Hmd2 side: one frame open at a time. A wait made while a frame is open returns that
// frame's time plus one period and begins nothing; with none open it begins the next frame and returns
// that frame's own display time. OpenFrameTime is BetterVR_PS5_OpenFrameDisplayTime: the display time of
// the frame the next xrEndFrame submits on, or 0 when none is open (or a compose still has to finish).
struct Runtime {
    Ns openTime = 0;
    Ns lastBegun = kT0;
    bool composeDue = false;
    bool slotReady = false;
    Ns slotTime = 0;

    Ns Wait(bool skipSlot = false) {
        if (openTime != 0) {
            slotTime = openTime + kPeriod; // the following frame's prediction, not begun
        }
        else {
            openTime = lastBegun + (skipSlot ? 2 * kPeriod : kPeriod);
            lastBegun = openTime;
            slotTime = openTime;
        }
        slotReady = true;
        return slotTime;
    }

    Ns OpenFrameTime() const {
        return !composeDue && openTime != 0 ? openTime : 0;
    }

    // xrEndFrame: begin the frame when the pump's wait has not, then submit the picture on the open one.
    Ns Submit() {
        if (openTime == 0) {
            openTime = lastBegun + kPeriod;
            lastBegun = openTime;
        }
        const Ns frame = openTime;
        openTime = 0;
        return frame;
    }
};

// renderer.cpp's StartFrame/EndFrame state, only what the display-time choice reads.
struct Renderer {
    Ns state = kT0;
    Ns lastSubmitted = 0;
    bool late = false;
    bool active = false;
    bool dropNext = false; // the pre-LF1G drop flag
    Ns views = 0;
    Ns display = 0;
    Ns frame = 0;
    bool submitted = false;

    bool Start(Runtime& runtime, bool lateFramesOn, bool newCode) {
        bool took = false;
        const Ns openTime = newCode && lateFramesOn ? runtime.OpenFrameTime() : 0;
        if (runtime.slotReady) {
            bool stale = false;
            if (newCode && lateFramesOn) {
                // A state at or behind the open frame, or behind the last submitted frame when none is
                // open, is a frame that already has its picture.
                const Ns floor = openTime != 0 ? openTime : lastSubmitted;
                stale = runtime.slotTime <= floor + kPeriod / 2;
            }
            if (stale) {
                runtime.slotReady = false;
            }
            else if (!newCode || openTime == 0) {
                if (!newCode && dropNext) {
                    dropNext = false;
                    runtime.slotReady = false;
                }
                else {
                    state = runtime.slotTime;
                    runtime.slotReady = false;
                    took = true;
                }
            }
            // new code with an open frame: a state farther ahead stays in the slot for the next game frame
        }
        if (openTime != 0) state = openTime;
        const bool lateFrame = !took && openTime == 0 && state != 0 && lateFramesOn;
        if (!took && openTime == 0 && !lateFrame) {
            active = false;
            return false;
        }
        active = true;
        late = lateFrame;
        if (late) state += kPeriod;
        views = state;
        return true;
    }

    // The capture threads' view latch: a late frame's picture goes to the frame that is open when it is
    // submitted, so its views are located for that frame's exact display time when it is open here.
    void Latch(Runtime& runtime, bool lateFramesOn, bool newCode) {
        if (!active || !newCode || !lateFramesOn || !late) return;
        const Ns openTime = runtime.OpenFrameTime();
        if (openTime != 0) {
            state = openTime;
            views = openTime;
        }
    }

    void End(Runtime& runtime, bool lateFramesOn, bool newCode) {
        if (!active) return;
        const Ns openTime = newCode && lateFramesOn ? runtime.OpenFrameTime() : 0;
        bool adopted = false;
        bool kept = false;
        if (newCode) {
            if (lateFramesOn && runtime.slotReady) {
                const Ns floor = openTime != 0 ? openTime : lastSubmitted;
                if (runtime.slotTime <= floor + kPeriod / 2) runtime.slotReady = false;
            }
            if (openTime != 0) state = openTime;
        }
        else if (late) {
            if (runtime.slotReady) {
                if (dropNext) {
                    dropNext = false;
                    runtime.slotReady = false;
                }
                else if (SameFrameStateTime(runtime.slotTime, state, kPeriod)) {
                    state = runtime.slotTime;
                    adopted = true;
                    runtime.slotReady = false;
                }
                else if (runtime.slotTime > state) {
                    kept = true;
                }
                else {
                    runtime.slotReady = false;
                }
            }
        }
        display = state;
        frame = runtime.Submit();
        lastSubmitted = frame;
        submitted = true;
        if (!newCode && late) dropNext = !adopted && !kept;
        late = false;
        active = false;
    }
};

struct Result {
    bool submitted = false;
    Ns frame = 0;
    Ns display = 0;
    Ns views = 0;
};

static double InPeriods(Ns time) {
    return (double)(time - kT0) / (double)kPeriod;
}

static void Print(const char* name, const Result& result) {
    std::printf("%s frame %+.2fP, display %+.2fP, views %+.2fP\n", name,
        InPeriods(result.frame), InPeriods(result.display), InPeriods(result.views));
}

static Result Take(const Renderer& renderer) {
    return {renderer.submitted, renderer.frame, renderer.display, renderer.views};
}

// On time: the pump began the frame before StartFrame. Both versions take its state and submit on it.
static Result RunOnTime(bool newCode, Result* second) {
    Runtime runtime;
    Renderer renderer;
    runtime.openTime = kT1;
    runtime.lastBegun = kT1;
    runtime.slotReady = true;
    runtime.slotTime = kT1;
    renderer.Start(runtime, true, newCode);
    runtime.Wait(); // the wait requested by StartFrame sees T1 open: T2's prediction
    renderer.Latch(runtime, true, newCode);
    renderer.End(runtime, true, newCode);
    const Result first = Take(renderer);

    renderer.Start(runtime, true, newCode); // the next state, T2
    runtime.Wait();                         // begins T2
    renderer.Latch(runtime, true, newCode);
    renderer.End(runtime, true, newCode);
    *second = Take(renderer);
    return first;
}

// Late under a period: StartFrame misses the pump and draws for T1; the wait begins T1 and returns it
// before EndFrame.
static Result RunLateUnderPeriod(bool newCode) {
    Runtime runtime;
    Renderer renderer;
    renderer.Start(runtime, true, newCode); // no state: draw for T1
    runtime.Wait();                         // begins T1
    renderer.Latch(runtime, true, newCode);
    renderer.End(runtime, true, newCode);
    return Take(renderer);
}

// Late across one slot: StartFrame draws for T1; the wait begins T1 and a second wait returns T2's
// prediction while T1 is still open. The next game frame, then a stale copy of T2's own state.
static Result RunLateAcrossSlot(bool newCode, Result* second, Result* third) {
    Runtime runtime;
    Renderer renderer;
    renderer.Start(runtime, true, newCode); // draw for T1
    runtime.Wait();                         // begins T1
    runtime.Wait();                         // T1 open: T2's prediction, not begun
    renderer.Latch(runtime, true, newCode);
    renderer.End(runtime, true, newCode);
    const Result first = Take(renderer);

    renderer.Start(runtime, true, newCode); // the kept T2 prediction
    runtime.Wait();                         // begins T2
    renderer.Latch(runtime, true, newCode);
    renderer.End(runtime, true, newCode);
    *second = Take(renderer);

    // the wait that began T2 stores its state after the picture went to T2: a duplicate of a frame that
    // already has its picture
    runtime.slotTime = kT2;
    runtime.slotReady = true;
    renderer.Start(runtime, true, newCode);
    runtime.Wait(); // begins T3
    renderer.Latch(runtime, true, newCode);
    renderer.End(runtime, true, newCode);
    *third = Take(renderer);
    return first;
}

// Two late frames in a row: each frame's wait begins that frame and EndFrame finds it open.
static Result RunTwoLate(bool newCode, Result* second) {
    Runtime runtime;
    Renderer renderer;
    renderer.Start(runtime, true, newCode); // T1
    runtime.Wait();
    renderer.Latch(runtime, true, newCode);
    renderer.End(runtime, true, newCode);
    const Result first = Take(renderer);

    renderer.Start(runtime, true, newCode); // T2
    runtime.Wait();
    renderer.Latch(runtime, true, newCode);
    renderer.End(runtime, true, newCode);
    *second = Take(renderer);
    return first;
}

// An Hmd2 display slot skipped at the late frame: the wait begins the frame after the skipped one, so its
// own state is a period later than the time the frame was drawn for.
static Result RunSkippedSlot(bool newCode, Result* second) {
    Runtime runtime;
    Renderer renderer;
    renderer.Start(runtime, true, newCode); // draw for T1
    runtime.Wait(true);                     // the slot was skipped: begins T2
    renderer.Latch(runtime, true, newCode);
    renderer.End(runtime, true, newCode);
    const Result first = Take(renderer);

    renderer.Start(runtime, true, newCode);
    runtime.Wait();
    renderer.Latch(runtime, true, newCode);
    renderer.End(runtime, true, newCode);
    *second = Take(renderer);
    return first;
}

// The patch and the runtime the build applies must keep the conditions this model checks.
static void CheckShippedCode() {
    const char* patch = "patches/bettervr/0070-PS5-a-frame-the-pump-misses-is-submitted-on-the-n.patch";
    const char* runtime = "port/bettervr/xr/runtime.cpp";
    Check(FileContains(patch, "BetterVR_PS5_OpenFrameDisplayTime();"),
        "the shipped renderer asks the runtime for the open frame's display time");
    Check(FileContains(patch, "const XrTime openTimeNs = lateFramesOn ? OpenFrameDisplayTime() : 0;"),
        "the shipped StartFrame and EndFrame use the open frame's time");
    Check(FileContains(patch, "m_lastSubmittedDisplayTime.load(std::memory_order_relaxed)"),
        "the shipped filter drops a state at or behind the last submitted frame");
    Check(FileContains(patch, "if (!xrSlotReady && !lateFrame)"),
        "the shipped skip path is unchanged");
    Check(FileContains(patch, "self->m_lateXrFrame.load(std::memory_order_relaxed)"),
        "the shipped view latch locates a late frame's views for its actual frame");
    Check(!FileContains(patch, "SameFrameStateTime"),
        "the shipped patch has no half-period compare");
    Check(!FileContains(patch, "m_dropNextState"),
        "the shipped patch has no drop-next-state flag");
    Check(FileContains(runtime, "extern \"C\" XrTime BetterVR_PS5_OpenFrameDisplayTime()"),
        "the runtime exports the open frame's display time");
    Check(FileContains(runtime, "return (XrTime)hmd2::display_time_us() * 1000;"),
        "the open frame's time is Hmd2's own display time");
}

int main() {
    std::printf("-- on time\n");
    Result oldSecond{}, newSecond{}, oldFirst, newFirst;
    oldFirst = RunOnTime(false, &oldSecond);
    newFirst = RunOnTime(true, &newSecond);
    Print("old G1:", oldFirst);
    Print("new G1:", newFirst);
    Check(oldFirst.frame == kT1 && oldFirst.display == kT1 && oldFirst.views == kT1,
        "on time: the old code submits the frame it drew");
    Check(newFirst.frame == kT1 && newFirst.display == kT1 && newFirst.views == kT1,
        "on time: the new code submits the frame it drew");
    Check(oldSecond.frame == kT2 && oldSecond.display == kT2 && newSecond.frame == kT2 && newSecond.display == kT2,
        "on time: the next frame is unchanged");

    std::printf("-- late under a period\n");
    oldFirst = RunLateUnderPeriod(false);
    newFirst = RunLateUnderPeriod(true);
    Print("old G1:", oldFirst);
    Print("new G1:", newFirst);
    Check(oldFirst.frame == kT1 && oldFirst.display == kT1 && oldFirst.views == kT1,
        "late under a period: the old code submits the frame it drew");
    Check(newFirst.frame == kT1 && newFirst.display == kT1 && newFirst.views == kT1,
        "late under a period: the new code submits the frame it drew");

    std::printf("-- late across one slot\n");
    Result oldThird{}, newThird{};
    oldFirst = RunLateAcrossSlot(false, &oldSecond, &oldThird);
    newFirst = RunLateAcrossSlot(true, &newSecond, &newThird);
    Print("old G1:", oldFirst);
    Print("new G1:", newFirst);
    Print("old G2:", oldSecond);
    Print("new G2:", newSecond);
    Print("old G3:", oldThird);
    Print("new G3:", newThird);
    Check(oldFirst.frame == kT1 && oldFirst.display == kT1 && oldFirst.views == kT1,
        "late across the slot: the old code submits G1 on its own frame");
    Check(newFirst.frame == kT1 && newFirst.display == kT1 && newFirst.views == kT1,
        "late across the slot: the new code submits G1 on its own frame");
    Check(oldSecond.frame == kT2 && oldSecond.display == kT2 && oldSecond.views == kT2,
        "late across the slot: the old code keeps G2 on its own frame");
    Check(newSecond.frame == kT2 && newSecond.display == kT2 && newSecond.views == kT2,
        "late across the slot: the new code keeps G2 on its own frame");
    Check(oldThird.frame == kT3 && oldThird.display == kT2,
        "late across the slot: the old code reuses G2's frame for G3's display time");
    Check(newThird.frame == kT3 && newThird.display == kT3 && newThird.views == kT3,
        "late across the slot: the new code drops the duplicate and submits G3 on its own frame");

    std::printf("-- two late frames in a row\n");
    oldFirst = RunTwoLate(false, &oldSecond);
    newFirst = RunTwoLate(true, &newSecond);
    Print("old G1:", oldFirst);
    Print("new G1:", newFirst);
    Print("old G2:", oldSecond);
    Print("new G2:", newSecond);
    Check(oldFirst.display == kT1 && oldSecond.display == kT2,
        "two late frames: the old code submits each on its own frame");
    Check(newFirst.frame == kT1 && newFirst.display == kT1 && newFirst.views == kT1 &&
              newSecond.frame == kT2 && newSecond.display == kT2 && newSecond.views == kT2,
        "two late frames: the new code submits each on its own frame");

    std::printf("-- an Hmd2 display slot skipped at the late frame\n");
    oldFirst = RunSkippedSlot(false, &oldSecond);
    newFirst = RunSkippedSlot(true, &newSecond);
    Print("old G1:", oldFirst);
    Print("new G1:", newFirst);
    Print("old G2:", oldSecond);
    Print("new G2:", newSecond);
    Check(oldFirst.frame == kT2 && oldFirst.display == kT1,
        "skipped slot: the old half-period rule rejects the late frame's own state");
    Check(oldSecond.frame == kT3 && oldSecond.display == kT2,
        "skipped slot: the old code then reuses the skipped frame's time");
    Check(newFirst.frame == kT2 && newFirst.display == kT2 && newFirst.views == kT2,
        "skipped slot: the new code submits the late frame on the skipped-to frame's time");
    Check(newSecond.frame == kT3 && newSecond.display == kT3 && newSecond.views == kT3,
        "skipped slot: the frame after it submits on its own frame");

    // "lateFrames": 0 is the pre-LF1G path: a frame the pump misses is not submitted, and a ready state is
    // taken exactly as before.
    {
        Runtime runtime;
        Renderer renderer;
        const bool drawn = renderer.Start(runtime, false, true);
        renderer.End(runtime, false, true);
        Check(!drawn && !renderer.submitted, "lateFrames 0: a missed frame is skipped as before");
    }
    {
        Runtime runtime;
        Renderer renderer;
        runtime.slotReady = true;
        runtime.slotTime = kT1;
        const bool drawn = renderer.Start(runtime, false, true);
        renderer.End(runtime, false, true);
        Check(drawn && renderer.submitted && renderer.frame == kT1 && renderer.display == kT1,
            "lateFrames 0: a ready state is taken as before");
    }

    CheckShippedCode();

    std::printf("%s\n", s_failures == 0 ? "ALL PASS" : "FAILURES");
    return s_failures == 0 ? 0 : 1;
}
