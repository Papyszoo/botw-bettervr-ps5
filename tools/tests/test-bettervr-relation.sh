#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Builds and runs the host test of the Divine Beast backdrop's relation tracker. The tracker's source is the block the
# BetterVR patch adds to stereo_view.cpp, extracted here between its BEGIN/END marker comments, so the test cannot
# drift from what the build applies.
set -euo pipefail
root=$(cd "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
patch=$(grep -l '^+// BEGIN backdrop relation tracker' "$root"/patches/bettervr/*.patch | tail -n 1)
[[ -n $patch ]] || { echo "no patch carries the relation tracker block" >&2; exit 1; }
sed -n '/^+\/\/ BEGIN backdrop relation tracker/,/^+\/\/ END backdrop relation tracker/p' "$patch" | sed 's/^+//' >"$work/tracker.inc"
[[ $(wc -l <"$work/tracker.inc") -gt 20 ]] || { echo "the extracted tracker block is empty" >&2; exit 1; }
"${CXX:-c++}" -std=c++20 -Wall -Wextra -Werror -I"$work" "$root/tools/tests/test-bettervr-relation.cpp" -o "$work/test-relation"
"$work/test-relation"
