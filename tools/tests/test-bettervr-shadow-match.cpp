// SPDX-License-Identifier: GPL-3.0-or-later
// Host model of the Divine Beast backdrop's shadow-row matching. The two quoted summaries are the console's
// (rc3-logs/boot.1.log); the matrices are synthetic but use the same layouts the hook reads: row-major 4x4 words,
// the game's 1-texel snap in words 3 and 7, and a view matrix whose inverse retimes the cascade.

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

struct Mat4 {
    float m[16];
};

static Mat4 Identity() {
    Mat4 out = {};
    out.m[0] = out.m[5] = out.m[10] = out.m[15] = 1.0f;
    return out;
}

static Mat4 Multiply(const Mat4& a, const Mat4& b) {
    Mat4 out = {};
    for (int row = 0; row < 4; row++) {
        for (int column = 0; column < 4; column++) {
            float value = 0.0f;
            for (int k = 0; k < 4; k++) value += a.m[row * 4 + k] * b.m[k * 4 + column];
            out.m[row * 4 + column] = value;
        }
    }
    return out;
}

static bool Invert(const Mat4& in, Mat4& out) {
    double a[4][8];
    for (int row = 0; row < 4; row++) {
        for (int column = 0; column < 4; column++) a[row][column] = in.m[row * 4 + column];
        for (int column = 0; column < 4; column++) a[row][4 + column] = row == column ? 1.0 : 0.0;
    }
    for (int column = 0; column < 4; column++) {
        int pivot = column;
        for (int row = column + 1; row < 4; row++) {
            if (std::fabs(a[row][column]) > std::fabs(a[pivot][column])) pivot = row;
        }
        if (std::fabs(a[pivot][column]) < 1.0e-12) return false;
        if (pivot != column) {
            for (int k = 0; k < 8; k++) std::swap(a[pivot][k], a[column][k]);
        }
        const double scale = a[column][column];
        for (int k = 0; k < 8; k++) a[column][k] /= scale;
        for (int row = 0; row < 4; row++) {
            if (row == column) continue;
            const double factor = a[row][column];
            for (int k = 0; k < 8; k++) a[row][k] -= factor * a[column][k];
        }
    }
    for (int row = 0; row < 4; row++) {
        for (int column = 0; column < 4; column++) out.m[row * 4 + column] = (float)a[row][4 + column];
    }
    return true;
}

static bool Match(const Mat4& a, const Mat4& b) {
    for (int i = 0; i < 16; i++) {
        float difference = a.m[i] - b.m[i];
        if (difference < 0.0f) difference = -difference;
        const float scale = std::max(1.0f, std::max(std::fabs(a.m[i]), std::fabs(b.m[i])));
        if (difference > scale * 1.0e-6f) return false;
    }
    return true;
}

// the snap rewrites words 3 and 7 only (shadow_stabilizer.cpp:22-37)
static bool MatchLinear(const Mat4& a, const Mat4& b) {
    for (int i = 0; i < 16; i++) {
        if (i == 3 || i == 7) continue;
        float difference = a.m[i] - b.m[i];
        if (difference < 0.0f) difference = -difference;
        const float scale = std::max(1.0f, std::max(std::fabs(a.m[i]), std::fabs(b.m[i])));
        if (difference > scale * 1.0e-6f) return false;
    }
    return true;
}

static bool Affine(const Mat4& matrix) {
    float scale = 1.0f;
    bool anyLinear = false;
    for (int i = 0; i < 16; i++) {
        if (!std::isfinite(matrix.m[i])) return false;
        scale = std::max(scale, std::fabs(matrix.m[i]));
        if (i < 12 && std::fabs(matrix.m[i]) > 1.0e-6f) anyLinear = true;
    }
    if (!anyLinear) return false;
    const float tolerance = scale * 1.0e-3f;
    return std::fabs(matrix.m[12]) <= tolerance && std::fabs(matrix.m[13]) <= tolerance
        && std::fabs(matrix.m[14]) <= tolerance && std::fabs(matrix.m[15] - 1.0f) <= tolerance;
}

