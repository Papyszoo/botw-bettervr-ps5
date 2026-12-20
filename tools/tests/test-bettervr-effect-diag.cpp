// SPDX-License-Identifier: GPL-3.0-or-later
// Host test of the effect diagnostics (the block between "BEGIN effect diagnostics" and "END effect diagnostics" in the
// BetterVR patch's stereo_view.cpp): the windows the pack's per-eye recalc hooks fill through hook_NoteEffectFrame, the
// Beast-only gate of the [bgcam] line's windows, the exact text of both lines and the head yaw speed between two XR
// latches.

#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <thread>
#include <vector>

// stereo_view.cpp's helper, which the block uses
static float ShortestAngleDegrees(float fromDegrees, float toDegrees) {
    float delta = toDegrees - fromDegrees;
    while (delta > 180.0f) delta -= 360.0f;
    while (delta < -180.0f) delta += 360.0f;
    return delta;
}

#include "effect_diag.inc"

static int s_failures = 0;
static int s_checks = 0;

static void Check(bool ok, const char* what, double value) {
    ++s_checks;
    std::printf("%s %s (%.4f)\n", ok ? "PASS" : "FAIL", what, value);
    if (!ok) {
        ++s_failures;
    }
}

static void CheckText(const std::string& got, const std::string& want, const char* what) {
    ++s_checks;
    const bool ok = got == want;
    std::printf("%s %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) {
        ++s_failures;
        std::printf("  got:  %s\n  want: %s\n", got.c_str(), want.c_str());
    }
}

static bool Near(double a, double b, double tolerance) {
    return std::fabs(a - b) <= tolerance;
}

static void ResetAll() {
    for (auto& kind : s_effectWindows) {
        for (auto& eye : kind) eye.Drain();
    }
    s_headYawPeak.store(0.0f);
}

