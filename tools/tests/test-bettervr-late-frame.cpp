// SPDX-License-Identifier: GPL-3.0-or-later
// Host model of the frame loop with bettervr.json's "lateFrames" (BetterVR's renderer.cpp StartFrame, the
// view latch and EndFrame, and the runtime's Hmd2 side). Each case runs the timeline of game frames:
//
//   pump       xrWaitFrame begins an Hmd2 frame, or with one open returns the following frame's prediction
//              without beginning it; Hmd2 may skip a display slot at a begin, and a begin takes time
//   StartFrame takes a ready pumped state, or draws a late frame for the open frame's time, or for one
//              period after the frame the last picture went to
//   latch      locates the views for the open frame's time when a frame is open, else for the frame's time
//   EndFrame   submits with the frame's time, the one the views were located for; the runtime puts the
//              picture on the Hmd2 frame that is open (waiting for a begin in progress), or begins one
//
// The rules the code follows, which the cases check:
//   1. A pumped state at or behind the frame the last picture went to is dropped (it is that frame's own
//      duplicate); a later one is taken. No state is taken twice and none is thrown away before then.
//   2. views and displayTime are one value, the frame's time.
//   3. That time is the Hmd2 frame the picture is shown on whenever the frame is open at the latch. Only the
//      pump's begin can still change the slot (Hmd2 skips a slot there). It is not known before it ends and
//      is never waited for: a begin that ends after the latch leaves the views one slot early, as it does
//      for every frame with "lateFrames": 0, and Hmd2 reprojects the difference.
//   4. "lateFrames": 0 takes every ready state and skips a frame the pump missed.
// It also checks the text the build applies, so the model cannot drift from it.

#include <cstdint>
#include <cstdio>
#include <string>

using Ns = std::int64_t;

static constexpr Ns kPeriod = 16'666'667; // ns, one declared 60 Hz headset frame (runtime.cpp's kFramePeriod)
static constexpr Ns kT0 = 1'000'000'000;  // the display time of the last picture before each case
static constexpr Ns kT1 = kT0 + kPeriod;
static constexpr Ns kT2 = kT1 + kPeriod;
static constexpr Ns kT3 = kT2 + kPeriod;
static constexpr Ns kT4 = kT3 + kPeriod;

static int s_failures = 0;

static void Check(bool condition, const char* what) {
    std::printf("%s %s\n", condition ? "PASS" : "FAIL", what);
    if (!condition) s_failures++;
}

static std::string FileText(const char* path) {
    std::string text;
    std::FILE* file = std::fopen(path, "rb");
    if (file == nullptr) return text;
    char buffer[4096];
    std::size_t read = 0;
    while ((read = std::fread(buffer, 1, sizeof(buffer), file)) > 0) text.append(buffer, read);
    std::fclose(file);
    return text;
}

static bool Contains(const std::string& text, const char* needle) {
    return text.find(needle) != std::string::npos;
}

// The runtime's Hmd2 side: one frame open at a time. A begin takes time: WaitBegin picks the frame (a
// skipped slot is a period more) and WaitEnd is the moment it is open, the runtime's atomics show it and
// the pump stores its state.
struct Runtime {
    Ns lastBegun = kT0;
    bool open = false;      // an Hmd2 frame is begun and has no picture
    bool beginning = false; // a begin is in progress under the lock
    Ns beginTime = 0;
    Ns openSlot = 0;        // runtime.cpp's openSlotNs: 0 until the begin has ended, 0 once the picture is on
    Ns shownSlot = kT0;     // runtime.cpp's shownSlotNs
    Ns frameTime = 0;       // the open frame's own time
    bool slotReady = false; // the renderer's pumped state
    Ns slotTime = 0;

    void WaitBegin(bool skipSlot = false) {
        if (open) {
            slotTime = frameTime + kPeriod; // the following frame's prediction, nothing begun
            return;
        }
        beginning = true;
        beginTime = lastBegun + (skipSlot ? 2 * kPeriod : kPeriod);
        slotTime = beginTime;
    }

