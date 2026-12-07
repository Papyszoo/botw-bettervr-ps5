// SPDX-License-Identifier: GPL-3.0-or-later
// The Reprojection (Debug) card's Frame Time and Pose Test rows (port/bettervr/xr/frame_time.h): which display time a frame
// is submitted with, the Pose Test's yaw, the lateness statistics and their log text, and the wiring in runtime.cpp.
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

// yaw (about +y) of a quaternion x, y, z, w, in degrees, from the forward vector it gives -z
static float YawDegrees(const float q[4]) {
    const float x = q[0], y = q[1], z = q[2], w = q[3];
    const float fx = -2.0f * (x * z + w * y), fz = -(1.0f - 2.0f * (x * x + y * y));
    return std::atan2(-fx, -fz) * 180.0f / 3.14159265358979f;
}

int main() {
    // the time a frame goes with
    Check(ps5ft::SubmitTimeUs(true, 123456) == 123456, "Render submits the time the views were located with");
    Check(ps5ft::SubmitTimeUs(false, 123456) == 0, "Landing submits 0, which hmd2 takes as the landing frame's own time");
    Check(ps5ft::SubmitTimeUs(true, 0) == 0, "Render with no known time falls back to the landing time");

    // the Pose Test's yaw
    {
        const float identity[4] = {0, 0, 0, 1};
        float out[4];
        ps5ft::YawedQuat(identity, ps5ft::kPoseTestYawDegrees, out);
        Check(std::fabs(YawDegrees(out) - 10.0f) < 1e-3f, "Yaw +10 turns the identity pose by +10 degrees");
        Check(std::fabs(out[0]) < 1e-6f && std::fabs(out[2]) < 1e-6f && out[1] > 0.0f, "the turn is about +y");
        Check(std::fabs(out[0] * out[0] + out[1] * out[1] + out[2] * out[2] + out[3] * out[3] - 1.0f) < 1e-5f, "the result is a unit quaternion");

        // a head already yawed 90 degrees and pitched: the yaw is added in the world, the result stays 10 degrees on
        const float half = 45.0f * 3.14159265358979f / 180.0f;
        const float q[4] = {0, std::sin(half), 0, std::cos(half)};
        ps5ft::YawedQuat(q, 10.0f, out);
        Check(std::fabs(YawDegrees(out) - 100.0f) < 1e-3f, "a head at yaw 90 ends at 100");
        float same[4] = {q[0], q[1], q[2], q[3]};
        ps5ft::YawedQuat(same, 10.0f, same);
        Check(std::fabs(same[1] - out[1]) < 1e-6f && std::fabs(same[3] - out[3]) < 1e-6f, "the quaternion may be turned in place");
        const float tilted[4] = {0.2588190f, 0, 0, 0.9659258f}; // pitch 30 degrees
        ps5ft::YawedQuat(tilted, 10.0f, out);
        Check(std::fabs(out[0] * out[0] + out[1] * out[1] + out[2] * out[2] + out[3] * out[3] - 1.0f) < 1e-5f, "a pitched head stays a unit quaternion");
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

    // the whole state line stays well inside the log's 512 characters
    {
        ps5ft::Lateness render, landing;
        render.Add(-123456.7), render.Add(123456.7), landing.Add(-123456.7), landing.Add(123456.7);
        char text[256];
        ps5ft::FormatLateness(text, sizeof(text), render, landing);
        Check(std::string(text).size() + 140 < 512, "the worst-case state line fits the log's buffer");
    }

    // the wiring in runtime.cpp: the pair is kept from xrEndFrame to the submit, and the frames line is not lengthened
    {
        const std::string runtime = FileText("port/bettervr/xr/runtime.cpp");
        Check(Contains(runtime, "s.located[s.nextLocated] = {eyePose.p, trackerHead, (uint64_t)(info->displayTime / 1000), sceKernelGetProcessTime()};"),
            "the located ring keeps the time and wall clock beside each pose");
        Check(Contains(runtime, "renderHead = located.trackerHead;\n\t\t\t\t\trenderTimeUs = located.timeUs;"), "a ring match takes the pose and its time together");
        Check(Contains(runtime, "renderHead = s.shownHead;\n\t\t\t\trenderTimeUs = s.shownTimeUs;"), "a kept pair takes the pose and its time together");
        Check(Contains(runtime, "session->composeHead = renderHead;\n\tsession->composeTimeUs = renderTimeUs;"), "xrEndFrame stores the time with composeHead");
        Check(Contains(runtime, "hmd2::submit(renderPose, reprojectionOn ? submitTimeUs : 0)"), "the submit passes the render time");
        Check(Contains(runtime, "static std::atomic<bool> s_reprojectionOn{true}, s_reprojectionPosition{true}, s_frameTimeRender{true}, s_poseTestYaw{false};"),
            "Frame Time defaults to Render and Pose Test to Off");
        Check(Contains(runtime, "static std::atomic<bool> s_reflectionEyeShift{true};") &&
                  Contains(runtime, "Pose Test %s, Reflection Eye Shift %s"),
            "Reflection Eye Shift defaults to On and the rows' text names it");
        Check(Contains(runtime, "static std::atomic<bool> s_lightCap48{true};") &&
                  Contains(runtime, "Reflection Eye Shift %s, Light Cap %u") &&
                  Contains(runtime, "s_lightCap48.load(std::memory_order_relaxed) ? 48u : 160u"),
            "Light Cap defaults to 48 and the rows' text names it");
        Check(Contains(runtime, "Log(\"Reprojection (Debug) state: %s; latch to display ms min/avg/max: %s\", rows, lateness);"), "the state line is its own Log call");
        Check(Contains(runtime, "\"plane quads %llu; TV mirror %s, shown %llu skipped %llu%s\""), "the frames line's format is unchanged");
    }

    std::printf("%s\n", s_failures == 0 ? "ALL PASS" : "FAILURES");
    return s_failures == 0 ? 0 : 1;
}
