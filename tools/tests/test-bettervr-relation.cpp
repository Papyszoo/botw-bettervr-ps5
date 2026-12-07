// SPDX-License-Identifier: GPL-3.0-or-later
// Host test of the backdrop relation tracker (BackgroundRelationTracker in the BetterVR patch's stereo_view.cpp).
// The game's background look-at is a float32 vector far from the origin, so the yaw the hook measures moves in steps of
// about 0.14 degrees: the measured relation toggles between two levels while the world is still. The cases drive the
// tracker with that lattice: the toggle noise, a jump, a steady drift (a circling Beast) and a new entry.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <limits>

// pch.h's NormalizeDegrees, which the block uses
inline float NormalizeDegrees(float degrees) {
    float normalized = std::remainder(degrees, 360.0f);
    if (normalized <= -180.0f) {
        normalized += 360.0f;
    }
    else if (normalized > 180.0f) {
        normalized -= 360.0f;
    }
    return normalized;
}

#include "tracker.inc"

static int s_failures = 0;
static int s_checks = 0;

static void Check(bool ok, const char* what, double value) {
    ++s_checks;
    std::printf("%s %s (%.4f)\n", ok ? "PASS" : "FAIL", what, value);
    if (!ok) {
        ++s_failures;
    }
}

static constexpr uint64_t kFrameNs = 16'666'667;
static constexpr float kLattice = 0.14f;
// the summary's step threshold: a frame's move of the recorded base above it is counted as a vibration step
static constexpr float kStepThreshold = 0.05f;

// a deterministic random source
struct Random {
    uint32_t state;
    float Next() {
        state ^= state << 13;
        state ^= state >> 17;
        state ^= state << 5;
        return (float)(state & 0xFFFFFF) / 16777216.0f;
    }
};

struct Stats {
    double sum = 0.0;
    double sumSquares = 0.0;
    double count = 0.0;
    float maxStep = 0.0f;
    float previous = 0.0f;
    bool hasPrevious = false;

    void Add(float value) {
        sum += value;
        sumSquares += (double)value * value;
        count += 1.0;
        if (hasPrevious) {
            maxStep = std::max(maxStep, std::fabs(value - previous));
        }
        previous = value;
        hasPrevious = true;
    }

    double Deviation() const {
        const double mean = sum / count;
        return std::sqrt(std::max(0.0, sumSquares / count - mean * mean));
    }
};

// the relation while the world is still: the measurement toggles between 0 and `amplitude` at about `rate` per second
static void ToggleCase(const char* name, float rate, float amplitude) {
    double worstRatio = 0.0;
    float worstStep = 0.0f;
    for (uint32_t seed = 1; seed <= 12; ++seed) {
        Random random{ seed * 2654435761u };
        BackgroundRelationTracker tracker;
        uint64_t now = 1'000'000'000;
        bool high = false;
        Stats input, output;
        for (int frame = 0; frame < 3600; ++frame) {
            if (random.Next() < rate / 60.0f) {
                high = !high;
            }
            const float measured = high ? amplitude : 0.0f;
            tracker.Update(measured, now);
            now += kFrameNs;
            if (frame >= 900) {
                input.Add(measured);
                output.Add(tracker.degrees);
            }
        }
        worstRatio = std::max(worstRatio, output.Deviation() / input.Deviation());
        worstStep = std::max(worstStep, output.maxStep);
    }
    char label[128];
    std::snprintf(label, sizeof(label), "%s: the output's deviation is under 0.6 of the input's (worst of 12 seeds)", name);
    Check(worstRatio < 0.6, label, worstRatio);
    std::snprintf(label, sizeof(label), "%s: no frame moves the output by the summary's step threshold", name);
    Check(worstStep < kStepThreshold, label, worstStep);
}

