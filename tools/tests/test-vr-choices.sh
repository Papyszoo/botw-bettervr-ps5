#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Settings > VR's ladders (port/frontend/vr_choices.h): BetterVR's in-game menu ranges and the grip's
# +32°, the default the runtime uses when bettervr.json has no gripPitch. Needs a C++20 compiler.
# Prints PASS lines; exits 1 on a failure.
set -euo pipefail
root=$(cd "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
"${CXX:-c++}" -std=c++20 -Wall -Wextra -Werror -I"$root/port" \
 "$root/tools/tests/test-vr-choices.cpp" -o "$work/test-vr-choices"
"$work/test-vr-choices"