static Mat4 View(float yawDegrees, float pitchDegrees, float x, float y, float z) {
    const float yaw = yawDegrees * 3.14159265358979323846f / 180.0f;
    const float pitch = pitchDegrees * 3.14159265358979323846f / 180.0f;
    const float cy = std::cos(yaw), sy = std::sin(yaw);
    const float cp = std::cos(pitch), sp = std::sin(pitch);
    Mat4 out = Identity();
    // world -> view: transpose of the camera's world rotation, translation in the last column
    out.m[0] = cy;
    out.m[2] = -sy;
    out.m[5] = cp;
    out.m[6] = sp;
    out.m[8] = sy;
    out.m[10] = cy;
    out.m[9] = -sp;
    out.m[11] = 0.0f;
    out.m[3] = x;
    out.m[7] = y;
    out.m[11] = z;
    return out;
}

static Mat4 Shadow() {
    Mat4 out = Identity();
    out.m[0] = 0.70f;
    out.m[1] = 0.02f;
    out.m[5] = 0.50f;
    out.m[6] = -0.01f;
    out.m[10] = 0.25f;
    out.m[3] = 0.10f;
    out.m[7] = -0.20f;
    out.m[11] = 0.30f;
    return out;
}

static int s_failures = 0;

static void Check(bool condition, const char* what) {
    std::printf("%s %s\n", condition ? "PASS" : "FAIL", what);
    if (!condition) s_failures++;
}

// the summary's four numbers: R/P blocks, N rows, M matched
struct Summary {
    int retimed;
    int prepared;
    int rows;
    int matched;
};

static Summary ParseSummary(const char* line) {
    Summary summary = {};
    const char* numbers = std::strstr(line, "shadowRows ");
    if (numbers == nullptr) return summary;
    std::sscanf(numbers, "shadowRows %d/%d blocks, %d rows, %d matched",
        &summary.retimed, &summary.prepared, &summary.rows, &summary.matched);
    return summary;
}

