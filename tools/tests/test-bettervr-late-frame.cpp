// SPDX-License-Identifier: GPL-3.0-or-later
// Host model of a late game frame's display time (BetterVR's renderer.cpp): the frame pump returns one
// Hmd2 frame state per 60 Hz slot. A game frame that starts while the pump's wait is outstanding draws for
// the last state's time plus one period; EndFrame then decides which pumped state is the one for that
// time. The old code took any ready state, so a wait that came back during the drawing (the following
// Hmd2 frame's time) was submitted with the late picture. This model runs the three frame sequences from
// the LF1F brief: on time, late but finished before the next slot, and late across the next slot. It also
// checks the patch the build applies, so the model cannot drift from the shipped condition.

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>

using Ns = std::int64_t;

static constexpr Ns kPeriod = 16'666'667; // ns, one 60 Hz headset frame (runtime.cpp's kFramePeriod)
static constexpr Ns kT0 = 1'000'000'000;  // the last submitted frame's display time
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

// renderer.cpp's SameFrameStateTime: the pumped state's time is the one this frame was drawn for when the
// two are within half a period. The state's time is Hmd2's microsecond clock and the drawn time was
// advanced by the nanosecond period, so a few microseconds of rounding is expected; a following frame is
// a whole period away.
static bool SameFrameStateTime(Ns pumped, Ns drawn, Ns period) {
    const Ns tolerance = period / 2;
    return pumped >= drawn - tolerance && pumped <= drawn + tolerance;
}

struct Slot {
    bool ready = false;
    Ns displayTime = 0;
    Ns receivedAt = 0;
};

// the runtime's Hmd2 side: one frame open at a time, and the pump's wait returns at the next 60 Hz slot
struct Runtime {
    Ns frameOpen = 0;
    Ns lastSubmitted = kT0;
    Slot slot;

    // xrWaitFrame: an open frame is not begun again; the state is its time plus one period and the frame
    // after it is left for a later wait. With none open, begin the frame after the last submitted.
    void WaitFrame(Ns now) {
        const bool openAlready = frameOpen != 0;
        if (!openAlready) frameOpen = lastSubmitted + kPeriod;
        slot.ready = true;
        slot.displayTime = frameOpen + (openAlready ? kPeriod : 0);
        slot.receivedAt = now;
    }
};

// renderer.cpp's StartFrame/EndFrame state, only what the display-time choice reads
struct Renderer {
    Ns frameState = kT0;
    Ns lastXrStateAt = kT0 - kPeriod / 2;
    bool late = false;
    bool active = false;
    bool dropNext = false;

    Ns drawnTime = 0;   // the time xrLocateViews is given
    Ns submittedFrame = 0;
    Ns submittedTime = 0;
    bool submitted = false;

    bool StartFrame(Ns now, Runtime& runtime, bool lateFramesOn) {
        bool took = false;
        if (runtime.slot.ready) {
            if (dropNext) {
                dropNext = false;
                runtime.slot.ready = false;
            }
            else {
                frameState = runtime.slot.displayTime;
                lastXrStateAt = runtime.slot.receivedAt;
                runtime.slot.ready = false;
                took = true;
            }
        }
        const bool lateFrame = !took && frameState != 0 && lateFramesOn &&
            lastXrStateAt != 0 && now - lastXrStateAt <= 2 * kPeriod;
        if (!took && !lateFrame) {
            active = false;
            return false;
        }
        active = true;
        late = lateFrame;
        if (late) {
            frameState += kPeriod;
            lastXrStateAt = now;
        }
        drawnTime = frameState;
        return true;
    }

    void EndFrame(Runtime& runtime, bool newCode) {
        if (!active) return;
        bool adoptedState = false;
        bool keptNextState = false;
        if (late) {
            if (runtime.slot.ready) {
                if (dropNext) {
                    dropNext = false;
                    runtime.slot.ready = false;
                }
                else if (!newCode || SameFrameStateTime(runtime.slot.displayTime, frameState, kPeriod)) {
                    frameState = runtime.slot.displayTime;
                    lastXrStateAt = runtime.slot.receivedAt;
                    adoptedState = true;
                    runtime.slot.ready = false;
                }
                else if (runtime.slot.displayTime > frameState) {
                    keptNextState = true; // the following frame's state, for the next game frame
                }
                else {
                    runtime.slot.ready = false;
                }
            }
        }
        if (runtime.frameOpen == 0) {
            // xrEndFrame begins the Hmd2 frame when the pump's wait has not
            runtime.frameOpen = runtime.lastSubmitted + kPeriod;
        }
        submittedFrame = runtime.frameOpen;
        submittedTime = frameState;
        runtime.lastSubmitted = runtime.frameOpen;
        runtime.frameOpen = 0;
        submitted = true;
        if (late) {
            dropNext = !adoptedState && !keptNextState;
            late = false;
        }
        active = false;
    }
};

struct Result {
    bool drawn = false;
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
    return {renderer.submitted, renderer.submittedFrame, renderer.submittedTime, renderer.drawnTime};
}

// On time: the pump state for the frame is ready before StartFrame. Both versions submit on it.
static Result RunOnTime(bool newCode, Result* second) {
    Runtime runtime;
    Renderer renderer;
    runtime.WaitFrame(kT1); // the pump began T1's frame before the game asked for it
    renderer.StartFrame(kT1 + 1000, runtime, true);
    renderer.EndFrame(runtime, newCode);
    const Result first = Take(renderer);

    runtime.WaitFrame(kT2); // the pump's next wait began T2's frame after the submit
    renderer.StartFrame(kT2 + 1000, runtime, true);
    renderer.EndFrame(runtime, newCode);
    *second = Take(renderer);
    return first;
}

