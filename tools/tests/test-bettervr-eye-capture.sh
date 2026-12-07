#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# The Capture Both Eyes (Debug) burst's host test (port/bettervr/xr/eye_capture.h): its pure parts, a whole burst written to
# a folder, and tools/eye-capture.py run over that folder (checks, and the MP4 where ffmpeg is installed).
set -euo pipefail
root=$(cd "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
"${CXX:-c++}" -std=c++20 -Wall -Wextra -Werror -pthread -I"$root/port" "$root/tools/tests/test-bettervr-eye-capture.cpp" -o "$work/test-eye-capture"
mkdir "$work/captures"
"$work/test-eye-capture" "$work/captures"
folder=$(find "$work/captures" -mindepth 1 -maxdepth 1 -type d | head -n 1)
[[ -n $folder ]] || { echo "the burst wrote no folder" >&2; exit 1; }
[[ $(find "$folder" -name 'f*.png' | wc -l) -eq 57 ]] || { echo "expected 57 PNGs" >&2; exit 1; }
python3 -B "$root/tools/eye-capture.py" "$folder" | tail -n 4
if command -v ffmpeg >/dev/null 2>&1; then
    python3 -B "$root/tools/eye-capture.py" "$folder" --mp4 "$work/out.mp4" | tail -n 1
    [[ -s $work/out.mp4 ]] || { echo "no MP4" >&2; exit 1; }
else
    echo "ffmpeg not installed: the MP4 step is skipped"
fi
# a damaged PNG is reported
printf 'x' >>"$folder/f10.png"
if python3 -B "$root/tools/eye-capture.py" "$folder" >/dev/null; then echo "a damaged PNG passed" >&2; exit 1; fi
echo "eye capture: PASS"
