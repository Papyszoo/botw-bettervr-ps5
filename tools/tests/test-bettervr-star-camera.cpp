// SPDX-License-Identifier: GPL-3.0-or-later
// Host model of the pack's star camera (updateParticles.cpp, hook_captureStarCamera and recalcStarCamera) in a Divine
// Beast. The star dome is centred where the game put it, the interior camera, and the Beast's background pass draws it
// from the background camera about 3,700 units away, so the dome's far side is past the 25,000 far plane. The logged
// values are the rc4 console session's (rc4-logs/BetterVR_log.txt, the "[bgcam] shadow context" lines): the background
// camera's view translation, and the projection's near 0.1 / far 25000 (rows -1.0000, -0.2000, from the "[bgcam] entry
// depth" line). The dome radius (24650) and the focal length (716.5 px of a 1920x1080 frame) are the s1 fit to the
// measured hole sizes, not logged values. The model asserts: with the translation kept (the flag is off, what the pack
// wrote before), stars on screen are clipped in the probes where the interior is ahead of the background camera; with
// it dropped (the host's isBackgroundViewActive() was 1 at capture) none are, whatever the eye's rotation; in the open
// world (the dome camera-centred) the written matrix is the same one the pack wrote before and nothing is clipped. The
// shell wrapper checks that the patch the build applies carries the flag and the three zeroed terms this model ports.

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

typedef unsigned int uint32;

// the host's isBackgroundViewActive() answer, sampled at capture
static uint32 gHostSaysBeast = 0;
static float gWritten[16];

static void gpuWriteWordsLE(uint32, const float* data, uint32 count) {
    for (uint32 i = 0; i < count; i++) gWritten[i] = data[i];
}

struct StarBlockEntry {
    uint32 va;
    float m[16];
    float v[12];
    float recordRot[9];
    uint32 background;     // drawn by a Divine Beast's background pass (view 22)
};

// updateParticles.cpp, hook_captureStarCamera after its guards: v = inverse(P) * m
static void Capture(StarBlockEntry* entry, const float* m, const float* proj, const float* view) {
    float v[12];
    for (uint32 k = 0; k < 4; k++) {
        v[0 * 4 + k] = (m[0 * 4 + k] + proj[2] * m[3 * 4 + k]) / proj[0];
        v[1 * 4 + k] = (m[1 * 4 + k] + proj[6] * m[3 * 4 + k]) / proj[5];
        v[2 * 4 + k] = -m[3 * 4 + k];
    }
    entry->va = 1;
    entry->background = gHostSaysBeast ? 1u : 0u;
    for (uint32 k = 0; k < 16; k++) entry->m[k] = m[k];
    for (uint32 k = 0; k < 12; k++) entry->v[k] = v[k];
    for (uint32 r = 0; r < 3; r++) {
        for (uint32 k = 0; k < 3; k++) entry->recordRot[r * 3 + k] = view[r * 4 + k];
    }
}

// updateParticles.cpp, recalcStarCamera, line for line; the background flag check is the one added statement
static void RecalcStarCamera(const StarBlockEntry* entry, const float* eyeView, const float* eyeProj) {
    const float* m = entry->m;
    const float* v = entry->v;

    float q[9];
    for (uint32 i = 0; i < 3; i++) {
        for (uint32 j = 0; j < 3; j++) {
            q[i * 3 + j] = eyeView[i * 4 + 0] * entry->recordRot[j * 3 + 0] + eyeView[i * 4 + 1] * entry->recordRot[j * 3 + 1] + eyeView[i * 4 + 2] * entry->recordRot[j * 3 + 2];
        }
    }
    float vn[12];
    for (uint32 i = 0; i < 3; i++) {
        for (uint32 k = 0; k < 4; k++) {
            vn[i * 4 + k] = q[i * 3 + 0] * v[0 * 4 + k] + q[i * 3 + 1] * v[1 * 4 + k] + q[i * 3 + 2] * v[2 * 4 + k];
        }
    }

    if (entry->background != 0) {
        vn[3] = 0.0f;
        vn[7] = 0.0f;
        vn[11] = 0.0f;
    }

    float len3 = m[12] * m[12] + m[13] * m[13] + m[14] * m[14];
    float depthScale = -(m[8] * m[12] + m[9] * m[13] + m[10] * m[14]) / len3;

    float out[16];
    for (uint32 r = 0; r < 2; r++) {
        for (uint32 k = 0; k < 4; k++) {
            out[r * 4 + k] = eyeProj[r * 4 + 0] * vn[0 * 4 + k] + eyeProj[r * 4 + 1] * vn[1 * 4 + k] + eyeProj[r * 4 + 2] * vn[2 * 4 + k];
        }
        out[r * 4 + 3] += eyeProj[r * 4 + 3];
    }
    for (uint32 k = 0; k < 4; k++) {
        out[2 * 4 + k] = m[2 * 4 + k] + depthScale * (vn[2 * 4 + k] - v[2 * 4 + k]);
        out[3 * 4 + k] = -vn[2 * 4 + k];
    }
    gpuWriteWordsLE(entry->va, out, 16);
}

