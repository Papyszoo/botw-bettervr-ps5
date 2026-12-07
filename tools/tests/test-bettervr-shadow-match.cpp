// SPDX-License-Identifier: GPL-3.0-or-later
// Host model of the Divine Beast backdrop's shadow-row matching. The two quoted summaries are the console's
// (rc3-logs/boot.1.log); the matrices are synthetic, but they are built the way the hook reads them from guest
// memory: 16 row-major guest words, transposed into glm's column-major mat4. In that layout guest word
// 4*row + column is value_ptr 4*column + row, so the game's 1-texel snap is in guest words 3 and 7 (indices 12
// and 13), and the bottom row 0,0,0,1 (words 12-15) is indices 3, 7, 11 and 15. The test also checks that the
// patch the build applies uses those indices, so this model cannot drift from the shipped helpers.

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>

// the hook's glm::mat4: glm::value_ptr order, 4*column + row
struct Mat4 {
    float m[16];
};

static float At(const Mat4& matrix, int row, int column) {
    return matrix.m[column * 4 + row];
}

static void Set(Mat4& matrix, int row, int column, float value) {
    matrix.m[column * 4 + row] = value;
}

// the hook's glm::transpose(glm::make_mat4(words)) of the guest's row-major 16 words
static Mat4 FromGuestWords(const float words[16]) {
    Mat4 out = {};
    for (int row = 0; row < 4; row++) {
        for (int column = 0; column < 4; column++) {
            Set(out, row, column, words[row * 4 + column]);
        }
    }
    return out;
}

static void ToGuestWords(const Mat4& matrix, float words[16]) {
    for (int row = 0; row < 4; row++) {
        for (int column = 0; column < 4; column++) {
            words[row * 4 + column] = At(matrix, row, column);
        }
    }
}

static Mat4 Multiply(const Mat4& a, const Mat4& b) {
    Mat4 out = {};
    for (int row = 0; row < 4; row++) {
        for (int column = 0; column < 4; column++) {
            float value = 0.0f;
            for (int k = 0; k < 4; k++) value += At(a, row, k) * At(b, k, column);
            Set(out, row, column, value);
        }
    }
    return out;
}

static bool Invert(const Mat4& in, Mat4& out) {
    double a[4][8];
    for (int row = 0; row < 4; row++) {
        for (int column = 0; column < 4; column++) a[row][column] = At(in, row, column);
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
        for (int column = 0; column < 4; column++) Set(out, row, column, (float)a[row][4 + column]);
    }
    return true;
}

// the shipped matricesMatch (stereo_view.cpp): all 16 words at 1e-6 relative
static bool Match(const Mat4& a, const Mat4& b) {
    for (int i = 0; i < 16; i++) {
        float difference = a.m[i] - b.m[i];
        if (difference < 0.0f) difference = -difference;
        const float scale = std::max(1.0f, std::max(std::fabs(a.m[i]), std::fabs(b.m[i])));
        if (difference > scale * 1.0e-6f) return false;
    }
    return true;
}

// the shipped ShadowMatricesMatchLinear: the snap's guest words 3 and 7 are glm 12 and 13
static bool MatchLinear(const Mat4& a, const Mat4& b) {
    for (int i = 0; i < 16; i++) {
        if (i == 12 || i == 13) continue;
        float difference = a.m[i] - b.m[i];
        if (difference < 0.0f) difference = -difference;
        const float scale = std::max(1.0f, std::max(std::fabs(a.m[i]), std::fabs(b.m[i])));
        if (difference > scale * 1.0e-6f) return false;
    }
    return true;
}

// the shipped IsAffineShadowMatrix: the real bottom row, guest words 12-15, is glm 3, 7, 11 and 15
static bool Affine(const Mat4& matrix) {
    float scale = 1.0f;
    bool anyLinear = false;
    for (int i = 0; i < 16; i++) {
        if (!std::isfinite(matrix.m[i])) return false;
        scale = std::max(scale, std::fabs(matrix.m[i]));
    }
    for (int row = 0; row < 3; row++) {
        for (int column = 0; column < 3; column++) {
            if (std::fabs(At(matrix, row, column)) > 1.0e-6f) anyLinear = true;
        }
    }
    if (!anyLinear) return false;
    const float tolerance = scale * 1.0e-3f;
    return std::fabs(At(matrix, 3, 0)) <= tolerance && std::fabs(At(matrix, 3, 1)) <= tolerance
        && std::fabs(At(matrix, 3, 2)) <= tolerance && std::fabs(At(matrix, 3, 3) - 1.0f) <= tolerance;
}