    void FinishBegin() {
        if (!beginning) return;
        beginning = false;
        open = true;
        frameTime = beginTime;
        lastBegun = beginTime;
        openSlot = beginTime;
    }

    void WaitEnd() {
        FinishBegin();
        slotReady = true;
    }

    void Wait(bool skipSlot = false) {
        WaitBegin(skipSlot);
        WaitEnd();
    }

    // xrEndFrame takes the lock, so a begin in progress ends first; with no frame open it begins one, then
    // puts the picture on the open frame. It returns the frame the picture is shown on.
    Ns Commit() {
        FinishBegin();
        if (!open) {
            frameTime = lastBegun + kPeriod;
            lastBegun = frameTime;
        }
        open = false;
        openSlot = 0;
        shownSlot = frameTime;
        return frameTime;
    }
};

struct Result {
    bool submitted = false;
    Ns frame = 0;   // the Hmd2 frame the picture is shown on
    Ns display = 0; // the displayTime xrEndFrame was given
    Ns views = 0;   // the time the views were located for
};

// renderer.cpp's StartFrame/latch/EndFrame state, only what the display-time choice reads.
struct Renderer {
    Ns frameTime = kT0; // m_frameState.predictedDisplayTime
    Ns lastShownSeen = 0;
    Ns lastShownSeenAt = 0;
    Ns clock = 0;
    bool active = false;
    bool late = false;
    Ns views = 0;
    int taken = 0;
    Ns lastTaken = 0;
    int dropped = 0;

    bool Start(Runtime& runtime, bool lateFramesOn) {
        const Ns shown = lateFramesOn ? runtime.shownSlot : 0;
        if (shown != lastShownSeen) {
            lastShownSeen = shown;
            lastShownSeenAt = clock;
        }
        bool slotReady = false;
        if (runtime.slotReady) {
            if (lateFramesOn && runtime.slotTime <= shown + kPeriod / 2) {
                runtime.slotReady = false;
                ++dropped;
            }
            else {
                frameTime = runtime.slotTime;
                lastTaken = frameTime;
                ++taken;
                runtime.slotReady = false;
                slotReady = true;
            }
        }
        const bool lateFrame = !slotReady && lateFramesOn && shown != 0 && clock - lastShownSeenAt <= 2 * kPeriod;
        if (!slotReady && !lateFrame) {
            active = false;
            return false;
        }
        active = true;
        late = lateFrame;
        if (late) frameTime = runtime.openSlot != 0 ? runtime.openSlot : shown + kPeriod;
        views = frameTime;
        return true;
    }

    // LatchFrameViewsLocked: the frame's time becomes the open frame's when one is open
    void Latch(Runtime& runtime, bool lateFramesOn) {
        if (!active) return;
        if (lateFramesOn && runtime.openSlot != 0 && runtime.openSlot != frameTime) frameTime = runtime.openSlot;
        views = frameTime;
    }

    Result End(Runtime& runtime) {
        Result result;
        if (!active) return result;
        result.submitted = true;
        result.display = frameTime;
        result.views = views;
        result.frame = runtime.Commit();
        active = false;
        late = false;
        return result;
    }
};

static double InPeriods(Ns time) {
    return (double)(time - kT0) / (double)kPeriod;
}

static void Print(const char* name, const Result& result) {
    std::printf("%s frame %+.2fP, display %+.2fP, views %+.2fP\n", name,
        InPeriods(result.frame), InPeriods(result.display), InPeriods(result.views));
}

static bool Exact(const Result& result, Ns slot) {
    return result.submitted && result.frame == slot && result.display == slot && result.views == slot;
}

// One game frame whose wait begins a frame, ending where the case says: before the latch, between the
// latch and EndFrame, or still in progress when EndFrame commits.
enum class BeginEnds { BeforeLatch, AfterLatch, AtEndFrame };

static Result Frame(Runtime& runtime, Renderer& renderer, bool on, bool skipSlot, BeginEnds when) {
    renderer.Start(runtime, on);
    runtime.WaitBegin(skipSlot);
    if (when == BeginEnds::BeforeLatch) runtime.WaitEnd();
    renderer.Latch(runtime, on);
    if (when == BeginEnds::AfterLatch) runtime.WaitEnd();
    return renderer.End(runtime);
}