static const double kPi = 3.14159265358979323846;
static const double kNear = 0.1;
static const double kFar = 25000.0;
static const double kDomeRadius = 24650.0;   // the s1 fit, not logged
static const double kFocalPx = 716.5;        // st1's mean focal length in the 1920x1080 recording

// a rotation about y then x, row-major 3x3
static void Rotation(double yawDeg, double pitchDeg, double r[9]) {
    const double y = yawDeg * kPi / 180.0, p = pitchDeg * kPi / 180.0;
    const double cy = std::cos(y), sy = std::sin(y), cp = std::cos(p), sp = std::sin(p);
    const double ry[9] = { cy, 0, sy, 0, 1, 0, -sy, 0, cy };
    const double rx[9] = { 1, 0, 0, 0, cp, -sp, 0, sp, cp };
    for (int i = 0; i < 3; i++) {
        for (int j = 0; j < 3; j++) r[i * 3 + j] = rx[i * 3 + 0] * ry[0 * 3 + j] + rx[i * 3 + 1] * ry[1 * 3 + j] + rx[i * 3 + 2] * ry[2 * 3 + j];
    }
}

struct Probe {
    const char* time;     // the rc4 session's "[bgcam] shadow context" line
    double t[3];          // its "background pos": the dome's centre in the background camera's view space
    bool holeExpected;    // s1's direction rule: the interior is ahead, tau = -t_z above 350
};

// BetterVR_log.txt lines 34641, 34645, 34999, 35003, 35063 (hole) and 34712, 34774, 34807 (none)
static const Probe kProbes[] = {
    { "11:32:39.071", { -1032.7, -164.7, -3580.2 }, true },
    { "11:32:43.154", { -2375.2, -480.7, -2871.5 }, true },
    { "11:38:36.312", { -381.3, -129.8, -3708.0 }, true },
    { "11:38:38.493", { -1739.2, -193.2, -3325.0 }, true },
    { "11:39:44.121", { -387.1, -43.8, -3655.9 }, true },
    { "11:33:43.745", { -3462.7, -575.1, 1141.6 }, false },
    { "11:34:58.160", { -173.6, -202.3, 3697.2 }, false },
    { "11:35:16.582", { 3367.1, -415.8, 1519.3 }, false },
};

struct Result {
    int clippedOnScreen = 0;   // beyond the far plane, inside the frame
    int onScreen = 0;
    int farPastPlane = 0;      // anywhere beyond the far plane, on screen or not
    double meanNdcX = 0.0, meanNdcY = 0.0;
    double maxViewDepth = 0.0;
};

// the star positions are the unit directions: clip = out * (u, 1), as the shader does with the star block
static Result Measure(const float out[16], const std::vector<double>& dirs) {
    Result res;
    double sx = 0.0, sy = 0.0;
    for (size_t i = 0; i + 2 < dirs.size(); i += 3) {
        double c[4];
        for (int r = 0; r < 4; r++) c[r] = out[r * 4 + 0] * dirs[i] + out[r * 4 + 1] * dirs[i + 1] + out[r * 4 + 2] * dirs[i + 2] + out[r * 4 + 3];
        const double w = c[3];
        if (w <= 0.0) continue;   // behind the camera
        res.maxViewDepth = std::max(res.maxViewDepth, w);
        const bool beyondFar = c[2] > w;
        res.farPastPlane += beyondFar ? 1 : 0;
        if (std::fabs(c[0]) <= w && std::fabs(c[1]) <= w) {
            res.onScreen++;
            if (beyondFar) {
                res.clippedOnScreen++;
                sx += c[0] / w;
                sy += c[1] / w;
            }
        }
    }
    if (res.clippedOnScreen > 0) {
        res.meanNdcX = sx / res.clippedOnScreen;
        res.meanNdcY = sy / res.clippedOnScreen;
    }
    return res;
}

