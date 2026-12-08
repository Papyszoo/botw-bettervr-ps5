#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# The graphic pack lists' helpers (port/app/pack_keys.h): the eight packs this console cannot run,
# the quoted names and dead preset rows of the community packs, the keys a pack is saved under, and
# the title page's choices mirrored to the bundled keys VR loads.
# Needs a C++20 compiler. Prints PASS lines; exits 1 on a failure.
set -euo pipefail
root=$(cd "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
"${CXX:-c++}" -std=c++20 -Wall -Wextra -Werror -I"$root/port" \
 "$root/tools/tests/test-pack-keys.cpp" -o "$work/test-pack-keys"
"$work/test-pack-keys"