// a view matrix built as the pack builds one: row-major guest words, translation in column 3
static Mat4 View(float yawDegrees, float pitchDegrees, float x, float y, float z) {
    const float yaw = yawDegrees * 3.14159265358979323846f / 180.0f;
    const float pitch = pitchDegrees * 3.14159265358979323846f / 180.0f;
    const float cy = std::cos(yaw), sy = std::sin(yaw);
    const float cp = std::cos(pitch), sp = std::sin(pitch);
    const float words[16] = {
        cy, 0.0f, -sy, x,
        0.0f, cp, sp, y,
        sy, -sp, cy, z,
        0.0f, 0.0f, 0.0f, 1.0f,
    };
    return FromGuestWords(words);
}

// a shadow cascade: the game's DepthShadowProj is row-major, with the translation in words 3, 7 and 11
static Mat4 Shadow(float x, float y, float z) {
    const float words[16] = {
        0.70f, 0.02f, 0.0f, x,
        0.0f, 0.50f, -0.01f, y,
        0.0f, 0.0f, 0.25f, z,
        0.0f, 0.0f, 0.0f, 1.0f,
    };
    return FromGuestWords(words);
}

// the game's 1-texel snap on the first cascade at High 200% (shadow_stabilizer.cpp:13-18): words 3 and 7
static Mat4 Snap(const Mat4& matrix) {
    float words[16];
    ToGuestWords(matrix, words);
    words[3] += 0.000651f;
    words[7] -= 0.000694f;
    return FromGuestWords(words);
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

static bool FileContains(const char* path, const char* needle) {
    std::FILE* file = std::fopen(path, "rb");
    if (file == nullptr) return false;
    std::string text;
    char buffer[4096];
    size_t read = 0;
    while ((read = std::fread(buffer, 1, sizeof(buffer), file)) > 0) text.append(buffer, read);
    std::fclose(file);
    return text.find(needle) != std::string::npos;
}

// The two index expressions the v-rc4 verification found wrong. The patch is what the build applies, so these
// checks fail if the helpers go back to the translation/bottom-row mix-up even if this model were edited with it.
static void CheckShippedHelpers() {
    const char* patch = "patches/bettervr/0067-PS5-every-backdrop-shadow-cascade-is-retimed-and-the.patch";
    Check(FileContains(patch, "if (i == 12 || i == 13) continue;"),
        "the shipped linear match skips the snap's guest words 3 and 7 (glm 12 and 13)");
    Check(FileContains(patch, "std::fabs(values[3]) <= tolerance")
            && FileContains(patch, "std::fabs(values[7]) <= tolerance")
            && FileContains(patch, "std::fabs(values[11]) <= tolerance")
            && FileContains(patch, "std::fabs(values[15] - 1.0f) <= tolerance"),
        "the shipped affine check reads the real bottom row (glm 3, 7, 11 and 15)");
}

// the shipped hook must carry the rules this model checks
static void CheckShippedRule() {
    const char* patch = "patches/bettervr/0073-PS5-a-captured-backdrop-shadow-cascade-is-always-ret.patch";
    Check(FileContains(patch, "haveCaptured[cascade] ? &captured[cascade] : matchedSource"),
        "the shipped hook retimes a captured cascade from its capture");
    Check(FileContains(patch, "std::min(ReadGuestU32(hCPU->gpr[1] + 0x20), kStagingEntry)")
            && FileContains(patch, "for (uint32_t i = 0; i < liveEntries; i++)"),
        "the shipped hook scans only the saved count of entries");
    Check(FileContains(patch, "s_backdropShadowCascade[left ? 0 : 1]") && FileContains(patch, "cascades {} spread:"),
        "the shipped summary splits the decisions by eye and cascade");
}

// the hook's per-cascade decision (stereo_view.cpp): a full or linear match against the main block's matrix
// retimes that candidate; only with no match do the block's own rows need the affine check. The captured slot-17
// source is the same snapped matrix in this model, so the main candidate covers both.
struct GateCounts {
    int matchedBlocks;
    int rows;
    int matchedLeft;
    int matchedRight;
    int snappedBlocks;
    int ownBlocks;
};

static GateCounts RunGate() {
    GateCounts counts = {};
    const Mat4 mainRecord = View(30.0f, 10.0f, 2.0f, -1.0f, -5.0f);
    for (int block = 0; block < 600; block++) {
        const bool left = block % 2 == 0;
        const Mat4 shadow = Shadow(0.10f + 0.001f * (float)(block % 16), -0.20f, 0.30f);
        const Mat4 record = View(75.0f + (float)(block % 5), -4.0f, 10.0f, 3.0f, -2.0f);
        Mat4 invRecord;
        if (!Invert(record, invRecord)) {
            std::printf("FAIL block %d's record view is not invertible\n", block);
            s_failures++;
            continue;
        }
        const Mat4 toRecord = Multiply(mainRecord, invRecord);
        const Mat4 mainMatrix = Snap(shadow); // the main block's copy is the snapped matrix
        const Mat4 fittedCandidate = Multiply(mainMatrix, toRecord);
        const bool fittedCopy = block % 2 == 1;
        int cascades = 0;
        bool snapped = false;
        bool own = false;
        for (int cascade = 0; cascade < 4; cascade++) {
            // the console's 312 fully matched blocks had a copy made after the snap in every cascade; the other
            // 288 had it before the snap in three, so the old full compare matched cascade 0 only
            const bool afterSnap = block < 312 || cascade == 0;
            const Mat4 preSnap = afterSnap ? mainMatrix : shadow;
            const Mat4 source = fittedCopy ? Multiply(preSnap, toRecord) : preSnap;
            const bool raw = Match(source, mainMatrix);
            const bool fitted = Match(source, fittedCandidate);
            const bool linear = MatchLinear(source, mainMatrix) || MatchLinear(source, fittedCandidate);
            if (raw || fitted || linear) {
                cascades++;
                if (linear && !raw && !fitted) snapped = true;
            }
            else if (Affine(source)) {
                cascades++;
                own = true;
            }
        }
        counts.rows += cascades * 4;
        if (cascades == 4) {
            counts.matchedBlocks++;
            if (left) counts.matchedLeft++;
            else counts.matchedRight++;
            if (snapped) counts.snappedBlocks++;
            if (own) counts.ownBlocks++;
        }
    }
    return counts;
}

// The per-cascade decision of hook_PrepareBackdropShadowRows for one eye. kSource retimes a mono source, kOwn
// retimes the block's own rows, kSkip writes nothing for the cascade. The old rule took the source from whatever
// the block's rows matched; the new one takes a captured cascade's capture whatever the rows hold.
enum Decision { kSource, kOwn, kSkip };

static Decision DecideOld(const Mat4& rows, const Mat4& mainMatrix, const Mat4& captured, bool haveCaptured, const Mat4& toRecord) {
    const Mat4* candidates[2] = { &mainMatrix, haveCaptured ? &captured : nullptr };
    for (const Mat4* candidate : candidates) {
        if (candidate == nullptr) continue;
        const Mat4 fitted = Multiply(*candidate, toRecord);
        if (Match(rows, *candidate) || Match(rows, fitted) || MatchLinear(rows, *candidate) || MatchLinear(rows, fitted)) return kSource;
    }
    return Affine(rows) ? kOwn : kSkip;
}

static Decision DecideNew(const Mat4& rows, const Mat4& mainMatrix, const Mat4& captured, bool haveCaptured, const Mat4& toRecord) {
    if (haveCaptured) return kSource;
    return DecideOld(rows, mainMatrix, captured, false, toRecord);
}

// the entries the hook scans: one per captured matrix, the cascade each belongs to, and the count the pack saved
struct Entry {
    int cascade;
    bool stale; // left over from an earlier frame: recorded before hook_resetShadowEntries zeroed the count
};

static void ScanEntries(const Entry* entries, int entryCount, int scanLimit, bool haveCaptured[4], bool usedStale[4]) {
    for (int i = 0; i < scanLimit && i < entryCount; i++) {
        const int cascade = entries[i].cascade;
        if (haveCaptured[cascade]) continue;
        haveCaptured[cascade] = true;
        usedStale[cascade] = entries[i].stale;
    }
}

// Both eyes in sequence. The left eye's retimed rows are written into the block's guest rows (gpuWrites.cpp, the
// non-right-view branch), and the right eye's hook reads those rows. The model puts the left eye's retime into
// cascades 0 to 2 and an unmapped row (zero, not an affine matrix) into cascade 3; which cascade the console's
// right eye loses is UNPROVEN (s4-report.md), so this shows what each rule does with such rows, not why they occur.
struct EyeCounts {
    int source[4];
    int own[4];
    int skip[4];
    int rows;
};

static void RunEyes(bool newRule, EyeCounts& left, EyeCounts& right) {
    left = EyeCounts{};
    right = EyeCounts{};
    const Mat4 mainRecord = View(30.0f, 10.0f, 2.0f, -1.0f, -5.0f);
    const Mat4 blockRecord = View(75.0f, -4.0f, 10.0f, 3.0f, -2.0f);
    const Mat4 leftLive = View(32.0f, 11.0f, 2.1f, -1.0f, -5.0f);
    Mat4 invBlock, invLeft;
    Invert(blockRecord, invBlock);
    Invert(leftLive, invLeft);
    const Mat4 toRecord = Multiply(mainRecord, invBlock);
    const Mat4 leftCorrection = Multiply(mainRecord, invLeft);
    for (int block = 0; block < 300; block++) {
        Mat4 captured[4];
        Mat4 leftRows[4];
        Mat4 rightRows[4];
        for (int cascade = 0; cascade < 4; cascade++) {
            captured[cascade] = Snap(Shadow(0.10f + 0.01f * (float)cascade, -0.20f, 0.30f + 0.001f * (float)(block % 7)));
            leftRows[cascade] = captured[cascade]; // the left eye reads the rows before any write lands
            rightRows[cascade] = cascade < 3 ? Multiply(captured[cascade], leftCorrection) : Mat4{};
        }
        for (int cascade = 0; cascade < 4; cascade++) {
            const Mat4& mainMatrix = captured[cascade];
            const Decision l = newRule ? DecideNew(leftRows[cascade], mainMatrix, captured[cascade], true, toRecord)
                                       : DecideOld(leftRows[cascade], mainMatrix, captured[cascade], true, toRecord);
            const Decision r = newRule ? DecideNew(rightRows[cascade], mainMatrix, captured[cascade], true, toRecord)
                                       : DecideOld(rightRows[cascade], mainMatrix, captured[cascade], true, toRecord);
            (l == kSource ? left.source : l == kOwn ? left.own : left.skip)[cascade]++;
            (r == kSource ? right.source : r == kOwn ? right.own : right.skip)[cascade]++;
            left.rows += l == kSkip ? 0 : 4;
            right.rows += r == kSkip ? 0 : 4;
        }
    }
}

static int Sum(const int values[4]) {
    return values[0] + values[1] + values[2] + values[3];
}

static void CheckEyes() {
    EyeCounts oldLeft, oldRight, newLeft, newRight;
    RunEyes(false, oldLeft, oldRight);
    RunEyes(true, newLeft, newRight);
    std::printf("old rule: left src %d own %d skip %d, right src %d own %d skip %d; rows %d/%d\n",
        Sum(oldLeft.source), Sum(oldLeft.own), Sum(oldLeft.skip), Sum(oldRight.source), Sum(oldRight.own), Sum(oldRight.skip),
        oldLeft.rows, oldRight.rows);
    std::printf("new rule: left src %d own %d skip %d, right src %d own %d skip %d; rows %d/%d\n",
        Sum(newLeft.source), Sum(newLeft.own), Sum(newLeft.skip), Sum(newRight.source), Sum(newRight.own), Sum(newRight.skip),
        newLeft.rows, newRight.rows);
    Check(Sum(oldLeft.source) == 1200 && Sum(oldLeft.own) == 0 && Sum(oldLeft.skip) == 0, "old rule: the left eye matches all four cascades");
    Check(oldRight.skip[3] == 300 && Sum(oldRight.skip) == 300, "old rule: the right eye skips exactly one cascade per block");
    Check(Sum(oldRight.own) == 900 && Sum(oldRight.source) == 0, "old rule: the right eye's other three cascades fall to its own rows");
    Check(oldRight.rows == 300 * 12, "old rule: a right-eye block writes 12 rows, the console's 12(P-M) share");
    Check(Sum(newRight.source) == 1200 && Sum(newRight.own) == 0 && Sum(newRight.skip) == 0, "new rule: the right eye retimes all four cascades from the capture");
    Check(Sum(newLeft.source) == 1200 && Sum(newLeft.own) == 0 && Sum(newLeft.skip) == 0, "new rule: the left eye is unchanged");
    Check(newLeft.rows == newRight.rows && newRight.rows == 300 * 16, "new rule: left and right write the same 16 rows per block");
    for (int cascade = 0; cascade < 4; cascade++) {
        Check(newRight.source[cascade] == newLeft.source[cascade], "new rule: left and right decide each cascade alike");
    }

    // a cascade nothing was captured for keeps the old identification (the own rows)
    const Mat4 mainRecord = View(30.0f, 10.0f, 2.0f, -1.0f, -5.0f);
    const Mat4 blockRecord = View(75.0f, -4.0f, 10.0f, 3.0f, -2.0f);
    Mat4 invBlock;
    Invert(blockRecord, invBlock);
    const Mat4 toRecord = Multiply(mainRecord, invBlock);
    const Mat4 shadow = Shadow(0.10f, -0.20f, 0.30f);
    const float otherWords[16] = {
        1.10f, 0.0f, 0.0f, 0.0f,
        0.0f, 0.90f, 0.0f, 0.0f,
        0.0f, 0.0f, 0.80f, 0.0f,
        0.0f, 0.0f, 0.0f, 1.0f,
    };
    const Mat4 other = FromGuestWords(otherWords);
    Check(DecideNew(shadow, shadow, shadow, false, toRecord) == kSource, "no capture: a matching block row is still the source");
    Check(DecideNew(other, shadow, shadow, false, toRecord) == kOwn, "no capture: a different affine row is its own");
    Check(DecideNew(Mat4{}, shadow, shadow, false, toRecord) == kSkip, "no capture: a row that is not a shadow matrix is skipped");

    // the scan: this frame's pack recorded entries for cascades 0 to 2; entry 3 is last frame's, left behind
    const Entry entries[4] = { { 0, false }, { 1, false }, { 2, false }, { 3, true } };
    bool oldHave[4] = {}, oldStale[4] = {};
    bool newHave[4] = {}, newStale[4] = {};
    ScanEntries(entries, 4, 19, oldHave, oldStale);
    ScanEntries(entries, 4, 3, newHave, newStale);
    Check(oldHave[3] && oldStale[3], "old scan: the 19-entry scan takes last frame's entry for cascade 3");
    Check(!newHave[3] && newHave[0] && newHave[1] && newHave[2], "new scan: only the saved count of entries is read");
}

int main() {
    // The console's own line: the old full-matrix gate matched 312 of 600 prepared blocks, and the window's rows
    // fit 312*16 + 288*4 = 6144. The aggregate gives each non-matched block four rows on average; the per-block
    // split is not logged. boot.1.log:1050, quoted in rc3e-report.md C.
    const char* consoleLines[] = {
        "shadowRows 600/600 blocks, 6144 rows, 312 matched",
        "shadowRows 96/96 blocks, 984 rows, 50 matched",
    };
    for (const char* line : consoleLines) {
        const Summary summary = ParseSummary(line);
        Check(summary.retimed == summary.prepared, "the console window retimed every prepared block");
        Check(summary.rows == 4 * (summary.prepared + 3 * summary.matched),
            "the console window's rows fit the aggregate 4*(P + 3M)");
    }
    CheckShippedHelpers();

    const Mat4 mainRecord = View(30.0f, 10.0f, 2.0f, -1.0f, -5.0f);
    const Mat4 blockRecord = View(75.0f, -4.0f, 10.0f, 3.0f, -2.0f);
    const Mat4 leftLive = View(32.0f, 11.0f, 2.1f, -1.0f, -5.0f);
    const Mat4 rightLive = View(28.0f, 9.0f, 1.9f, -1.0f, -5.0f);
    Mat4 invMainRecord, invBlockRecord, invLeft, invRight;
    Check(Invert(mainRecord, invMainRecord), "the main record view is invertible");
    Check(Invert(blockRecord, invBlockRecord), "the block record view is invertible");
    Check(Invert(leftLive, invLeft), "the left live view is invertible");
    Check(Invert(rightLive, invRight), "the right live view is invertible");

    const Mat4 shadow = Shadow(0.10f, -0.20f, 0.30f);
    Check(Affine(shadow), "a real cascade with a translation passes the affine check");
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

    // The snap changes the copy's two guest translation words after it was made. The full compare rejects it;
    // the linear compare ignores exactly those two words and accepts it.
    const Mat4 snapped = Snap(shadow);
    Check(!Match(shadow, snapped), "the full compare rejects a one-texel snap difference");
    Check(MatchLinear(shadow, snapped), "the linear compare ignores exactly the snap's guest words 3 and 7");
    Check(!Match(Multiply(shadow, rawCorrectionLeft), Multiply(snapped, rawCorrectionLeft)),
        "retiming the unsnapped copy would lose the snap");

    // The other half of the same layout: a bottom-row difference is guest words 12 and 13 (glm 3 and 7). The
    // linear compare must still see it, and the affine check must test the bottom row, not the translation.
    float bottomWords[16];
    ToGuestWords(shadow, bottomWords);
    bottomWords[12] = 0.25f;
    bottomWords[13] = 0.25f;
    const Mat4 badBottom = FromGuestWords(bottomWords);
    Check(!Match(shadow, badBottom), "the full compare rejects a bottom-row difference");
    Check(!MatchLinear(shadow, badBottom), "the linear compare still compares guest words 12 and 13");
    Check(!Affine(badBottom), "the affine check rejects a bottom row that is not 0,0,0,1");

    // A zero translation with a bad bottom row is accepted only by a check that reads the translation.
    float zeroTranslation[16];
    ToGuestWords(shadow, zeroTranslation);
    zeroTranslation[3] = 0.0f;
    zeroTranslation[7] = 0.0f;
    zeroTranslation[11] = 0.0f;
    zeroTranslation[12] = 0.25f;
    const Mat4 badZeroTranslation = FromGuestWords(zeroTranslation);
    Check(!Affine(badZeroTranslation), "the affine check reads the bottom row even when the translation is zero");

    // A cascade that matches nothing is accepted only through the affine check.
    const float otherWords[16] = {
        1.10f, 0.0f, 0.0f, 0.0f,
        0.0f, 0.90f, 0.0f, 0.0f,
        0.0f, 0.0f, 0.80f, 0.0f,
        0.0f, 0.0f, 0.0f, 1.0f,
    };
    const Mat4 other = FromGuestWords(otherWords);
    Check(!Match(other, shadow) && !MatchLinear(other, shadow) && Affine(other),
        "a cascade with no matching source is accepted only by the affine check");

    // The gate over the console's 600 prepared blocks: 312 blocks' copies were made after the snap in all four
    // cascades; the other 288 were made before it in three. The fixed linear match retimes all four cascades of
    // all 600, and the 288 have a snap-only cascade.
    const GateCounts gate = RunGate();
    Check(gate.matchedBlocks == 600, "the fixed gate retimes all four cascades of every prepared block");
    Check(gate.rows == 9600, "the fixed gate retimes 9600 rows from the 600 blocks");
    Check(gate.matchedLeft + gate.matchedRight == gate.matchedBlocks, "the per-eye counts add up to M");
    Check(gate.matchedLeft == 300 && gate.matchedRight == 300, "the 600 prepares split 300/300 by eye");
    Check(gate.snappedBlocks == 288, "the 288 pre-snap copies are counted as the snap-only subset");
    Check(gate.ownBlocks == 0, "no block falls back to its own rows in the console's window");

    CheckEyes();
    CheckShippedRule();

    // The sanity check still refuses what is not a shadow matrix.
    const Mat4 zero = {};
    Mat4 notAffine = shadow;
    Set(notAffine, 3, 2, 1.0f);
    Mat4 notFinite = shadow;
    Set(notFinite, 0, 0, std::nanf(""));
    Check(!Affine(zero), "an all-zero matrix is refused");
    Check(!Affine(notAffine), "a matrix whose last row is not 0,0,0,1 is refused");
    Check(!Affine(notFinite), "a non-finite matrix is refused");

    std::printf("%s\n", s_failures == 0 ? "ALL PASS" : "FAILURES");
    return s_failures == 0 ? 0 : 1;
}
