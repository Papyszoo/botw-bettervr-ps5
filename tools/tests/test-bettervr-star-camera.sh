#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Builds and runs the host model of the pack's star camera in a Divine Beast, and checks that the BetterVR patch the build
# applies carries the statements the model ports: the host call with the star view's translation terms, and the three
# zeroed terms of the rewritten view.
set -euo pipefail
root=$(cd "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
patch=$(grep -l '^+    if (_IMPORT_COREINIT_hook_NoteStarView(v\[3\], v\[7\], v\[11\]) != 0) {$' "$root"/patches/bettervr/*.patch | tail -n 1)
[[ -n $patch ]] || { echo "no patch carries the star camera's host call" >&2; exit 1; }
for line in '^+        vn\[3\] = 0\.0f;$' '^+        vn\[7\] = 0\.0f;$' '^+        vn\[11\] = 0\.0f;$' \
    '^+extern "C" uint32 _IMPORT_COREINIT_hook_NoteStarView(float tx, float ty, float tz);$' \
    '^+static void hook_NoteStarView(PPCInterpreter_t\* hCPU) {$' \
    '^+    CemuHost::RegisterHook("hook_NoteStarView", &hook_NoteStarView);$'; do
    grep -q "$line" "$patch" || { echo "the patch lacks: $line" >&2; exit 1; }
done
"${CXX:-c++}" -std=c++20 -Wall -Wextra -Werror "$root/tools/tests/test-bettervr-star-camera.cpp" -o "$work/test-star-camera"
"$work/test-star-camera"