static void CheckShippedCode() {
    const std::string patch = FileText("patches/bettervr/0059-PS5-a-frame-the-pump-misses-is-submitted-on-the-head.patch");
    const std::string runtime = FileText("port/bettervr/xr/runtime.cpp");
    Check(Contains(patch, "m_pumpedFrameState.predictedDisplayTime <= shownNs + periodNs / 2"),
        "the shipped StartFrame drops a state at or behind the last shown frame");
    Check(Contains(patch, "const XrTime shownNs = lateFramesOn ? ShownFrameDisplayTime() : 0;"),
        "the shipped StartFrame reads the shown frame only with the feature on");
    Check(Contains(patch, "m_frameState.predictedDisplayTime = openNs != 0 ? openNs : shownNs + periodNs;"),
        "the shipped late frame is drawn for the open frame, or one period after the shown one");
    Check(Contains(patch, "if (!xrSlotReady && !lateFrame)"), "the shipped skip path is unchanged");
    Check(Contains(patch, "if (openTime != 0 && openTime != self->m_frameState.predictedDisplayTime)"),
        "the shipped view latch locates the views for the open frame");
    Check(!Contains(patch, "SameFrameStateTime") && !Contains(patch, "m_dropNextState") &&
              !Contains(patch, "m_lastSubmittedDisplayTime"),
        "the shipped patch has no half-period compare, drop flag or renderer-side submitted time");
    Check(!Contains(patch, "+    const XrTime openTimeNs"), "the shipped EndFrame reads no open frame's time");
    Check(Contains(runtime, "std::atomic<XrTime> openSlotNs{0}, shownSlotNs{0};"),
        "the runtime keeps the open and the shown frame's time in atomics");
    Check(Contains(runtime, "return s.openSlotNs.load(std::memory_order_relaxed);") &&
              Contains(runtime, "return s.shownSlotNs.load(std::memory_order_relaxed);"),
        "the runtime's two reads are lock-free loads");
    Check(!Contains(runtime, "std::try_to_lock"), "the runtime's reads take no lock, not even a try-lock");
    Check(Contains(runtime, "s.shownSlotNs.store((XrTime)hmd2::display_time_us() * 1000, std::memory_order_relaxed);\n\ts.openSlotNs.store(0, std::memory_order_relaxed);"),
        "the picture's commit records the frame it went to and closes the open slot");
}

// the pre-LF1 rule, written out on its own: a ready state is taken, no state skips the frame
struct PreLateFrames {
    bool slotReady = false;
    Ns slotTime = 0;
    Ns state = kT0;
    bool Start() {
        if (!slotReady) return false;
        state = slotTime;
        slotReady = false;
        return true;
    }
};