static std::vector<double> Dome(int count) {
    std::vector<double> dirs;
    const double golden = kPi * (3.0 - std::sqrt(5.0));
    for (int i = 0; i < count; i++) {
        const double z = 1.0 - 2.0 * (i + 0.5) / count;
        const double r = std::sqrt(1.0 - z * z);
        dirs.push_back(r * std::cos(golden * i));
        dirs.push_back(r * std::sin(golden * i));
        dirs.push_back(z);
    }
    return dirs;
}

static int gFailures = 0;
static void Check(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "PASS" : "FAIL", what);
    gFailures += ok ? 0 : 1;
}

// the game's star block for a dome of radius R whose centre is t in the drawing camera's view space (rotation rv)
static void StarBlock(const double t[3], const double rv[9], const float proj[16], StarBlockEntry* entry, float view[12]) {
    double vv[12];   // the star view's rows 0-2: R * rv, then t
    for (int i = 0; i < 3; i++) {
        for (int j = 0; j < 3; j++) vv[i * 4 + j] = kDomeRadius * rv[i * 3 + j];
        vv[i * 4 + 3] = t[i];
    }
    float m[16];
    for (int k = 0; k < 4; k++) {
        m[0 * 4 + k] = (float)(proj[0] * vv[0 * 4 + k] + proj[2] * vv[2 * 4 + k]);
        m[1 * 4 + k] = (float)(proj[5] * vv[1 * 4 + k] + proj[6] * vv[2 * 4 + k]);
        m[2 * 4 + k] = (float)(proj[10] * vv[2 * 4 + k] + (k == 3 ? proj[11] : 0.0));
        m[3 * 4 + k] = (float)-vv[2 * 4 + k];
    }
    for (int i = 0; i < 3; i++) {
        for (int j = 0; j < 3; j++) view[i * 4 + j] = (float)rv[i * 3 + j];
        view[i * 4 + 3] = 0.0f;
    }
    Capture(entry, m, proj, view);
}

