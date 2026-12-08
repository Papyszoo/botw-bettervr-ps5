#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Builds and runs the host test of the effect diagnostics. The block under test is the one the BetterVR patch adds to
# stereo_view.cpp, extracted here between its BEGIN/END marker comments, so the test cannot drift from what the build
# applies; the script also checks that the patch carries the pack's and the host's calls the block's windows are fed by.
set -euo pipefail
root=$(cd "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
patch=$(grep -l '^+// BEGIN effect diagnostics' "$root"/patches/bettervr/*.patch | tail -n 1)
[[ -n $patch ]] || { echo "no patch carries the effect diagnostics block" >&2; exit 1; }
sed -n '/^+\/\/ BEGIN effect diagnostics/,/^+\/\/ END effect diagnostics/p' "$patch" | sed 's/^+//' >"$work/effect_diag.inc"
[[ $(wc -l <"$work/effect_diag.inc") -gt 40 ]] || { echo "the extracted effect diagnostics block is empty" >&2; exit 1; }
for line in \
    '^+extern "C" void _IMPORT_COREINIT_hook_NoteEffectFrame(uint32 kind, uint32 eye, uint32 seen, uint32 captured, uint32 rewritten, float low, float high);$' \
    '^+    noteEffectFrame(EFFECT_PARTICLE, eyeOffset, seen, count, rewritten, lowSq, highSq);$' \
    '^+    noteEffectFrame(EFFECT_CLOUD, eyeOffset, s_cloudLayerCount, rewritten, rewritten, monoTranslationSq, monoTranslationSq);$' \
    '^+    noteEffectFrame(EFFECT_POINT_LIGHT, eyeOffset, stats.pointSeen, stats.pointCaptured, stats.pointRewritten, 0.0f, stats.pointMismatch);$' \
    '^+        noteEffectFrame(EFFECT_CAPSULE_LIGHT, eyeOffset, stats.capsuleSeen, stats.capsuleCaptured, stats.capsuleRewritten, 0.0f, stats.capsuleMismatch);$' \
    '^+static void hook_NoteEffectFrame(PPCInterpreter_t\* hCPU) {$' \
    '^+    CemuHost::RegisterHook("hook_NoteEffectFrame", &hook_NoteEffectFrame);$'; do
    grep -q "$line" "$patch" || { echo "the patch lacks: $line" >&2; exit 1; }
done
# the light cap's hook and its [effects] suffix come with a later patch (outside the block under test)
for line in \
    '^+    CemuHost::RegisterHook("hook_NoteLightCap", &hook_NoteLightCap);$' \
    '^+    std::snprintf(text, sizeof(text), " lightCap %u pointLightsOverCap L %u R %u", BetterVR_PS5_LightCap(), over(0), over(1));$'; do
    grep -q "$line" "$root"/patches/bettervr/*.patch || { echo "no patch carries: $line" >&2; exit 1; }
done
"${CXX:-c++}" -std=c++20 -Wall -Wextra -Werror -pthread -I"$work" "$root/tools/tests/test-bettervr-effect-diag.cpp" -o "$work/test-effect-diag"
"$work/test-effect-diag"
# the glow probe's block (patch 0081) and the calls that feed it
glow_patch=$(grep -l '^+// BEGIN glow probe' "$root"/patches/bettervr/*.patch | tail -n 1)
[[ -n $glow_patch ]] || { echo "no patch carries the glow probe block" >&2; exit 1; }
sed -n '/^+\/\/ BEGIN glow probe/,/^+\/\/ END glow probe/p' "$glow_patch" | sed 's/^+//' >"$work/glow_probe.inc"
[[ $(wc -l <"$work/glow_probe.inc") -gt 30 ]] || { echo "the extracted glow probe block is empty" >&2; exit 1; }
for line in \
    '^+extern "C" void _IMPORT_COREINIT_hook_NoteGlowProbe(uint32 index, uint32 captured, uint32 seen, uint32 spotSkipped, float m2, float v2,$' \
    '^+    float mismatch, float rayX, float mono60, float mono64, float minAbsM2);$' \
    '^+extern "C" uint32 _IMPORT_COREINIT_hook_NoteGlowTest(void);$' \
    '^+    const std::string line = s_glowProbe.Take(BetterVR_PS5_GlowTestName());$' \
    '^+    CemuHost::RegisterHook("hook_NoteGlowTest", &hook_NoteGlowTest);$' \
    '^+    CemuHost::RegisterHook("hook_NoteGlowProbe", &hook_NoteGlowProbe);$' \
    '^+        _IMPORT_COREINIT_hook_NoteGlowProbe(stats.worstIndex, stats.pointCaptured, stats.pointSeen, s_spotDriftSkipped,$' \
    '^+    const bool skipBlocks = glowTest() == GLOW_TEST_SKIP_PARTICLES;$' \
    '^+            if (glow != GLOW_TEST_SKIP_LIGHT_ROW6) gpuWriteWordsLE(dst + 0x60, row6, 3);$'; do
    grep -q "$line" "$glow_patch" || { echo "the glow patch lacks: $line" >&2; exit 1; }
done
"${CXX:-c++}" -std=c++20 -Wall -Wextra -Werror -pthread -I"$work" "$root/tools/tests/test-bettervr-glow-probe.cpp" -o "$work/test-glow-probe"
"$work/test-glow-probe"
# the Beast Clouds hook (the pack's call and the host's registration), for the cloud layers' view inside a Divine Beast
for line in \
    '^+extern "C" uint32 _IMPORT_COREINIT_hook_NoteCloudView(float\* out, uint32 right, float mainTx, float mainTy, float mainTz, float monoTx, float monoTy, float monoTz);$' \
    '^+    if (cloudView == 2) eyeView = s_cloudBackdropView;$' \
    '^+        if (c->valid == 0 || c->uniformBlock == 0 || cloudView == 1) continue;$' \
    '^+    CemuHost::RegisterHook("hook_NoteCloudView", &hook_NoteCloudView);$' \
    '^+    const int answer = BetterVR_PS5_BeastCloudsAnswer(haveBackdropView);$'; do
    grep -q "$line" "$root"/patches/bettervr/*.patch || { echo "no patch carries: $line" >&2; exit 1; }
done
echo "PASS the Beast Clouds hook is in the patches"