int main() {
    ToggleCase("toggle 6/s 0.14 deg", 6.0f, kLattice);
    ToggleCase("toggle 17/s 0.14 deg", 17.0f, kLattice);
    ToggleCase("toggle 3/s 0.14 deg", 3.0f, kLattice);
    ToggleCase("toggle 10/s 0.2 deg", 10.0f, 0.2f);

    // a 5 degree jump after a still second: adopted by the very next sample, no slide
    {
        BackgroundRelationTracker tracker;
        uint64_t now = 1'000'000'000;
        for (int frame = 0; frame < 120; ++frame) {
            tracker.Update(frame % 7 < 3 ? 0.0f : kLattice, now);
            now += kFrameNs;
        }
        tracker.Update(5.0f + kLattice, now);
        Check(std::fabs(tracker.degrees - (5.0f + kLattice)) < 1.0e-4f, "5 degree jump: adopted at once", tracker.degrees);
        Check(tracker.velocity == 0.0f || std::fabs(tracker.velocity) < 0.5f, "5 degree jump: no velocity is invented", tracker.velocity);
        float worst = 0.0f;
        for (int frame = 0; frame < 120; ++frame) {
            now += kFrameNs;
            tracker.Update(5.0f + (frame % 7 < 3 ? 0.0f : kLattice), now);
            worst = std::max(worst, std::fabs(tracker.degrees - 5.07f));
        }
        Check(worst < 0.2f, "5 degree jump: the following second stays on the new level", worst);
    }

    // a jump of 1 degree is adopted at once as well
    {
        BackgroundRelationTracker tracker;
        uint64_t now = 1'000'000'000;
        for (int frame = 0; frame < 60; ++frame) {
            tracker.Update(10.0f, now);
            now += kFrameNs;
        }
        tracker.Update(11.0f, now);
        Check(std::fabs(tracker.degrees - 11.0f) < 1.0e-4f, "1 degree jump: adopted at once", tracker.degrees);
    }

    // a steady drift of 5 degrees per second through the lattice (the measurement is the lattice level below the
    // truth, so the lattice's own mean error is 0.07 degrees)
    for (const float rate : { 5.0f, -5.0f, 2.0f }) {
        BackgroundRelationTracker tracker;
        uint64_t now = 1'000'000'000;
        float worstSettled = 0.0f;
        float worstOnset = 0.0f;
        float worstStep = 0.0f;
        float previous = 0.0f;
        for (int frame = 0; frame < 900; ++frame) {
            const float seconds = (float)frame / 60.0f;
            const float truth = rate * seconds;
            const float measured = std::floor(truth / kLattice) * kLattice;
            tracker.Update(measured, now);
            now += kFrameNs;
            const float error = std::fabs(tracker.degrees - (truth - kLattice * 0.5f));
            if (seconds >= 4.0f) {
                worstSettled = std::max(worstSettled, error);
                worstStep = std::max(worstStep, std::fabs(tracker.degrees - previous - rate / 60.0f));
            }
            worstOnset = std::max(worstOnset, error);
            previous = tracker.degrees;
        }
        char label[128];
        std::snprintf(label, sizeof(label), "%+.0f deg/s drift: settled after 4 s, error to the lattice's middle under 0.1", rate);
        Check(worstSettled < 0.1f, label, worstSettled);
        std::snprintf(label, sizeof(label), "%+.0f deg/s drift: from the entry, the error never passes the jump gate", rate);
        Check(worstOnset < kRelationJumpDegrees, label, worstOnset);
        std::snprintf(label, sizeof(label), "%+.0f deg/s drift: the settled output moves smoothly (frame step off the drift)", rate);
        Check(worstStep < 0.03f, label, worstStep);
    }

    // a drift that starts after a still stretch: the lag is bounded by the gate, and gone after a few seconds
    {
        BackgroundRelationTracker tracker;
        uint64_t now = 1'000'000'000;
        float worstLag = 0.0f;
        float worstSettled = 0.0f;
        for (int frame = 0; frame < 900; ++frame) {
            const float seconds = (float)frame / 60.0f;
            const float truth = seconds < 5.0f ? 0.0f : 5.0f * (seconds - 5.0f);
            tracker.Update(std::floor(truth / kLattice) * kLattice, now);
            now += kFrameNs;
            const float error = std::fabs(tracker.degrees - (truth - kLattice * 0.5f));
            if (seconds >= 5.0f) {
                worstLag = std::max(worstLag, error);
            }
            if (seconds >= 8.0f) {
                worstSettled = std::max(worstSettled, error);
            }
        }
        Check(worstLag < kRelationJumpDegrees, "5 deg/s drift after a still stretch: the lag stays under the jump gate", worstLag);
        Check(worstSettled < 0.1f, "5 deg/s drift after a still stretch: 3 s later the lag is gone", worstSettled);
    }

    // a wrapped relation: the drift crosses +-180 and the output follows the short way
    {
        BackgroundRelationTracker tracker;
        uint64_t now = 1'000'000'000;
        float worst = 0.0f;
        for (int frame = 0; frame < 900; ++frame) {
            const float truth = NormalizeDegrees(178.0f + 5.0f * (float)frame / 60.0f);
            tracker.Update(NormalizeDegrees(std::floor(truth / kLattice) * kLattice), now);
            now += kFrameNs;
            if (frame >= 240) {
                worst = std::max(worst, std::fabs(NormalizeDegrees(tracker.degrees - (truth - kLattice * 0.5f))));
            }
        }
        Check(worst < 0.1f, "drift across +-180: the error stays under 0.1", worst);
    }

    // a new entry adopts the first sample at once, and the old value stays readable until then
    {
        BackgroundRelationTracker tracker;
        uint64_t now = 1'000'000'000;
        for (int frame = 0; frame < 120; ++frame) {
            tracker.Update(30.0f, now);
            now += kFrameNs;
        }
        tracker.adoptNext = true;
        Check(tracker.has && std::fabs(tracker.degrees - 30.0f) < 1.0e-4f, "entry: the previous relation is readable until the first sample", tracker.degrees);
        tracker.Update(30.3f, now);
        Check(std::fabs(tracker.degrees - 30.3f) < 1.0e-4f && !tracker.adoptNext, "entry: the first sample is adopted at once (a change under the jump gate)", tracker.degrees);
        Check(tracker.velocity == 0.0f, "entry: the velocity starts at zero", tracker.velocity);
    }

    // the very first sample, and a sample after a long gap (a held cutscene) are adopted
    {
        BackgroundRelationTracker tracker;
        Check(!tracker.has, "first sample: nothing is held before it", 0.0);
        tracker.Update(12.0f, 5'000'000'000);
        Check(tracker.has && std::fabs(tracker.degrees - 12.0f) < 1.0e-4f, "first sample: adopted", tracker.degrees);
        tracker.Update(12.3f, 5'000'000'000 + 2'000'000'000);
        Check(std::fabs(tracker.degrees - 12.3f) < 1.0e-4f, "a sample after a 2 s gap is adopted", tracker.degrees);
    }

    // a non-finite sample is ignored: the output stays finite and, afterwards, matches the run without the glitch
    {
        const float kBad[] = { std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity(), -std::numeric_limits<float>::infinity() };
        const char* kNames[] = { "NaN", "+inf", "-inf" };
        for (int kind = 0; kind < 3; ++kind) {
            BackgroundRelationTracker clean, glitched;
            uint64_t now = 1'000'000'000;
            bool finite = true;
            float worst = 0.0f;
            for (int frame = 0; frame < 600; ++frame) {
                const float measured = 20.0f + (frame % 7 < 3 ? 0.0f : kLattice);
                clean.Update(measured, now);
                glitched.Update(frame == 300 ? kBad[kind] : measured, now);
                now += kFrameNs;
                finite = finite && std::isfinite(glitched.degrees) && std::isfinite(glitched.velocity);
                if (frame >= 300) {
                    worst = std::max(worst, std::fabs(glitched.degrees - clean.degrees));
                }
            }
            char label[128];
            std::snprintf(label, sizeof(label), "a single %s sample mid-run: the output stays finite", kNames[kind]);
            Check(finite, label, glitched.degrees);
            std::snprintf(label, sizeof(label), "a single %s sample mid-run: the output matches the run without it afterwards", kNames[kind]);
            Check(worst < 0.1f, label, worst);
        }
    }

    // a NaN as the first sample after an entry is ignored and the next finite sample is adopted at once
    {
        BackgroundRelationTracker tracker;
        uint64_t now = 1'000'000'000;
        for (int frame = 0; frame < 120; ++frame) {
            tracker.Update(30.0f, now);
            now += kFrameNs;
        }
        tracker.adoptNext = true;
        tracker.Update(std::numeric_limits<float>::quiet_NaN(), now);
        now += kFrameNs;
        Check(std::fabs(tracker.degrees - 30.0f) < 1.0e-4f && tracker.adoptNext, "NaN as the first sample after an entry: ignored, the entry still waits", tracker.degrees);
        tracker.Update(40.0f, now);
        Check(std::fabs(tracker.degrees - 40.0f) < 1.0e-4f && !tracker.adoptNext && tracker.velocity == 0.0f, "NaN as the first sample after an entry: the next finite sample is adopted", tracker.degrees);
    }

    // a NaN before any sample leaves nothing held, and a state that is somehow non-finite takes the next finite sample
    {
        BackgroundRelationTracker tracker;
        tracker.Update(std::numeric_limits<float>::quiet_NaN(), 1'000'000'000);
        Check(!tracker.has, "NaN as the very first sample: nothing is held", 0.0);
        tracker.Update(12.0f, 1'000'000'000 + kFrameNs);
        Check(tracker.has && std::fabs(tracker.degrees - 12.0f) < 1.0e-4f, "NaN as the very first sample: the next finite sample is adopted", tracker.degrees);
        tracker.degrees = std::numeric_limits<float>::quiet_NaN();
        tracker.Update(13.0f, 1'000'000'000 + 2 * kFrameNs);
        Check(std::fabs(tracker.degrees - 13.0f) < 1.0e-4f && tracker.velocity == 0.0f, "a non-finite state: the next finite sample is adopted", tracker.degrees);
        tracker.velocity = std::numeric_limits<float>::infinity();
        tracker.Update(14.0f, 1'000'000'000 + 3 * kFrameNs);
        Check(std::fabs(tracker.degrees - 14.0f) < 1.0e-4f && tracker.velocity == 0.0f, "a non-finite velocity: the next finite sample is adopted", tracker.degrees);
    }

    std::printf("%s: %d checks, %d failed\n", s_failures == 0 ? "ALL PASS" : "FAILED", s_checks, s_failures);
    return s_failures == 0 ? 0 : 1;
}