// Late under a period: the game starts before the pump's wait returns, and finishes before the next
// slot, so the state it finds at EndFrame is its own frame's. Both versions submit on it.
static Result RunLateUnderPeriod(bool newCode) {
    Runtime runtime;
    Renderer renderer;
    renderer.StartFrame(kT0 + kPeriod / 2, runtime, true); // the pump has not returned: draw for T1
    runtime.WaitFrame(kT1);                                // the wait returns at T1 and begins its frame
    renderer.EndFrame(runtime, newCode);
    return Take(renderer);
}

// Late across the slot: the game starts before the pump's wait returns and is still drawing at T2, when
// the pump's next wait returns the following frame's state (T2) on the open T1 frame.
static Result RunLateAcrossSlot(bool newCode, Result* second) {
    Runtime runtime;
    Renderer renderer;
    renderer.StartFrame(kT0 + kPeriod / 2, runtime, true); // draw for T1
    runtime.WaitFrame(kT1);                                // the wait begins T1's frame
    runtime.WaitFrame(kT2);                                // the next wait sees it open: state T2
    renderer.EndFrame(runtime, newCode);                   // the game drew past T2
    const Result first = Take(renderer);

    renderer.StartFrame(kT2 + kPeriod * 35 / 100, runtime, true);
    if (renderer.late) {
        runtime.WaitFrame(kT3); // the wait that begins T2's frame returns during the drawing
        renderer.EndFrame(runtime, newCode);
    }
    else {
        renderer.EndFrame(runtime, newCode);
        runtime.WaitFrame(kT3);
    }
    *second = Take(renderer);
    return first;
}

// The patch the build applies must keep the condition this model checks.
static void CheckShippedCode() {
    const char* patch = "patches/bettervr/0070-PS5-a-frame-the-pump-misses-is-submitted-on-the-n.patch";
    Check(FileContains(patch, "pumped >= drawn - tolerance && pumped <= drawn + tolerance"),
        "the shipped helper keeps a following frame out by half a period");
    Check(FileContains(patch,
              "SameFrameStateTime(m_pumpedFrameState.predictedDisplayTime, m_frameState.predictedDisplayTime,"),
        "the shipped EndFrame compares the pumped state with the drawn time");
    Check(FileContains(patch, "m_dropNextState = !adoptedState && !keptNextState;"),
        "the shipped drop rule leaves a kept following state for the next game frame");
}

int main() {
    std::printf("-- on time\n");
    Result oldSecond{}, newSecond{}, oldFirst, newFirst;
    oldFirst = RunOnTime(false, &oldSecond);
    newFirst = RunOnTime(true, &newSecond);
    Print("old G1:", oldFirst);
    Print("new G1:", newFirst);
    Check(oldFirst.display == oldFirst.frame && oldFirst.views == oldFirst.frame,
        "on time: the old code submits the frame it drew");
    Check(newFirst.display == newFirst.frame && newFirst.views == newFirst.frame,
        "on time: the new code submits the frame it drew");
    Check(oldSecond.display == oldSecond.frame && newSecond.display == newSecond.frame,
        "on time: the next frame is unchanged");

    std::printf("-- late under a period\n");
    oldFirst = RunLateUnderPeriod(false);
    newFirst = RunLateUnderPeriod(true);
    Print("old G1:", oldFirst);
    Print("new G1:", newFirst);
    Check(oldFirst.display == oldFirst.frame && oldFirst.views == oldFirst.frame,
        "late under a period: the old code submits the frame it drew");
    Check(newFirst.display == newFirst.frame && newFirst.views == newFirst.frame,
        "late under a period: the new code submits the frame it drew");

    std::printf("-- late across the next slot\n");
    oldFirst = RunLateAcrossSlot(false, &oldSecond);
    newFirst = RunLateAcrossSlot(true, &newSecond);
    Print("old G1:", oldFirst);
    Print("new G1:", newFirst);
    Print("old G2:", oldSecond);
    Print("new G2:", newSecond);
    Check(oldFirst.frame == kT1 && oldFirst.display == kT2,
        "late across the slot: the old code submits G1's picture one period ahead");
    Check(newFirst.frame == kT1 && newFirst.display == kT1,
        "late across the slot: the new code submits G1 on its own frame");
    Check(oldSecond.frame == kT2 && oldSecond.views == kT3,
        "late across the slot: the old code then draws G2 one period ahead of its frame");
    Check(newSecond.frame == kT2 && newSecond.display == kT2 && newSecond.views == kT2,
        "late across the slot: the new code keeps G2 on its own frame");

    // "lateFrames": 0 is the old skip path: a frame the pump misses is not submitted, in both versions.
    {
        Runtime runtime;
        Renderer renderer;
        const bool drawn = renderer.StartFrame(kT0 + kPeriod / 2, runtime, false);
        renderer.EndFrame(runtime, false);
        Check(!drawn && !renderer.submitted, "lateFrames 0: the old code skips");
    }
    {
        Runtime runtime;
        Renderer renderer;
        const bool drawn = renderer.StartFrame(kT0 + kPeriod / 2, runtime, false);
        renderer.EndFrame(runtime, true);
        Check(!drawn && !renderer.submitted, "lateFrames 0: the new code skips as before");
    }

    CheckShippedCode();

    std::printf("%s\n", s_failures == 0 ? "ALL PASS" : "FAILURES");
    return s_failures == 0 ? 0 : 1;
}