int main() {
    Result g1, g2, g3;

    std::printf("-- on time: the pump began T1 before StartFrame\n");
    {
        Runtime runtime;
        Renderer renderer;
        runtime.lastBegun = kT1;
        runtime.open = true;
        runtime.frameTime = kT1;
        runtime.openSlot = kT1;
        runtime.slotReady = true;
        runtime.slotTime = kT1;
        renderer.Start(runtime, true);
        runtime.Wait(); // the wait StartFrame requested sees T1 open: T2's prediction
        renderer.Latch(runtime, true);
        g1 = renderer.End(runtime);
        renderer.clock += kPeriod;
        g2 = Frame(runtime, renderer, true, false, BeginEnds::BeforeLatch);
        Print("G1:", g1);
        Print("G2:", g2);
        Check(Exact(g1, kT1), "on time: G1 is drawn for, located for and shown on T1");
        Check(Exact(g2, kT2), "on time: G2 takes T2's prediction and is shown on T2");
    }

    std::printf("-- late within a period: the begin ends before the latch, after it, at EndFrame\n");
    for (const BeginEnds when : {BeginEnds::BeforeLatch, BeginEnds::AfterLatch, BeginEnds::AtEndFrame}) {
        Runtime runtime;
        Renderer renderer;
        g1 = Frame(runtime, renderer, true, false, when);
        Print("G1:", g1);
        Check(Exact(g1, kT1), when == BeginEnds::BeforeLatch ? "late: the begin ends before the latch"
                  : when == BeginEnds::AfterLatch            ? "late: the begin ends after the latch"
                                                             : "late: the begin ends under EndFrame");
    }

    std::printf("-- late across one slot boundary\n");
    {
        Runtime runtime;
        Renderer renderer;
        renderer.Start(runtime, true); // no state: drawn for T1
        runtime.Wait();                // begins T1
        runtime.Wait();                // T1 open: T2's prediction, not begun
        renderer.Latch(runtime, true);
        g1 = renderer.End(runtime);
        renderer.clock += kPeriod;
        renderer.Start(runtime, true); // takes the T2 prediction
        runtime.Wait();                // begins T2 and stores T2 again
        renderer.Latch(runtime, true);
        g2 = renderer.End(runtime);
        renderer.clock += kPeriod;
        const int droppedBefore = renderer.dropped;
        renderer.Start(runtime, true); // T2's copy is a frame that has its picture
        runtime.Wait();                // begins T3
        renderer.Latch(runtime, true);
        g3 = renderer.End(runtime);
        Print("G1:", g1);
        Print("G2:", g2);
        Print("G3:", g3);
        Check(Exact(g1, kT1) && Exact(g2, kT2), "across a slot: G1 and G2 are each shown on their own frame");
        Check(Exact(g3, kT3), "across a slot: G3 is not given T2 again");
        Check(renderer.dropped == droppedBefore + 1, "across a slot: the duplicate of T2 is the one state dropped");
        Check(renderer.taken == 1 && renderer.lastTaken == kT2,
            "across a slot: the T2 prediction G1's wait left was kept for G2, not dropped");
    }

    std::printf("-- two late frames in a row\n");
    {
        Runtime runtime;
        Renderer renderer;
        g1 = Frame(runtime, renderer, true, false, BeginEnds::BeforeLatch);
        renderer.clock += kPeriod;
        g2 = Frame(runtime, renderer, true, false, BeginEnds::BeforeLatch);
        renderer.clock += kPeriod;
        g3 = Frame(runtime, renderer, true, false, BeginEnds::AfterLatch);
        Print("G1:", g1);
        Print("G2:", g2);
        Print("G3:", g3);
        Check(Exact(g1, kT1) && Exact(g2, kT2) && Exact(g3, kT3), "two late frames: each is shown on its own frame");
        Check(renderer.taken == 0, "two late frames: each wait's state is its own frame's duplicate, none is taken");
    }

    std::printf("-- an Hmd2 slot skipped at the begin that opens the late frame's headset frame\n");
    {
        // the begin ends before the latch: the views are located for the skipped-to frame
        Runtime runtime;
        Renderer renderer;
        g1 = Frame(runtime, renderer, true, true, BeginEnds::BeforeLatch);
        renderer.clock += kPeriod;
        g2 = Frame(runtime, renderer, true, false, BeginEnds::BeforeLatch);
        Print("skip before the latch G1:", g1);
        Print("skip before the latch G2:", g2);
        Check(Exact(g1, kT2), "skip, begin before the latch: G1 is located for and shown on T2");
        Check(Exact(g2, kT3), "skip, begin before the latch: G2 does not reuse T2");
    }
    {
        // scratch A: the begin ends after the latch. Views and displayTime stay one value (T1); the picture
        // is shown on T2 and Hmd2 reprojects the one-slot difference. The next frames must not reuse T2.
        Runtime runtime;
        Renderer renderer;
        g1 = Frame(runtime, renderer, true, true, BeginEnds::AfterLatch);
        renderer.clock += kPeriod;
        g2 = Frame(runtime, renderer, true, false, BeginEnds::BeforeLatch);
        renderer.clock += kPeriod;
        g3 = Frame(runtime, renderer, true, false, BeginEnds::BeforeLatch);
        Print("A G1:", g1);
        Print("A G2:", g2);
        Print("A G3:", g3);
        Check(g1.submitted && g1.frame == kT2 && g1.display == kT1 && g1.views == g1.display,
            "scratch A: the skip after the latch leaves display == views (T1), shown on T2, reprojected");
        Check(Exact(g2, kT3) && Exact(g3, kT4), "scratch A: the frames after it are shown on T3 and T4, none reuses T2");
    }
    {
        // scratch B: the pump is inside begin_frame when EndFrame runs and skips the slot. EndFrame reads
        // nothing and waits for nothing; the runtime ends the begin first, then puts the picture on it.
        Runtime runtime;
        Renderer renderer;
        g1 = Frame(runtime, renderer, true, true, BeginEnds::AtEndFrame);
        renderer.clock += kPeriod;
        runtime.WaitEnd(); // the pump stores its state after the picture went out
        g2 = Frame(runtime, renderer, true, false, BeginEnds::AtEndFrame);
        Print("B G1:", g1);
        Print("B G2:", g2);
        Check(g1.submitted && g1.frame == kT2 && g1.display == kT1 && g1.views == g1.display,
            "scratch B: the held begin leaves display == views, shown on the skipped-to frame T2");
        Check(Exact(g2, kT3), "scratch B: the next frame is drawn for T3, not for the skipped slot");
    }
    {
        // scratch C: the same again on the next frame, where the held read of the v-lf1g head reused T2
        Runtime runtime;
        Renderer renderer;
        g1 = Frame(runtime, renderer, true, true, BeginEnds::AtEndFrame);
        runtime.WaitEnd();
        renderer.clock += kPeriod;
        g2 = Frame(runtime, renderer, true, false, BeginEnds::AtEndFrame);
        runtime.WaitEnd();
        renderer.clock += kPeriod;
        g3 = Frame(runtime, renderer, true, false, BeginEnds::AtEndFrame);
        Print("C G2:", g2);
        Print("C G3:", g3);
        Check(Exact(g2, kT3) && Exact(g3, kT4), "scratch C: held begins in a row, no frame time is used twice");
    }
    {
        // scratch D: an on-time frame (a pumped T1 taken) whose begin skips to T2 after the latch
        for (const bool on : {true, false}) {
            Runtime runtime;
            Renderer renderer;
            runtime.slotReady = true;
            runtime.slotTime = kT1;
            g1 = Frame(runtime, renderer, on, true, BeginEnds::AfterLatch);
            Print(on ? "D G1 (lateFrames on):" : "D G1 (lateFrames 0):", g1);
            Check(g1.submitted && g1.frame == kT2 && g1.display == kT1 && g1.views == kT1,
                on ? "scratch D: the on-time frame is located for and submitted with T1, as with lateFrames 0"
                   : "scratch D: lateFrames 0 does the same");
        }
        // and when the skipped-to frame is open before the latch, lateFrames locates the views for it
        Runtime runtime;
        Renderer renderer;
        runtime.slotReady = true;
        runtime.slotTime = kT1;
        g1 = Frame(runtime, renderer, true, true, BeginEnds::BeforeLatch);
        Print("D' G1:", g1);
        Check(Exact(g1, kT2), "scratch D': an on-time frame whose skipped-to frame is open at the latch is located for it");
    }

    std::printf("-- no picture in the last two periods: the frame is skipped as before\n");
    {
        Runtime runtime;
        Renderer renderer;
        const bool first = renderer.Start(runtime, true); // a late frame, and the shown frame is noted
        renderer.clock += 3 * kPeriod;                  // its picture never went out
        const bool drawn = renderer.Start(runtime, true);
        Check(first && !drawn, "a pump further behind than two periods skips, as before");
    }

    // "lateFrames": 0 is the code before LF1: a ready state is taken, a missed frame is skipped, and the
    // pumped state decides everything. Driven by a fixed pseudo-random sequence of waits and frames.
    {
        std::uint32_t seed = 12345;
        const auto next = [&seed]() {
            seed = seed * 1664525u + 1013904223u;
            return seed >> 16;
        };
        Runtime runtime;
        Renderer renderer;
        PreLateFrames reference;
        bool same = true;
        int frames = 0, skipped = 0;
        for (int step = 0; step < 20000 && same; ++step) {
            if (next() % 4 == 0) {
                runtime.Wait(next() % 5 == 0);
                reference.slotReady = true;
                reference.slotTime = runtime.slotTime;
                continue;
            }
            const bool drawnReference = reference.Start();
            const bool drawn = renderer.Start(runtime, false);
            if (drawn != drawnReference || (drawn && renderer.frameTime != reference.state)) same = false;
            if (runtime.slotReady != reference.slotReady) same = false;
            if (!drawn) {
                ++skipped;
                continue;
            }
            renderer.Latch(runtime, false);
            const Result result = renderer.End(runtime);
            if (result.display != reference.state || result.views != reference.state) same = false;
            ++frames;
        }
        std::printf("lateFrames 0: %d frames drawn, %d skipped over the sequence\n", frames, skipped);
        Check(same && frames > 1000 && skipped > 100,
            "lateFrames 0: the decision, the state taken and the time submitted equal the pre-LF1 rule over 20000 steps");
    }

    // With the feature on, over a pseudo-random sequence of waits (some skipping a slot), frames and begins
    // that end before the latch, after it or under EndFrame: no headset frame gets two pictures, the frames
    // are in order, displayTime is always the views' time, a state taken is later than the frame the last
    // picture went to, and the picture is never shown before its time.
    {
        std::uint32_t seed = 987654;
        const auto next = [&seed]() {
            seed = seed * 1664525u + 1013904223u;
            return seed >> 16;
        };
        Runtime runtime;
        Renderer renderer;
        Ns lastFrame = kT0;
        bool ordered = true, oneValue = true, takenLater = true, neverEarly = true, atMostTwoSlots = true;
        int frames = 0, lateFrames = 0, apart = 0;
        for (int step = 0; step < 20000; ++step) {
            const bool skipSlot = next() % 7 == 0;
            const std::uint32_t order = next() % 3;
            // the pump may have a wait to give before this frame starts
            if (next() % 3 == 0) runtime.Wait(next() % 7 == 0);
            const int takenBefore = renderer.taken;
            const Ns shownBefore = runtime.shownSlot;
            renderer.clock += kPeriod;
            const bool drawn = renderer.Start(runtime, true);
            if (renderer.taken > takenBefore && renderer.lastTaken <= shownBefore) takenLater = false;
            if (!drawn) continue;
            lateFrames += renderer.late ? 1 : 0;
            runtime.WaitBegin(skipSlot);
            if (order == 0) runtime.WaitEnd();
            renderer.Latch(runtime, true);
            if (order == 1) runtime.WaitEnd();
            const Result result = renderer.End(runtime);
            ++frames;
            if (result.frame <= lastFrame) ordered = false;
            lastFrame = result.frame;
            if (result.display != result.views) oneValue = false;
            if (result.display > result.frame) neverEarly = false;
            if (result.frame - result.display > kPeriod * 2) atMostTwoSlots = false;
            if (result.frame != result.display) ++apart;
            // the pump's state arrives after the picture went out
            if (next() % 2 == 0) runtime.WaitEnd();
        }
        std::printf("lateFrames on: %d frames, %d of them late, %d shown on a slot after the one they were located for\n",
            frames, lateFrames, apart);
        Check(frames > 5000 && lateFrames > 1000, "random: the sequence has many frames and many late frames");
        Check(ordered, "random: every picture is on a later headset frame than the one before");
        Check(oneValue, "random: displayTime is always the time the views were located for");
        Check(takenLater, "random: every pumped state taken is later than the frame the last picture went to");
        Check(neverEarly && atMostTwoSlots, "random: a picture is never shown before its time and at most two slots after it");
    }

    CheckShippedCode();

    std::printf("%s\n", s_failures == 0 ? "ALL PASS" : "FAILURES");
    return s_failures == 0 ? 0 : 1;
}
