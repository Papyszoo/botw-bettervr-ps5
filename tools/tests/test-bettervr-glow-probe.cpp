// SPDX-License-Identifier: GPL-3.0-or-later
// Host test of the glow probe (the block between "BEGIN glow probe" and "END glow probe" in the BetterVR patch's
// stereo_view.cpp): which light the window keeps as the worst, the smallest |view z| and the spot lights it adds up, the exact
// text of the line and its length against the log's 512 character buffer.

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>

#include "glow_probe.inc"

static int s_failures = 0;

static void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) s_failures++;
}

static GlowProbeSample Sample(uint32_t index, float mismatch, float minAbsM2, uint32_t spot) {
    GlowProbeSample sample;
    sample.index = index;
    sample.captured = 7;
    sample.seen = 7;
    sample.spotSkipped = spot;
    sample.m2 = -8.4012f;
    sample.v2 = -8.401f;
    sample.mismatch = mismatch;
    sample.rayX = 0.123f;
    sample.mono60 = 0.1234f;
    sample.mono64 = -0.2345f;
    sample.minAbsM2 = minAbsM2;
    return sample;
}

int main() {
    {
        GlowProbeWindow window;
        Check(window.Take("Off").empty(), "a window without a frame has no line");
    }
    {
        GlowProbeWindow window;
        window.Add(Sample(2, 0.5f, 3.0f, 1));
        window.Add(Sample(5, 2.5f, 0.4310f, 2));
        window.Add(Sample(1, 1.0f, 9.0f, 3));
        const std::string line = window.Take("Skip Light Row 6");
        const char* want = "[glow] probe: Skip Light Row 6, 3 frames, worst light 5 of 7 (seen 7) m2 -8.4012 v2 -8.4010 mismatch 2.5000 "
                           "mono60 0.1234 mono64 -0.2345 rayX 0.1230, min |m2| 0.4310, spot drift skipped 6";
        Check(line == want, "the worst light is the one with the largest mismatch, the smallest |m2| and the spot total are the window's");
        if (line != want) std::printf("  got:  %s\n  want: %s\n", line.c_str(), want);
        Check(line.size() <= 200, "the line is at most 200 characters");
        std::printf("  length %zu\n", line.size());
        Check(window.Take("Off").empty(), "taking the line starts a new window");
    }
    {
        GlowProbeWindow window;
        window.Add(Sample(2, 0.5f, 3.0f, 0));
        window.Add(Sample(4, 0.5f, 2.0f, 0));
        Check(window.Take("Off").find("worst light 2 of 7") != std::string::npos, "equal mismatch keeps the first light");
    }
    {
        GlowProbeWindow window;
        window.Add(Sample(0xFFFFFFFF, 0.0f, 1.0e30f, 4));
        window.Add(Sample(0xFFFFFFFF, 0.0f, 1.5f, 1));
        const std::string line = window.Take("Light Row 6 Per Eye");
        const char* want = "[glow] probe: Light Row 6 Per Eye, 2 frames, worst light none, min |m2| 1.5000, spot drift skipped 5";
        Check(line == want, "frames without a qualifying light still report the smallest |m2| and the spot lights");
        if (line != want) std::printf("  got:  %s\n  want: %s\n", line.c_str(), want);
    }
    {
        GlowProbeWindow window;
        window.Add(Sample(0xFFFFFFFF, 0.0f, 1.0e30f, 0));
        Check(window.Take("Off").find("min |m2| 0.0000") != std::string::npos, "a window with no light's z prints 0, not the empty marker");
    }
    {
        GlowProbeWindow window;
        GlowProbeSample big = Sample(159, 123456.7f, 0.0012f, 99999);
        big.captured = 160;
        big.seen = 140;
        big.m2 = -12345.6789f;
        big.v2 = -12345.6789f;
        big.mono60 = -123.4567f;
        big.mono64 = -123.4567f;
        big.rayX = -123.4567f;
        window.Add(big);
        const std::string line = window.Take("Skip Particle Rewrite");
        std::printf("  length %zu\n", line.size());
        Check(line.size() < 320, "even large numbers fit the block's text buffer");
    }

    std::printf("%s\n", s_failures == 0 ? "ALL PASS" : "FAILURES");
    return s_failures == 0 ? 0 : 1;
}
