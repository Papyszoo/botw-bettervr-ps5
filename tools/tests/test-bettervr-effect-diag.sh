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