int main() {
    // an empty window reads zeros, and a window without a rewritten block keeps its extremes empty
    {
        EffectWindow window;
        EffectSnapshot empty = window.Drain();
        Check(empty.calls == 0 && empty.low == 0.0f && empty.high == 0.0f, "empty window reads zero", empty.high);
        window.Add(5, 5, 0, true, 7.0f, 9.0f);
        EffectSnapshot none = window.Drain();
        Check(none.calls == 1 && none.seen == 5 && none.captured == 5 && none.rewritten == 0, "blocks seen, none rewritten", none.seen);
        Check(none.oldView == 0 && none.low == 0.0f && none.high == 0.0f, "no rewritten block, no old view and no extremes", none.high);
    }

    // sums, extremes and the old-view count over frames
    {
        EffectWindow window;
        window.Add(8, 8, 8, false, 4.0f, 9.0f);
        window.Add(10, 8, 6, true, 2.0f, 16.0f);
        window.Add(3, 3, 3, false, 5.0f, 5.0f);
        EffectSnapshot got = window.Drain();
        Check(got.calls == 3 && got.seen == 21 && got.captured == 19 && got.rewritten == 17, "window sums", got.rewritten);
        Check(got.oldView == 6, "old-view blocks are the rewritten ones of the old frame", got.oldView);
        Check(got.low == 2.0f && got.high == 16.0f, "window extremes", got.high);
        EffectSnapshot again = window.Drain();
        Check(again.calls == 0 && again.rewritten == 0 && again.high == 0.0f, "drain empties the window", again.calls);
    }

    // a non-finite measure never becomes an extreme
    {
        EffectWindow window;
        window.Add(1, 1, 1, false, std::nanf(""), std::nanf(""));
        window.Add(1, 1, 1, false, 3.0f, 4.0f);
        EffectSnapshot got = window.Drain();
        Check(got.low == 3.0f && got.high == 4.0f, "NaN is ignored", got.low);
    }

    // threads adding at once lose nothing
    {
        EffectWindow window;
        std::vector<std::thread> threads;
        for (int t = 0; t < 4; t++) {
            threads.emplace_back([&window, t] {
                for (int i = 0; i < 20000; i++) window.Add(2, 2, 1, (i & 1) != 0, (float)(t + 1), (float)(10 * (t + 1)));
            });
        }
        for (auto& thread : threads) thread.join();
        EffectSnapshot got = window.Drain();
        Check(got.calls == 80000 && got.seen == 160000 && got.rewritten == 80000 && got.oldView == 40000, "four threads, no lost count", got.calls);
        Check(got.low == 1.0f && got.high == 40.0f, "four threads, extremes", got.high);
    }

    // routing: the windows are per kind and eye, clouds are not counted, and an invalid kind or eye is ignored
    {
        ResetAll();
        NoteEffectFrame(kEffectParticle, 0, 6, 6, 6, 100.0f, 400.0f, false);
        NoteEffectFrame(kEffectCloud, 0, 3, 3, 3, 50.0f, 50.0f, false);
        NoteEffectFrame(kEffectPointLight, 1, 4, 4, 4, 0.0f, 0.25f, true);
        NoteEffectFrame(7, 0, 1, 1, 1, 1.0f, 1.0f, true);
        NoteEffectFrame(kEffectParticle, 2, 1, 1, 1, 1.0f, 1.0f, true);
        EffectSnapshot particles = s_effectWindows[kEffectParticle][0].Drain();
        EffectSnapshot clouds = s_effectWindows[kEffectCloud][0].Drain();
        EffectSnapshot lights = s_effectWindows[kEffectPointLight][1].Drain();
        Check(particles.rewritten == 6 && particles.oldView == 0 && particles.high == 400.0f, "particles counted with their extremes", particles.high);
        Check(clouds.calls == 0, "clouds are not counted in the [effects] line", clouds.calls);
        Check(lights.rewritten == 4 && lights.oldView == 4 && lights.high == 0.25f, "point lights counted with the mismatch and old view", lights.high);
    }

    // the [effects] line
    {
        ResetAll();
        for (int frame = 0; frame < 3; frame++) {
            for (uint32_t eye = 0; eye < 2; eye++) {
                NoteEffectFrame(kEffectParticle, eye, 9, 8, 8, 0.0f, 0.0f, false);
                NoteEffectFrame(kEffectPointLight, eye, 4, 4, 3, 0.0f, 0.0125f * (float)(eye + 1) * (float)(frame + 1), frame == 2);
            }
        }
        NoteEffectFrame(kEffectCapsuleLight, 0, 1, 1, 1, 0.0f, 0.5f, false);
        EffectSnapshot snapshots[kEffectKinds][2];
        for (uint32_t kind = 0; kind < kEffectKinds; kind++) {
            for (uint32_t eye = 0; eye < 2; eye++) snapshots[kind][eye] = s_effectWindows[kind][eye].Drain();
        }
        CheckText(FormatEffectsLine(snapshots, 87.25f),
            "[effects] summary: headYawPeak 87.2 deg/s"
            " particles L calls 3 seen 27 captured 24 rewritten 24 oldView 0 R calls 3 seen 27 captured 24 rewritten 24 oldView 0"
            " pointLights L calls 3 seen 12 captured 12 rewritten 9 oldView 3 mismatchMax 0.0375 R calls 3 seen 12 captured 12 rewritten 9 oldView 3 mismatchMax 0.0750"
            " capsuleLights L calls 1 seen 1 captured 1 rewritten 1 oldView 0 mismatchMax 0.5000 R calls 0 seen 0 captured 0 rewritten 0 oldView 0 mismatchMax 0.0000",
            "the [effects] line");
    }

    // head yaw speed between latches
    {
        HeadYawSpeedTracker tracker;
        const int64_t period = 16'666'667;
        Check(tracker.Update(10.0f, 1, 1'000'000'000) == 0.0f, "the first latch has nothing to compare", 0);
        float speed = tracker.Update(20.0f, 2, 1'000'000'000 + period);
        Check(Near(speed, 600.0, 0.5), "10 degrees in one 60 Hz period is 600 deg/s", speed);
        Check(tracker.Update(30.0f, 2, 1'000'000'000 + 2 * period) == 0.0f, "the same latch again says nothing", 0);
        speed = tracker.Update(10.0f, 3, 1'000'000'000 + 2 * period);
        Check(Near(speed, 600.0, 0.5), "turning back is the same speed, not a sign", speed);
        // a late frame shown at almost the same display time is folded into the next latch
        Check(tracker.Update(20.5f, 4, 1'000'000'000 + 2 * period + 1'000'000) == 0.0f, "latches 1 ms apart say nothing", 0);
        speed = tracker.Update(20.0f, 5, 1'000'000'000 + 3 * period);
        Check(Near(speed, 600.0, 0.5), "the folded latch is measured from the last counted one", speed);
        // the wrap at 180 degrees is the few degrees turned
        HeadYawSpeedTracker wrapped;
        wrapped.Update(179.0f, 1, 0);
        speed = wrapped.Update(-179.0f, 2, period);
        Check(Near(speed, 120.0, 0.5), "2 degrees across +-180 is 120 deg/s", speed);
        // a pause restarts the measure
        HeadYawSpeedTracker paused;
        paused.Update(0.0f, 1, 0);
        Check(paused.Update(90.0f, 2, 400'000'000) == 0.0f, "a gap of 0.4 s is not a speed", 0);
        speed = paused.Update(91.0f, 3, 400'000'000 + period);
        Check(Near(speed, 60.0, 0.5), "and the next latch is measured from the new start", speed);
        // the window keeps the fastest
        ResetAll();
        AtomicRaise(s_headYawPeak, 120.0f);
        AtomicRaise(s_headYawPeak, 480.0f);
        AtomicRaise(s_headYawPeak, 60.0f);
        Check(s_headYawPeak.exchange(0.0f) == 480.0f, "the window keeps the peak", 480);
    }

    std::printf("%s: %d checks, %d failures\n", s_failures == 0 ? "ALL PASS" : "FAILED", s_checks, s_failures);
    return s_failures == 0 ? 0 : 1;
}
