// SPDX-License-Identifier: GPL-3.0-or-later
// The Reprojection (Debug) card's Frame Time and Head Pose rows (port/bettervr/xr/frame_time.h): which display time a frame
// is submitted with, the Head Pose row's modes and lead, the lateness statistics and the probe line, and the wiring in runtime.cpp.
// Run from the repository root.
#include "bettervr/xr/frame_time.h"

#include <cmath>
#include <cstdio>
#include <limits>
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
    // the time a frame goes with
    Check(ps5ft::SubmitTimeUs(true, 123456) == 123456, "Render submits the time the views were located with");
    Check(ps5ft::SubmitTimeUs(false, 123456) == 0, "Landing submits 0, which hmd2 takes as the landing frame's own time");
    Check(ps5ft::SubmitTimeUs(true, 0) == 0, "Render with no known time falls back to the landing time");

    // the Glow Test row: four values, anything else reads Off, the names the row-changed and probe lines print
    Check(ps5ft::GlowTestFromValue(0) == ps5ft::GlowTest::Off && ps5ft::GlowTestFromValue(1) == ps5ft::GlowTest::SkipLightRow6 &&
              ps5ft::GlowTestFromValue(2) == ps5ft::GlowTest::SkipParticleRewrite && ps5ft::GlowTestFromValue(3) == ps5ft::GlowTest::LightRow6PerEye,
        "Glow Test values 0 to 3 are Off, Skip Light Row 6, Skip Particle Rewrite, Light Row 6 Per Eye");
    Check(ps5ft::GlowTestFromValue(-1) == ps5ft::GlowTest::Off && ps5ft::GlowTestFromValue(ps5ft::kGlowTestCount) == ps5ft::GlowTest::Off,
        "a Glow Test value out of range reads Off");
    Check(std::string(ps5ft::GlowTestName(ps5ft::GlowTest::Off)) == "Off" && std::string(ps5ft::GlowTestName(ps5ft::GlowTest::SkipLightRow6)) == "Skip Light Row 6" &&
              std::string(ps5ft::GlowTestName(ps5ft::GlowTest::SkipParticleRewrite)) == "Skip Particle Rewrite" &&
              std::string(ps5ft::GlowTestName(ps5ft::GlowTest::LightRow6PerEye)) == "Light Row 6 Per Eye",
        "Glow Test names");

    // the Beast Clouds row: three values, anything else reads Main View, the names the row-changed line prints, and the host's
    // answer (0 main eye view, 1 recorded view, 2 background eye view, which needs a background view to have been written)
    Check(ps5ft::BeastCloudsFromValue(0) == ps5ft::BeastClouds::MainView && ps5ft::BeastCloudsFromValue(1) == ps5ft::BeastClouds::Recorded &&
              ps5ft::BeastCloudsFromValue(2) == ps5ft::BeastClouds::BackdropView && ps5ft::BeastCloudsFromValue(-1) == ps5ft::BeastClouds::MainView &&
              ps5ft::BeastCloudsFromValue(ps5ft::kBeastCloudsCount) == ps5ft::BeastClouds::MainView,
        "Beast Clouds values 0 to 2 are Main View, Recorded, Backdrop View and anything else reads Main View");
    Check(std::string(ps5ft::BeastCloudsName(ps5ft::BeastClouds::MainView)) == "Main View" && std::string(ps5ft::BeastCloudsName(ps5ft::BeastClouds::Recorded)) == "Recorded" &&
              std::string(ps5ft::BeastCloudsName(ps5ft::BeastClouds::BackdropView)) == "Backdrop View",
        "Beast Clouds names");
    Check(ps5ft::BeastCloudsAnswer(ps5ft::BeastClouds::MainView, true) == 0 && ps5ft::BeastCloudsAnswer(ps5ft::BeastClouds::MainView, false) == 0 &&
              ps5ft::BeastCloudsAnswer(ps5ft::BeastClouds::Recorded, false) == 1 && ps5ft::BeastCloudsAnswer(ps5ft::BeastClouds::Recorded, true) == 1 &&
              ps5ft::BeastCloudsAnswer(ps5ft::BeastClouds::BackdropView, true) == 2 && ps5ft::BeastCloudsAnswer(ps5ft::BeastClouds::BackdropView, false) == 0,
        "Beast Clouds answers: Main View 0, Recorded 1, Backdrop View 2 once a background view exists (0 before)");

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

    // the Head Pose row: the mode behind each value, and the lead Landing asks for
    {
        Check(ps5ft::HeadPoseFromValue(0) == ps5ft::HeadPose::LatchSlot && ps5ft::HeadPoseFromValue(1) == ps5ft::HeadPose::Landing &&
                  ps5ft::HeadPoseFromValue(2) == ps5ft::HeadPose::BeginPose,
            "the row's values 0, 1 and 2 are Latch Slot, Landing and Begin Pose");
        Check(ps5ft::HeadPoseFromValue(-1) == ps5ft::HeadPose::LatchSlot && ps5ft::HeadPoseFromValue(3) == ps5ft::HeadPose::LatchSlot,
            "a value out of range is Latch Slot, today's behaviour");
        Check(std::string(ps5ft::HeadPoseName(ps5ft::HeadPose::LatchSlot)) == "Latch Slot" && std::string(ps5ft::HeadPoseName(ps5ft::HeadPose::Landing)) == "Landing" &&
                  std::string(ps5ft::HeadPoseName(ps5ft::HeadPose::BeginPose)) == "Begin Pose",
            "the mode names the log prints");
        Check(ps5ft::LeadUs(ps5ft::HeadPose::LatchSlot, 5000) == 0 && ps5ft::LeadUs(ps5ft::HeadPose::BeginPose, 5000) == 0, "only Landing has a lead");
        Check(ps5ft::LeadUs(ps5ft::HeadPose::Landing, 5000) == 5000, "Landing's lead is the measured gap");
        Check(ps5ft::LeadUs(ps5ft::HeadPose::Landing, 16667) == 8300 && ps5ft::LeadUs(ps5ft::HeadPose::Landing, 8300) == 8300 && ps5ft::LeadUs(ps5ft::HeadPose::Landing, 8299) == 8299,
            "the lead is capped at 8.3 ms");
        Check(ps5ft::LeadUs(ps5ft::HeadPose::Landing, 0) == 0, "no measured gap, no lead");

        Check(ps5ft::NextLeadUs(0, 8000) == 1000, "the measured lead moves an eighth of the way to a gap");
        Check(ps5ft::NextLeadUs(8000, 0) == 7000, "and an eighth of the way back");
        Check(ps5ft::NextLeadUs(0, -5000) == 0 && ps5ft::NextLeadUs(100, -5000) <= 100, "a landing before the views' slot is a gap of 0");
        Check(ps5ft::NextLeadUs(0, 16667) == 1037, "a gap above the cap counts as the cap (8300 / 8)");
        Check(ps5ft::NextLeadUs(4000, 4 * 16667 + 1) == 4000 && ps5ft::NextLeadUs(4000, 3600000) == 4000, "a gap of more than four slots (a kept pair) is left out");
        uint64_t lead = 0;
        for (int i = 0; i < 200; i++)
            lead = ps5ft::NextLeadUs(lead, 16667);
        Check(lead <= ps5ft::kMaxLeadUs && lead >= 8290, "a long run of late frames settles at the cap and never above it");
        lead = 8300;
        for (int i = 0; i < 200; i++)
            lead = ps5ft::NextLeadUs(lead, 0);
        Check(lead < 8, "a long run of on-time frames brings the lead back to about 0");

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

    // the Hold Test's steps
    {
        using ps5ft::HoldAction;
        ps5ft::HoldState hold;
        uint64_t now = 1000000;
        Check(ps5ft::HoldStep(hold, false, true, now) == HoldAction::Submit && !hold.armed && !hold.holding, "no press, no hold: frames go out as always");
        Check(ps5ft::HoldStep(hold, true, false, now) == HoldAction::Submit && hold.armed && !hold.holding, "a press with the menu open (not a stereo picture) waits");
        Check(ps5ft::HoldStep(hold, false, false, now += 16667) == HoldAction::Submit && hold.armed, "the press keeps waiting while the menu is open");
        Check(ps5ft::HoldStep(hold, false, true, now += 16667) == HoldAction::Start && hold.holding && !hold.armed && hold.untilUs == now + ps5ft::kHoldUs,
            "the first stereo frame after the menu starts the hold and ends 5 s later");
        const uint64_t start = now;
        Check(ps5ft::HoldStep(hold, false, true, now += 16667) == HoldAction::Repeat, "the next frames show the held picture again");
        Check(ps5ft::HoldStep(hold, true, true, now += 16667) == HoldAction::Repeat && !hold.armed, "a press during the hold is ignored, not queued");
        Check(ps5ft::HoldStep(hold, false, true, start + ps5ft::kHoldUs - 1) == HoldAction::Repeat, "still held 1 us before the end");
        Check(ps5ft::HoldStep(hold, false, true, start + ps5ft::kHoldUs) == HoldAction::End && !hold.holding && !hold.armed, "the hold ends after 5 s and frames resume");
        Check(ps5ft::HoldStep(hold, false, true, start + ps5ft::kHoldUs + 16667) == HoldAction::Submit, "after the end frames go out as always, with no second hold");

        // the menu opened during a hold ends it at once, so it is never hidden behind the held picture
        ps5ft::HoldState menu;
        ps5ft::HoldStep(menu, true, true, now);
        Check(menu.holding, "a press with a stereo picture on screen starts at once");
        Check(ps5ft::HoldStep(menu, false, true, now + 1) == HoldAction::Repeat, "held");
        Check(ps5ft::HoldStep(menu, false, false, now + 2) == HoldAction::Abort && !menu.holding && !menu.armed, "a frame that is not a stereo picture ends the hold");
        Check(ps5ft::HoldStep(menu, false, true, now + 3) == HoldAction::Submit, "and the frames after it go out as always");

        // a started frame that did not reach Hmd2 leaves the press armed
        ps5ft::HoldState failed;
        ps5ft::HoldStep(failed, true, true, now);
        ps5ft::HoldStartFailed(failed);
        Check(!failed.holding && failed.armed && ps5ft::HoldStep(failed, false, true, now + 1) == HoldAction::Start, "a failed start tries again on the next stereo frame");
    }

    // the Late Warp row's rotation and its mapping to an eye's image coordinates (compose.comp's warpUv is WarpSource)
    {
        const double pi = 3.14159265358979323846;
        const auto yaw = [&](double degrees, float q[4]) { q[0] = 0, q[1] = (float)std::sin(degrees * pi / 360.0), q[2] = 0, q[3] = (float)std::cos(degrees * pi / 360.0); };
        const auto pitch = [&](double degrees, float q[4]) { q[0] = (float)std::sin(degrees * pi / 360.0), q[1] = 0, q[2] = 0, q[3] = (float)std::cos(degrees * pi / 360.0); };
        const auto mul = [](const float a[4], const float b[4], float out[4]) {
            out[0] = a[3] * b[0] + a[0] * b[3] + a[1] * b[2] - a[2] * b[1], out[1] = a[3] * b[1] - a[0] * b[2] + a[1] * b[3] + a[2] * b[0];
            out[2] = a[3] * b[2] + a[0] * b[1] - a[1] * b[0] + a[2] * b[3], out[3] = a[3] * b[3] - a[0] * b[0] - a[1] * b[1] - a[2] * b[2];
        };
        const double width = 1984.0, height = 2048.0;
        // a symmetric field of view, tangents 1 each way (90 degrees), and the two eyes' own: left eye left -1.2 right 1.0, right eye left -1.0 right 1.2
        const float tl = -1.0f, tr = 1.0f, tu = 1.0f, td = -1.0f;
        float delta[4], su = 0, sv = 0;

        // identity: the same pose gives no rotation and every pixel is taken from itself
        const float head[4] = {0.1f, 0.5f, -0.2f, 0.8348f};
        float unit[4];
        {
            const float length = std::sqrt(head[0] * head[0] + head[1] * head[1] + head[2] * head[2] + head[3] * head[3]);
            for (int i = 0; i < 4; i++) unit[i] = head[i] / length;
        }
        ps5ft::WarpDelta(unit, unit, delta);
        bool identity = std::fabs(delta[0]) < 1e-6f && std::fabs(delta[1]) < 1e-6f && std::fabs(delta[2]) < 1e-6f && std::fabs(delta[3] - 1.0f) < 1e-6f && ps5ft::WarpAngleDegrees(delta) < 1e-4;
        for (int i = 0; i < 25 && identity; i++)
        {
            const float u = (float)(i % 5) / 4.0f * 0.9f + 0.05f, v = (float)(i / 5) / 4.0f * 0.9f + 0.05f;
            ps5ft::WarpSource(delta, tl, tr, tu, td, u, v, &su, &sv);
            identity = std::fabs(su - u) < 1e-5f && std::fabs(sv - v) < 1e-5f;
        }
        Check(identity, "Late Warp: the same pose is an identity rotation and gives no shift at any pixel");

        // a known yaw of 1 degree to the left: the centre pixel is taken from tan(1 deg) / 2 of the picture to the left of the centre,
        // 17.3 px of 1984, and its row does not move
        float turn[4], fresh[4];
        yaw(1.0, turn);
        mul(unit, turn, fresh);
        ps5ft::WarpDelta(unit, fresh, delta);
        ps5ft::WarpSource(delta, tl, tr, tu, td, 0.5f, 0.5f, &su, &sv);
        const double expectedShift = 0.5 * std::tan(pi / 180.0) * width;
        Check(std::fabs(ps5ft::WarpAngleDegrees(delta) - 1.0) < 1e-4, "Late Warp: a turn of 1 degree is a warp of 1 degree, whatever the pose it is made from");
        Check(std::fabs((0.5 - su) * width - expectedShift) < 0.01 && std::fabs(expectedShift - 17.31) < 0.01 && std::fabs(sv - 0.5f) < 1e-5f,
            "Late Warp: 1 degree of yaw shifts the centre pixel 17.31 px in a 90 degree eye, to the left of the picture, and no pixel rows");
        // a turn of the head to the right takes it from the right
        yaw(-1.0, turn);
        mul(unit, turn, fresh);
        ps5ft::WarpDelta(unit, fresh, delta);
        ps5ft::WarpSource(delta, tl, tr, tu, td, 0.5f, 0.5f, &su, &sv);
        Check(std::fabs((su - 0.5) * width - expectedShift) < 0.01, "Late Warp: a turn to the right shifts the same amount to the right of the picture");
        // pitch up by 1 degree: the centre pixel is taken from above the picture's centre, a smaller v
        pitch(1.0, turn);
        mul(unit, turn, fresh);
        ps5ft::WarpDelta(unit, fresh, delta);
        ps5ft::WarpSource(delta, tl, tr, tu, td, 0.5f, 0.5f, &su, &sv);
        Check(std::fabs((0.5 - sv) * height - 0.5 * std::tan(pi / 180.0) * height) < 0.01 && std::fabs(su - 0.5f) < 1e-5f,
            "Late Warp: 1 degree of pitch up shifts the centre pixel 17.9 px up the picture and no pixel columns");

        // the two eyes use their own field of view: a yaw of 10 degrees against the closed form x' = (x cos a - sin a) / (x sin a + cos a)
        yaw(10.0, turn);
        mul(unit, turn, fresh);
        ps5ft::WarpDelta(unit, fresh, delta);
        const float eyeLeft[4] = {-1.2f, 1.0f, 1.0f, -1.0f}, eyeRight[4] = {-1.0f, 1.2f, 1.0f, -1.0f}; // tl, tr, tu, td
        float uvEye[2];
        double closedEye[2];
        const float* eyes[2] = {eyeLeft, eyeRight};
        for (int eye = 0; eye < 2; eye++)
        {
            ps5ft::WarpSource(delta, eyes[eye][0], eyes[eye][1], eyes[eye][2], eyes[eye][3], 0.5f, 0.5f, &su, &sv);
            uvEye[eye] = su;
            const double x = eyes[eye][0] + (eyes[eye][1] - eyes[eye][0]) * 0.5, a = 10.0 * pi / 180.0;
            const double xr = (x * std::cos(a) - std::sin(a)) / (x * std::sin(a) + std::cos(a));
            closedEye[eye] = (xr - eyes[eye][0]) / (eyes[eye][1] - eyes[eye][0]);
        }
        Check(std::fabs(uvEye[0] - closedEye[0]) < 1e-5 && std::fabs(uvEye[1] - closedEye[1]) < 1e-5 && std::fabs(uvEye[0] - uvEye[1]) > 1e-3,
            "Late Warp: each eye's pixel is mapped through that eye's own projection (left and right differ and both match the closed form)");
        // outside the picture: a turn of 30 degrees takes the left pixels from beyond the edge, and the UV is held at it
        yaw(30.0, turn);
        mul(unit, turn, fresh);
        ps5ft::WarpDelta(unit, fresh, delta);
        ps5ft::WarpSource(delta, tl, tr, tu, td, 0.02f, 0.5f, &su, &sv);
        Check(su == 0.0f && sv >= 0.0f && sv <= 1.0f, "Late Warp: a source outside the picture is held at its edge");
        // a turn that puts the ray behind the picture's eye keeps the pixel where it is, and the opposite quaternion is the same turn
        yaw(179.0, turn);
        mul(unit, turn, fresh);
        ps5ft::WarpDelta(unit, fresh, delta);
        ps5ft::WarpSource(delta, tl, tr, tu, td, 0.3f, 0.6f, &su, &sv);
        Check(su == 0.3f && sv == 0.6f, "Late Warp: a ray turned behind the picture's eye keeps its pixel");
        float negated[4] = {-fresh[0], -fresh[1], -fresh[2], -fresh[3]}, deltaNegated[4];
        yaw(2.0, turn);
        mul(unit, turn, fresh);
        for (int i = 0; i < 4; i++) negated[i] = -fresh[i];
        ps5ft::WarpDelta(unit, fresh, delta);
        ps5ft::WarpDelta(unit, negated, deltaNegated);
        Check(delta[3] > 0.0f && std::fabs(delta[0] - deltaNegated[0]) < 1e-6f && std::fabs(delta[1] - deltaNegated[1]) < 1e-6f && std::fabs(delta[3] - deltaNegated[3]) < 1e-6f,
            "Late Warp: a pose and its negated quaternion give the same short rotation");

        // the fields of view the warp can take: the left eye's left edge is the right eye's right one, the same up and down
        const float mtl[2] = {-1.2f, -1.0f}, mtr[2] = {1.0f, 1.2f}, mtu[2] = {1.1f, 1.1f}, mtd[2] = {-1.3f, -1.3f};
        const float otl[2] = {-1.2f, -1.2f};
        Check(ps5ft::WarpFovMirrored(mtl, mtr, mtu, mtd) && !ps5ft::WarpFovMirrored(otl, mtr, mtu, mtd), "Late Warp: mirrored fields of view are taken, others are not");

        // which frames Late Warp is tried for: a kept pair (found, not stale) is turned from its own render pose, a stale pair, a mono
        // picture and a frame without a render pose are not
        Check(ps5ft::WarpFrameWanted(true, true, true, true, true, false, false, true), "Late Warp: a stereo picture with a known render pose is turned");
        Check(ps5ft::WarpFrameWanted(true, true, true, true, true, false, false, true) && !ps5ft::WarpFrameWanted(false, true, true, true, true, false, false, true) &&
                  !ps5ft::WarpFrameWanted(true, false, true, true, true, false, false, true) && !ps5ft::WarpFrameWanted(true, true, false, true, true, false, false, true) &&
                  !ps5ft::WarpFrameWanted(true, true, true, false, true, false, false, true) && !ps5ft::WarpFrameWanted(true, true, true, true, false, false, false, true) &&
                  !ps5ft::WarpFrameWanted(true, true, true, true, true, true, false, true) && !ps5ft::WarpFrameWanted(true, true, true, true, true, false, true, true) &&
                  !ps5ft::WarpFrameWanted(true, true, true, true, true, false, false, false),
            "Late Warp: each of row off, Reprojection off, mono compose, one eye, no render pose, stale pair, mono picture and no headset leaves a frame as it was");
        const float goodQ[4] = {0, 0, 0, 1}, goodP[3] = {0.1f, 1.6f, -0.2f};
        const float inf = std::numeric_limits<float>::infinity(), nan = std::numeric_limits<float>::quiet_NaN();
        const float nanQ[4] = {0, nan, 0, 1}, infQ[4] = {0, 0, 0, inf}, nanP[3] = {0, 1, nan}, infP[3] = {-inf, 0, 0};
        Check(ps5ft::WarpPoseFinite(goodQ, goodP) && !ps5ft::WarpPoseFinite(nanQ, goodP) && !ps5ft::WarpPoseFinite(infQ, goodP) && !ps5ft::WarpPoseFinite(goodQ, nanP) &&
                  !ps5ft::WarpPoseFinite(goodQ, infP),
            "Late Warp: a fresh pose with a NaN or infinite quaternion or position component is not used");

        // the statistics and the line they print every 600 frames
        ps5ft::WarpStats stats;
        char text[160];
        ps5ft::FormatLateWarp(text, sizeof(text), stats, 600);
        Check(std::string(text) == "Late Warp: on, no frame was warped in these 600", "Late Warp: a window with no warped frame says so");
        stats.Add(0.5, 14.0), stats.Add(3.0, 20.0), stats.Add(1.0, 12.0);
        ps5ft::FormatLateWarp(text, sizeof(text), stats, 600);
        Check(std::string(text) == "Late Warp: on, warp angle deg avg/max 1.50/3.00, fresh pose horizon ms avg/max 15.3/20.0 (3 of 600 frames)", "Late Warp: the line has the average and maximum of angle and horizon");
        stats.Reset();
        stats.Add(123456.78, 123456.78);
        ps5ft::FormatLateWarp(text, sizeof(text), stats, 600);
        Check(std::string(text).size() < 140, "Late Warp: the worst-case line fits its buffer, far inside the log's 512");
        // the rows' state text with every row at its longest value
        const char worstRows[] = "Reprojection Off, Position Off, Frame Time Render, Head Pose Begin Pose, Reflection Eye Shift Off, Light Cap 160, Glow Test Skip Particle Rewrite, Beast Clouds Backdrop View, Late Warp Off";
        Check(sizeof(worstRows) < 224 && sizeof(worstRows) + 28 + 36 + 100 + 80 < 512, "Late Warp: the rows' text with every row at its longest fits its buffer and the state line fits the log's");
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
        Check(Contains(runtime, "s.located[s.nextLocated] = {eyePose.p, eyePose.q, trackerHead, (uint64_t)(info->displayTime / 1000) + leadUs, sceKernelGetProcessTime(), leadUs};"),
            "the located ring keeps the time (with any Landing lead) and wall clock beside each pose");
        Check(Contains(runtime, "renderHead = located.trackerHead;\n\t\t\t\t\trenderTimeUs = located.timeUs;\n\t\t\t\t\trenderLatchAt = located.latchAt;\n\t\t\t\t\trenderLeadUs = located.leadUs;"),
            "a ring match takes the pose, its time and its lead together");
        Check(Contains(runtime, "ps5ft::NewestMatch(s.located,") && Contains(runtime, "ps5ft::SameEyePose(located.leftEye.x"), "the ring is searched newest first on the eye's pose");
        Check(Contains(runtime, "\t\trenderHead = TrackerHeadAt(info->displayTime);\n\t\trenderTimeUs = (uint64_t)(info->displayTime / 1000);\n\t\trenderLatchAt = 0;"),
            "a stale pair takes the live head with the frame's own time (removing the time assignment must fail this test)");
        Check(Contains(runtime, "if (!found && s.reproject)\n\t\t{\n\t\t\trenderTimeUs = 0;") && Contains(runtime, "++session->timeNoMatch;"),
            "a frame with no matching pair goes with the landing time and is counted");
        Check(Contains(runtime, "ps5ft::ClampRenderTimeUs(session->composeTimeUs, landingTimeUs,") && Contains(runtime, "session->timeClamps += timeClamped ? 1 : 0;"),
            "the render time is clamped before the submit and the clamps are counted");
        Check(Contains(runtime, "renderHead = s.shownHead;\n\t\t\t\trenderTimeUs = s.shownTimeUs;\n\t\t\t\trenderLeadUs = s.shownLeadUs;"),
            "a kept pair takes the pose, its time and its lead together");
        Check(Contains(runtime, "session->composeHead = renderHead;\n\tsession->composeTimeUs = renderTimeUs;\n\tsession->composeLatchAt = renderLatchAt;\n\tsession->composeLeadUs = renderLeadUs;"),
            "xrEndFrame stores the time and lead with composeHead");
        Check(Contains(runtime, "reprojectionOn ? hmd2::submit(renderPose, submitTimeUs) : hmd2::submit()"), "the submit passes the render time");
        Check(Contains(runtime, "static std::atomic<bool> s_reprojectionOn{true}, s_reprojectionPosition{true}, s_frameTimeRender{true};") &&
                  Contains(runtime, "static std::atomic<int> s_headPose{(int)ps5ft::HeadPose::LatchSlot};") && !Contains(runtime, "s_poseTestYaw") && !Contains(runtime, "YawedQuat"),
            "Frame Time defaults to Render, Head Pose to Latch Slot, and Pose Test is gone");
        Check(Contains(runtime, "const Pose trackerHead = mode == ps5ft::HeadPose::BeginPose ? TrackerHeadBegin() : TrackerHeadAt(info->displayTime + (XrTime)leadUs * 1000);") &&
                  Contains(runtime, "const uint64_t leadUs = ps5ft::LeadUs(mode, s_predictLeadUs.load(std::memory_order_relaxed));"),
            "xrLocateViews asks Latch Slot for the open slot, Landing for the slot plus the lead, Begin Pose for Hmd2's own pose");
        Check(Contains(runtime, "const int64_t gapUs = (int64_t)landingTimeUs - (int64_t)(session->composeTimeUs - session->composeLeadUs);") &&
                  Contains(runtime, "s_predictLeadUs.store(ps5ft::NextLeadUs("),
            "the gap is measured from the open slot (the lead taken out) and feeds the lead");
        Check(Contains(runtime, "ps5ft::FormatProbe(probe, sizeof(probe), probed,") && Contains(runtime, "Log(\"%s\", probe);"), "the probe line is its own Log call");
        Check(Contains(runtime, "static std::atomic<bool> s_reflectionEyeShift{true};") &&
                  Contains(runtime, "Head Pose %s, Reflection Eye Shift %s"),
            "Reflection Eye Shift defaults to On and the rows' text names it");
        Check(Contains(runtime, "static std::atomic<bool> s_lightCap48{false};") &&
                  Contains(runtime, "Reflection Eye Shift %s, Light Cap %u") &&
                  Contains(runtime, "s_lightCap48.load(std::memory_order_relaxed) ? 48u : 160u"),
            "Light Cap defaults to 160 and the rows' text names it");
        Check(Contains(runtime, "static std::atomic<int> s_glowTest{(int)ps5ft::GlowTest::Off};") &&
                  Contains(runtime, "Light Cap %u, Glow Test %s") && Contains(runtime, "ps5ft::GlowTestName(ps5ft::GlowTestFromValue(s_glowTest.load(std::memory_order_relaxed)))") &&
                  Contains(runtime, "extern \"C\" int BetterVR_PS5_GlowTest()") && Contains(runtime, "extern \"C\" void BetterVR_PS5_SetGlowTest(int mode)"),
            "Glow Test defaults to Off, the rows' text names it and the host reads it through BetterVR_PS5_GlowTest");
        Check(Contains(runtime, "static std::atomic<int> s_beastClouds{(int)ps5ft::BeastClouds::MainView};") &&
                  Contains(runtime, "Glow Test %s, Beast Clouds %s") && Contains(runtime, "ps5ft::BeastCloudsName(ps5ft::BeastCloudsFromValue(s_beastClouds.load(std::memory_order_relaxed)))") &&
                  Contains(runtime, "extern \"C\" int BetterVR_PS5_BeastCloudsAnswer(bool haveBackdropView)") && Contains(runtime, "extern \"C\" void BetterVR_PS5_SetBeastClouds(int mode)"),
            "Beast Clouds defaults to Main View, the rows' text names it and the host reads it through BetterVR_PS5_BeastCloudsAnswer");
        Check(Contains(runtime, "ps5ft::FormatComposeToDisplay(composeLate, sizeof(composeLate), session->latenessCompose);") && Contains(runtime, "Log(\"%s\", composeLate);") &&
                  Contains(runtime, "session->latenessCompose.Add(ps5ft::LatenessMs(landingTimeUs, session->composeAt));") &&
                  Contains(runtime, "session->composeAt = sceKernelGetProcessTime();"),
            "the compose-to-display line is its own Log call, from the compose's submit time and the landing slot");
        Check(Contains(runtime, "ps5ft::HoldStep(session->hold, s_holdPressed.exchange(false, std::memory_order_relaxed), session->composeHoldable,") &&
                  Contains(runtime, "holdAction == ps5ft::HoldAction::Repeat && hmd2::submit_last()") &&
                  Contains(runtime, "extern \"C\" void BetterVR_PS5_HoldTest()") &&
                  Contains(runtime, "session->composeHoldable = compose == ComposeMode::Stereo && (params.flags & 3u) == 3u && projection && found && !kept && !stalePair && !monoViews;"),
            "the Hold Test submits the held picture again only while the frame is a stereo picture, and every other frame is submitted as before");
        // Late Warp: Off by default and named in the rows' text; the warp is decided and queried before the compose is recorded; a frame
        // that is turned goes through the shader with its rotation and the eyes' tangents; Hmd2 is given the fresh pose and time
        const std::string shader = FileText("port/bettervr/xr/shaders/compose.comp");
        Check(Contains(runtime, "static std::atomic<bool> s_lateWarp{false};") && Contains(runtime, "Beast Clouds %s, Late Warp %s") &&
                  Contains(runtime, "extern \"C\" void BetterVR_PS5_SetLateWarp(bool on)") && Contains(runtime, "char rows[224];") && Contains(runtime, "char rows[224], lateness[160];"),
            "Late Warp defaults to Off, the rows' text names it and the menu sets it through BetterVR_PS5_SetLateWarp");
        Check(Contains(runtime, "if (ps5ft::WarpFrameWanted(s_lateWarp.load(std::memory_order_relaxed), s_reprojectionOn.load(std::memory_order_relaxed),") &&
                  Contains(runtime, "compose == ComposeMode::Stereo, (params.flags & 3u) == 3u, found, stalePair, monoViews, session->hmdUp))") &&
                  Contains(runtime, "if (freshPose.tracked && ps5ft::WarpPoseFinite(freshPose.quat, freshPose.pos))") &&
                  Contains(runtime, "freshPose = hmd2::predicted_pose(freshTimeUs);") && Contains(runtime, "ps5ft::WarpDelta(renderQ, freshPose.quat, delta);") &&
                  Contains(runtime, "const float tangents[4] = {-tl[0], tr[0], tu[0], td[0]};") && Contains(runtime, "params.flags |= 128u;"),
            "Late Warp turns a complete stereo picture with a known render pose, from its own render pose to a pose asked for before the compose, with the eyes' tangents");
        Check(Contains(runtime, "renderHead = s.shownHead;") && !Contains(runtime, "found && !kept && !stalePair && !monoViews && session->hmdUp"),
            "Late Warp: a kept pair has its own render pose (s.shownHead) and the warp gate no longer excludes it");
        Check(Contains(runtime, "bool eyeCopy = !lateWarp && !(params.flags & 16u)") && Contains(runtime, "if (s.fastCompose && !lateWarp && !eyeCopy &&"),
            "a frame Late Warp turns goes through the shader, not the 1x copy or the scaled blit");
        Check(Contains(runtime, "session->composeWarp ? session->composeFreshTimeUs : ps5ft::SubmitTimeUs(frameTimeRender, renderTimeUs);") &&
                  Contains(runtime, "(session->composeWarp ? session->composeFreshPose : ToHmd(renderHead))") && Contains(runtime, "session->composeWarp = lateWarp;") &&
                  Contains(runtime, "session->warpStats.Add(warpDegrees, warpHorizonMs);") && Contains(runtime, "ps5ft::FormatLateWarp(warpLine, sizeof(warpLine), session->warpStats, 600);"),
            "Hmd2 is given the fresh pose and time of a turned frame, and the 600-frame Late Warp line is its own Log call");
        Check(Contains(shader, "128u") && Contains(shader, "vec2 warpUv(int eye, vec2 uv)") && Contains(shader, "const float tl = eye == 0 ? -t4.x : -t4.y;") &&
                  Contains(shader, "const float tr = eye == 0 ? t4.y : t4.x;") && Contains(shader, "const vec3 d = vec3(tl + (tr - tl) * uv.x, t4.z + (t4.w - t4.z) * uv.y, -1.0);") &&
                  Contains(shader, "const vec3 t = 2.0 * cross(q.xyz, d);") && Contains(shader, "const vec3 r = d + q.w * t + cross(q.xyz, t);") && Contains(shader, "if (!(r.z < -0.01))") &&
                  Contains(shader, "return clamp(vec2((xy.x - tl) / (tr - tl), (t4.z - xy.y) / (t4.z - t4.w)), 0.0, 1.0);") && Contains(shader, "uv = warpUv(eye, uv);") && Contains(shader, "const float single = warped ? 1.25 : 1.0;") &&
                  Contains(shader, "if (ratio.x <= single && ratio.y <= single)"),
            "compose.comp's warpUv is ps5ft::WarpSource, with the tangents in the order the runtime packs them (out, in, up, down)");
        Check(Contains(runtime, "if (!submitted)\n\t\t\tsubmitted = reprojectionOn ? hmd2::submit(renderPose, submitTimeUs) : hmd2::submit();"), "a frame with no hold is submitted exactly as before");
        Check(Contains(runtime, "Log(\"Reprojection (Debug) state: %s; latch to display ms min/avg/max: %s; render time clamped %llu, no matching pair %llu\", rows, lateness,"), "the state line is its own Log call");
        Check(Contains(runtime, "\"plane quads %llu; TV mirror %s, shown %llu skipped %llu%s\""), "the frames line's format is unchanged");
    }

    std::printf("%s\n", s_failures == 0 ? "ALL PASS" : "FAILURES");
    return s_failures == 0 ? 0 : 1;
}