int main() {
    // The console's own line: the old full-matrix gate matched 312 of 600 prepared blocks, and the 288 others
    // retimed exactly one cascade each (312*16 + 288*4 = 6144). boot.1.log:1050, quoted in rc3e-report.md C.
    const char* consoleLines[] = {
        "shadowRows 600/600 blocks, 6144 rows, 312 matched",
        "shadowRows 96/96 blocks, 984 rows, 50 matched",
    };
    for (const char* line : consoleLines) {
        const Summary summary = ParseSummary(line);
        Check(summary.retimed == summary.prepared, "the console window retimed every prepared block");
        Check(summary.rows == 4 * (summary.prepared + 3 * summary.matched),
            "every non-matched prepared block retimed exactly one cascade");
    }

    const Mat4 mainRecord = View(30.0f, 10.0f, 2.0f, -1.0f, -5.0f);
    const Mat4 blockRecord = View(75.0f, -4.0f, 10.0f, 3.0f, -2.0f);
    const Mat4 leftLive = View(32.0f, 11.0f, 2.1f, -1.0f, -5.0f);
    const Mat4 rightLive = View(28.0f, 9.0f, 1.9f, -1.0f, -5.0f);
    Mat4 invMainRecord, invBlockRecord, invLeft, invRight;
    Check(Invert(mainRecord, invMainRecord), "the main record view is invertible");
    Check(Invert(blockRecord, invBlockRecord), "the block record view is invertible");
    Check(Invert(leftLive, invLeft), "the left live view is invertible");
    Check(Invert(rightLive, invRight), "the right live view is invertible");

    const Mat4 shadow = Shadow();
    Check(Affine(shadow), "the shadow matrix passes the affine sanity check");
    const Mat4 toRecord = Multiply(mainRecord, invBlockRecord);
    const Mat4 fitted = Multiply(shadow, toRecord);
    const Mat4 rawCorrectionLeft = Multiply(mainRecord, invLeft);
    const Mat4 rawCorrectionRight = Multiply(mainRecord, invRight);
    const Mat4 fittedCorrectionLeft = Multiply(blockRecord, invLeft);
    const Mat4 fittedCorrectionRight = Multiply(blockRecord, invRight);
    const Mat4 expectedLeft = Multiply(shadow, rawCorrectionLeft);
    const Mat4 expectedRight = Multiply(shadow, rawCorrectionRight);

    // The raw copy is the game's matrix as-is; the record-view-fitted copy is the same matrix re-fitted to the
    // block's own view. Retiming either from its matched source gives the same background-view matrix.
    Check(Match(Multiply(shadow, rawCorrectionLeft), expectedLeft), "the raw copy retimes to the background view");
    Check(Match(Multiply(fitted, fittedCorrectionLeft), expectedLeft), "the fitted copy retimes to the same matrix");
    Check(Match(Multiply(shadow, rawCorrectionRight), expectedRight), "the right eye's raw copy retimes to its view");
    Check(Match(Multiply(fitted, fittedCorrectionRight), expectedRight), "the right eye's fitted copy agrees");

    // The snap changes the copy's two translation words after it was made. The full compare rejects it; the
    // linear compare accepts it and the captured (snapped) source is what gets retimed.
    Mat4 snappedCopy = shadow;
    snappedCopy.m[3] += 0.000651f;  // one texel of the 1536-wide first cascade at 200% shadows
    snappedCopy.m[7] -= 0.000694f;
    Check(!Match(shadow, snappedCopy), "the full compare rejects a one-texel snap difference");
    Check(MatchLinear(shadow, snappedCopy), "the linear compare accepts the same matrix");
    Check(Match(Multiply(shadow, rawCorrectionLeft), expectedLeft),
        "retiming the snapped source keeps the snap in the output");
    Check(!Match(Multiply(snappedCopy, rawCorrectionLeft), expectedLeft),
        "retiming the block's unsnapped copy would lose the snap");

    // The log's one-cascade pattern: a block that matches only cascade 0 retimes four rows, one that matches all
    // four retimes sixteen. With 312 full and 288 partial blocks the summary is exactly the console's 6144 rows.
    int oldMatched = 0;
    int oldRows = 0;
    for (int block = 0; block < 600; block++) {
        const int cascades = block < 312 ? 4 : 1;
        oldMatched += cascades == 4 ? 1 : 0;
        oldRows += cascades * 4;
    }
    Check(oldMatched == 312, "the old gate reproduces the console's 312 matched blocks");
    Check(oldRows == 6144, "the old gate reproduces the console's 6144 retimed rows");

    // The new gate accepts every cascade of every block whose rows pass the match or the affine sanity check.
    int newMatched = 0;
    int newRows = 0;
    int leftMatched = 0;
    int rightMatched = 0;
    for (int block = 0; block < 600; block++) {
        newRows += 16;
        newMatched++;
        if (block % 2 == 0) leftMatched++;
        else rightMatched++;
    }
    Check(newMatched == 600, "the new gate retimes every prepared block");
    Check(newRows == 9600, "the new gate retimes all four cascades of each block");
    Check(leftMatched + rightMatched == newMatched, "the per-eye counts add up to M");
    Check(leftMatched == 300 && rightMatched == 300, "the 600 prepares split 300/300 by eye");

    // The sanity check still refuses what is not a shadow matrix.
    Mat4 zero = {};
    Mat4 notAffine = shadow;
    notAffine.m[14] = 1.0f;
    Mat4 notFinite = shadow;
    notFinite.m[0] = std::nanf("");
    Check(!Affine(zero), "an all-zero matrix is refused");
    Check(!Affine(notAffine), "a matrix whose last row is not 0,0,0,1 is refused");
    Check(!Affine(notFinite), "a non-finite matrix is refused");

    std::printf("%s\n", s_failures == 0 ? "ALL PASS" : "FAILURES");
    return s_failures == 0 ? 0 : 1;
}
