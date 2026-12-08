// SPDX-License-Identifier: GPL-3.0-or-later
// The Reprojection (Debug) card's remaining diagnostics (port/bettervr/xr/frame_time.h): the render time a frame is
// submitted with, the lateness statistics and the probe line, the compose-to-display line, and the wiring in runtime.cpp.
// Run from the repository root.
#include "bettervr/xr/frame_time.h"

#include <cmath>
#include <cstdio>
#include <string>

static int s_failures = 0;

static void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) s_failures++;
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

int main() {
    // the ring match: newest first, on position and orientation
    {
        struct Entry { float x, z, q[4]; unsigned time; };
        const int size = 8;
        Entry ring[size] = {};
        const float still[4] = {0, 0, 0, 1};
        // a still head: every entry holds the same pose, times 100..107, the newest written last (next = 0 after wrapping)
        for (int i = 0; i < size; i++) ring[i] = {1.0f, 2.0f, {0, 0, 0, 1}, (unsigned)(100 + i)};
        const auto same = [&](const Entry& e) { return ps5ft::SameEyePose(e.x, e.z, e.q, 1.0f, 2.0f, still); };
        int index = ps5ft::NewestMatch(ring, size, 0, same);
        Check(index == size - 1 && ring[index].time == 107, "a still head matches the newest entry, not an old one");
        index = ps5ft::NewestMatch(ring, size, 3, same);
        Check(index == 2 && ring[index].time == 102, "newest first follows the write position round the ring");
        // 256 identical entries, as a head still for a second at 250 Hz
        static Entry big[256];
        for (int i = 0; i < 256; i++) big[i] = {1.0f, 2.0f, {0, 0, 0, 1}, (unsigned)i};
        index = ps5ft::NewestMatch(big, 256, 10, same);
        Check(index == 9, "a full ring of one pose answers with the entry just written");
        // the orientation is part of the match
        const float turned[4] = {0, 0.0436194f, 0, 0.9990482f}; // 5 degrees of yaw
        for (int i = 0; i < size; i++) ring[i] = {1.0f, 2.0f, {0, 0, 0, 1}, (unsigned)i};
        ring[5] = {1.0f, 2.0f, {turned[0], turned[1], turned[2], turned[3]}, 55};
        const auto turnedMatch = [&](const Entry& e) { return ps5ft::SameEyePose(e.x, e.z, e.q, 1.0f, 2.0f, turned); };
        Check(ps5ft::NewestMatch(ring, size, 0, turnedMatch) == 5, "the same position with another orientation is not the same render");
        Check(ps5ft::NewestMatch(ring, size, 0, same) == size - 1, "and the entry with the head's orientation is still found");
        // no match
        const float far[4] = {0, 0, 0, 1};
        const auto none = [&](const Entry& e) { return ps5ft::SameEyePose(e.x, e.z, e.q, 9.0f, 2.0f, far); };
        Check(ps5ft::NewestMatch(ring, size, 0, none) == -1, "no entry with the eye's position: no match");
        Entry zero[4] = {};
        Check(ps5ft::NewestMatch(zero, 4, 0, [&](const Entry& e) { return ps5ft::SameEyePose(e.x, e.z, e.q, 0.0f, 0.0f, still); }) == -1,
            "a ring entry nothing wrote to never matches");
        const float negated[4] = {0, 0, 0, -1};
        Check(ps5ft::SameEyePose(1, 2, still, 1, 2, negated), "q and -q are the same orientation");
        Check(!ps5ft::SameEyePose(1, 2, still, 1.0001f, 2, still), "a tenth of a millimetre apart is not the same position");
    }

    // the render time clamp: at most a display period plus the measured latch-to-display maximum before the landing slot
    {
        bool clamped = true;
        Check(ps5ft::ClampRenderTimeUs(990000, 1000000, 16667, 0.0, &clamped) == 990000 && !clamped, "a time inside the period is kept");
        Check(ps5ft::ClampRenderTimeUs(900000, 1000000, 16667, 0.0, &clamped) == 983333 && clamped, "an older time is held one period before the landing slot");
        Check(ps5ft::ClampRenderTimeUs(900000, 1000000, 16667, 10.0, &clamped) == 973333 && clamped, "the measured maximum widens the window");
        Check(ps5ft::ClampRenderTimeUs(975000, 1000000, 16667, 10.0, &clamped) == 975000 && !clamped, "a time inside period plus maximum is kept");
        Check(ps5ft::ClampRenderTimeUs(0, 1000000, 16667, 10.0, &clamped) == 0 && !clamped, "an unknown time stays unknown");
        Check(ps5ft::ClampRenderTimeUs(5, 0, 16667, 10.0, &clamped) == 5 && !clamped, "no landing time, no clamp");
        Check(ps5ft::ClampRenderTimeUs(1, 10000, 16667, 10.0, &clamped) == 1 && !clamped, "a window longer than the clock's age does not wrap");
        Check(ps5ft::ClampRenderTimeUs(1010000, 1000000, 16667, 10.0, &clamped) == 1010000 && !clamped, "a time after the landing slot is not touched");
    }

    // the landing-minus-render gap and the probe line
    {
        Check(ps5ft::GapSlots(0) == 0 && ps5ft::GapSlots(-3000) == 0 && ps5ft::GapSlots(8332) == 0, "a gap under half a slot is 0 slots");
        Check(ps5ft::GapSlots(8333) == 1 && ps5ft::GapSlots(16667) == 1 && ps5ft::GapSlots(24999) == 1, "a gap of about one slot is 1");
        Check(ps5ft::GapSlots(25000) == 2 && ps5ft::GapSlots(1000000) == 2, "a longer gap is more");
        ps5ft::GapStats gap;
        Check(gap.count == 0 && gap.AvgMs() == 0.0, "no frame, no average gap");
        gap.Add(0), gap.Add(16000), gap.Add(40000), gap.Add(2000);
        Check(gap.slots[0] == 2 && gap.slots[1] == 1 && gap.slots[2] == 1 && gap.count == 4 && std::fabs(gap.AvgMs() - 14.5) < 1e-9, "the gap distribution and its average");
        gap.Reset();
        Check(gap.count == 0 && gap.slots[0] == 0 && gap.slots[2] == 0, "Reset starts the gap distribution again");

        Check(std::fabs(ps5ft::AngleDiffDegrees(170.0, -170.0) - 20.0) < 1e-9 && std::fabs(ps5ft::AngleDiffDegrees(-170.0, 170.0) + 20.0) < 1e-9, "a yaw difference goes the short way round");
        Check(std::fabs(ps5ft::AngleDiffDegrees(10.0, 12.5) - 2.5) < 1e-9, "a small yaw difference is the plain difference");

        char probe[256];
        const double slotDiff[2] = {0.4, -0.02}, nextDiff[2] = {0.83, -0.05};
        gap.Add(0), gap.Add(16667), gap.Add(0);
        ps5ft::FormatProbe(probe, sizeof(probe), true, 28.1, slotDiff, nextDiff, gap);
        Check(std::string(probe) == "Head probe: yaw/pitch deg from now to T (+28.1 ms) +0.40/-0.02, T+16.7 +0.83/-0.05; landing minus render gap slots 0/1/more 2/1/0, avg 5.6 ms (3 frames)",
            "the probe line");
        ps5ft::FormatProbe(probe, sizeof(probe), false, 0.0, slotDiff, nextDiff, gap);
        Check(Contains(probe, "no tracked pose; landing minus render gap slots 0/1/more 2/1/0"), "the probe line without a tracked pose");
        gap.Add(-99999999), gap.Add(99999999);
        const double big[2] = {-179.99, 179.99};
        ps5ft::FormatProbe(probe, sizeof(probe), true, -9999.9, big, big, gap);
        Check(std::string(probe).size() + 32 < 512, "the worst-case probe line fits the log's buffer");
    }

    // the lateness statistics
    {
        ps5ft::Lateness lateness;
        Check(lateness.count == 0 && lateness.Avg() == 0.0, "no frame, no average");
        lateness.Add(12.5);
        lateness.Add(-1.0);
        lateness.Add(20.0);
        Check(lateness.count == 3 && lateness.min == -1.0 && lateness.max == 20.0 && std::fabs(lateness.Avg() - 10.5) < 1e-9, "min, avg and max of three frames");
        lateness.Reset();
        Check(lateness.count == 0 && lateness.min == 0.0 && lateness.max == 0.0, "Reset starts again");
        Check(std::fabs(ps5ft::LatenessMs(1016700, 1000000) - 16.7) < 1e-9, "the lateness is the display time minus the latch, in ms");

        ps5ft::Lateness render, landing;
        char text[256];
        ps5ft::FormatLateness(text, sizeof(text), render, landing);
        Check(std::string(text) == "no frame with a latch time", "no frames say so");
        render.Add(10.0), render.Add(20.0);
        landing.Add(20.0), landing.Add(30.0);
        ps5ft::FormatLateness(text, sizeof(text), render, landing);
        Check(std::string(text) == "render 10.0/15.0/20.0, landing 20.0/25.0/30.0 (2 frames)", "the lateness text");
    }

    // the compose-to-display line
    {
        ps5ft::Lateness lateness;
        char text[96];
        ps5ft::FormatComposeToDisplay(text, sizeof(text), lateness);
        Check(std::string(text) == "Compose to display ms min/avg/max: no frame", "no frame says so");
        lateness.Add(10.0), lateness.Add(20.0), lateness.Add(-2.0);
        ps5ft::FormatComposeToDisplay(text, sizeof(text), lateness);
        Check(std::string(text) == "Compose to display ms min/avg/max: -2.0/9.3/20.0 (3 frames)", "the compose-to-display text");
        lateness.Reset();
        lateness.Add(-123456.7), lateness.Add(123456.7);
        ps5ft::FormatComposeToDisplay(text, sizeof(text), lateness);
        Check(std::string(text).size() < 90, "the worst-case compose-to-display line fits its buffer, far inside the log's 512");
    }

    // the whole state line stays well inside the log's 512 characters
    {
        ps5ft::Lateness render, landing;
        render.Add(-123456.7), render.Add(123456.7), landing.Add(-123456.7), landing.Add(123456.7);
        char text[256];
        ps5ft::FormatLateness(text, sizeof(text), render, landing);
        Check(std::string(text).size() + 190 < 512, "the worst-case state line fits the log's buffer");
    }

    // the wiring in runtime.cpp: the pair is kept from xrEndFrame to the submit, and the frames line is not lengthened
    {
        const std::string runtime = FileText("port/bettervr/xr/runtime.cpp");
        Check(Contains(runtime, "s.located[s.nextLocated] = {eyePose.p, eyePose.q, trackerHead, (uint64_t)(info->displayTime / 1000), sceKernelGetProcessTime()};"),
            "the located ring keeps the time and wall clock beside each pose");
        Check(Contains(runtime, "renderHead = located.trackerHead;") && Contains(runtime, "renderTimeUs = located.timeUs;") && Contains(runtime, "renderLatchAt = located.latchAt;"),
            "a ring match takes the pose, its time and its latch together");
        Check(Contains(runtime, "ps5ft::NewestMatch(s.located,") && Contains(runtime, "ps5ft::SameEyePose(located.leftEye.x"), "the ring is searched newest first on the eye's pose");
        Check(Contains(runtime, "\t\trenderHead = TrackerHeadAt(info->displayTime);\n\t\trenderTimeUs = (uint64_t)(info->displayTime / 1000);\n\t\trenderLatchAt = 0;"),
            "a stale pair takes the live head with the frame's own time (removing the time assignment must fail this test)");
        Check(Contains(runtime, "if (!found && s.reproject)\n\t\t{\n\t\t\trenderTimeUs = 0;") && Contains(runtime, "++session->timeNoMatch;"),
            "a frame with no matching pair goes with the landing time and is counted");
        Check(Contains(runtime, "ps5ft::ClampRenderTimeUs(session->composeTimeUs, landingTimeUs,") && Contains(runtime, "session->timeClamps += timeClamped ? 1 : 0;"),
            "the render time is clamped before the submit and the clamps are counted");
        Check(Contains(runtime, "renderHead = s.shownHead;") && Contains(runtime, "renderTimeUs = s.shownTimeUs;"),
            "a kept pair takes the pose and its time together");
        Check(Contains(runtime, "session->composeHead = renderHead;\n\tsession->composeTimeUs = renderTimeUs;\n\tsession->composeLatchAt = renderLatchAt;"),
            "xrEndFrame stores the time with composeHead");
        Check(Contains(runtime, "const bool submitted = hmd2::submit(ToHmd(renderHead), renderTimeUs);"), "the submit passes the render time with the render pose");
        Check(!Contains(runtime, "s_reprojectionOn") && !Contains(runtime, "s_reprojectionPosition") && !Contains(runtime, "s_frameTimeRender") &&
                  !Contains(runtime, "s_headPose") && !Contains(runtime, "s_reflectionEyeShift") && !Contains(runtime, "s_lightCap48") &&
                  !Contains(runtime, "s_glowTest") && !Contains(runtime, "s_beastClouds") && !Contains(runtime, "s_poseTestYaw") && !Contains(runtime, "YawedQuat"),
            "the removed rows have no setting left; Pose Test stays gone");
        Check(Contains(runtime, "const Pose trackerHead = TrackerHeadAt(info->displayTime);"),
            "xrLocateViews asks for the open slot's display time, as Latch Slot did");
        Check(Contains(runtime, "const int64_t gapUs = (int64_t)landingTimeUs - (int64_t)session->composeTimeUs;") && !Contains(runtime, "NextLeadUs"),
            "the gap is measured from the open slot and the Landing lead is gone");
        Check(Contains(runtime, "ps5ft::FormatProbe(probe, sizeof(probe), probed,") && Contains(runtime, "Log(\"%s\", probe);"), "the probe line is its own Log call");
        Check(!Contains(runtime, "s_lateWarp") && !Contains(runtime, "BetterVR_PS5_SetLateWarp") && !Contains(runtime, "LogReprojectionRows") &&
                  !Contains(runtime, "ReprojectionRowsText"),
            "the Late Warp row and its row-changed text are gone");
        Check(Contains(runtime, "ps5ft::FormatComposeToDisplay(composeLate, sizeof(composeLate), session->latenessCompose);") && Contains(runtime, "Log(\"%s\", composeLate);") &&
                  Contains(runtime, "session->latenessCompose.Add(ps5ft::LatenessMs(landingTimeUs, session->composeAt));") &&
                  Contains(runtime, "session->composeAt = sceKernelGetProcessTime();"),
            "the compose-to-display line is its own Log call, from the compose's submit time and the landing slot");
        const std::string shader = FileText("port/bettervr/xr/shaders/compose.comp");
        Check(!Contains(runtime, "s_holdPressed") && !Contains(runtime, "BetterVR_PS5_HoldTest") && !Contains(runtime, "submit_last") &&
                  !Contains(runtime, "ps5ft::HoldStep") && !Contains(runtime, "composeHoldable"),
            "the Hold Test button, its press flag, its step and its held submit are gone");
        Check(!Contains(runtime, "lateWarp") && !Contains(runtime, "WarpFrameWanted") && !Contains(runtime, "composeWarp") &&
                  !Contains(runtime, "warpStats") && !Contains(runtime, "FormatLateWarp"),
            "the warp block, the fresh pose and time and the 600-frame Late Warp line are gone");
        Check(!Contains(shader, "128u") && !Contains(shader, "warpUv") && !Contains(shader, "warped") &&
                  Contains(shader, "const vec4 s = p.source[eye];") && Contains(shader, "if (ratio.x <= 1.0 && ratio.y <= 1.0)"),
            "compose.comp has no warp path: flag 128, warpUv and the warped single tap are gone, and the 1x tap is as before");
        Check(Contains(runtime, "Log(\"Reprojection (Debug) state: latch to display ms min/avg/max: %s; render time clamped %llu, no matching pair %llu\", lateness,"),
            "the state line is its own Log call, with no row text left to print");
        Check(Contains(runtime, "\"plane quads %llu; TV mirror %s, shown %llu skipped %llu\",") && !Contains(runtime, "skipped %llu%s"),
            "the frames line ends at the TV mirror counts, with no empty text slot");
    }

    std::printf("%s\n", s_failures == 0 ? "ALL PASS" : "FAILURES");
    return s_failures == 0 ? 0 : 1;
}