int main() {
    // the background pass's projection: the frame's focal terms, near 0.1, far 25000, OpenGL depth rows
    float proj[16] = {};
    proj[0] = (float)(kFocalPx / 960.0);
    proj[5] = (float)(kFocalPx / 540.0);
    proj[10] = (float)(-(kFar + kNear) / (kFar - kNear));
    proj[11] = (float)(-2.0 * kFar * kNear / (kFar - kNear));
    proj[14] = -1.0f;

    const std::vector<double> dirs = Dome(200000);
    double rv[9];
    Rotation(0.0, 0.0, rv);

    std::printf("projection rows %.7f %.7f, dome radius %.0f, %zu stars\n", proj[10], proj[11], kDomeRadius, dirs.size() / 3);

    // the eye views: the recorded one, and a head turned 25 degrees, 10 degrees up
    double headRot[9];
    Rotation(25.0, 10.0, headRot);
    float eyeSame[12] = {}, eyeTurned[12] = {};
    for (int i = 0; i < 3; i++) {
        for (int j = 0; j < 3; j++) {
            eyeSame[i * 4 + j] = (float)rv[i * 3 + j];
            eyeTurned[i * 4 + j] = (float)headRot[i * 3 + j];
        }
    }

    for (const Probe& probe : kProbes) {
        std::printf("-- probe %s, dome centre (%.1f, %.1f, %.1f), |t| %.1f\n", probe.time, probe.t[0], probe.t[1], probe.t[2],
            std::sqrt(probe.t[0] * probe.t[0] + probe.t[1] * probe.t[1] + probe.t[2] * probe.t[2]));
        StarBlockEntry entry;
        float view[12];
        // a capture outside the background pass: the old behaviour, translation kept
        gHostSaysBeast = 0;
        StarBlock(probe.t, rv, proj, &entry, view);
        RecalcStarCamera(&entry, eyeSame, proj);
        const Result before = Measure(gWritten, dirs);
        Check(entry.background == 0 && std::fabs(entry.v[3] - (float)probe.t[0]) < 0.5f && std::fabs(entry.v[11] - (float)probe.t[2]) < 0.5f,
            "a non-background capture keeps the star view's translation");

        // the Divine Beast's background pass: the flag is sampled at capture and drops the translation
        gHostSaysBeast = 1;
        StarBlock(probe.t, rv, proj, &entry, view);
        Check(entry.background == 1, "a Divine Beast background capture sets the flag");
        RecalcStarCamera(&entry, eyeSame, proj);
        const Result after = Measure(gWritten, dirs);
        RecalcStarCamera(&entry, eyeTurned, proj);
        const Result afterTurned = Measure(gWritten, dirs);

        gHostSaysBeast = 0;
        StarBlock(probe.t, rv, proj, &entry, view);
        RecalcStarCamera(&entry, eyeTurned, proj);
        const Result beforeTurned = Measure(gWritten, dirs);

        std::printf("   kept translation: %d of %d on-screen stars past far (%.3f of the frame), mean NDC (%+.2f, %+.2f), max depth %.0f\n",
            before.clippedOnScreen, before.onScreen, before.onScreen ? (double)before.clippedOnScreen / before.onScreen : 0.0,
            before.meanNdcX, before.meanNdcY, before.maxViewDepth);
        std::printf("   dropped          : %d of %d, max depth %.0f; turned head: kept %d, dropped %d\n", after.clippedOnScreen, after.onScreen,
            after.maxViewDepth, beforeTurned.clippedOnScreen, afterTurned.clippedOnScreen);

        if (probe.holeExpected) {
            Check(before.clippedOnScreen > 1000, "kept translation: a hole of far-clipped stars on screen");
            Check(std::fabs(before.meanNdcX) < 0.2 && std::fabs(before.meanNdcY) < 0.2, "the hole is near the screen's centre");
        } else {
            Check(before.clippedOnScreen == 0, "kept translation: no hole while the interior is behind the camera");
        }
        Check(after.clippedOnScreen == 0 && after.farPastPlane == 0, "dropped translation: no star past the far plane");
        Check(afterTurned.clippedOnScreen == 0 && afterTurned.farPastPlane == 0, "dropped translation, head turned: no star past the far plane");
        Check(after.maxViewDepth < kFar, "dropped translation: the dome's depth is its radius, under the far plane");
    }

    // the open world: the dome is camera-centred (translation 0) and the host answers 0; the matrix written is the one
    // the pack wrote before this change, and nothing is clipped
    {
        const double centre[3] = { 0.0, 0.0, 0.0 };
        StarBlockEntry entry;
        float view[12];
        gHostSaysBeast = 0;
        StarBlock(centre, rv, proj, &entry, view);
        RecalcStarCamera(&entry, eyeTurned, proj);
        float asNow[16];
        std::memcpy(asNow, gWritten, sizeof(asNow));
        const Result open = Measure(asNow, dirs);
        std::printf("-- open world: %d past far, max depth %.0f\n", open.farPastPlane, open.maxViewDepth);
        Check(open.farPastPlane == 0, "open world: no star past the far plane");
        // a background capture of a camera-centred dome changes nothing either: the translation is already 0
        gHostSaysBeast = 1;
        StarBlock(centre, rv, proj, &entry, view);
        RecalcStarCamera(&entry, eyeTurned, proj);
        bool same = true;
        for (int i = 0; i < 16; i++) same = same && std::fabs(gWritten[i] - asNow[i]) <= 1.0e-3f * (1.0f + std::fabs(asNow[i]));
        Check(same, "open world: zeroing a zero translation leaves the matrix as it is");
        Check(std::fabs(entry.v[3]) < 1.0e-3f && std::fabs(entry.v[7]) < 1.0e-3f && std::fabs(entry.v[11]) < 1.0e-3f,
            "open world: the translation the pack captured is 0");
    }

    std::printf("%s\n", gFailures == 0 ? "all checks passed" : "FAILED");
    return gFailures == 0 ? 0 : 1;
}
