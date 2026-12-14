#!/usr/bin/env bash
# Recompile Kirby 64's audio microcode (n_aspMain) with RSPRecomp.
#
#   recomp/rsp/gen_aspmain.sh /path/to/baserom.us.z64 [RSPRecomp binary]
#
# Kept for old command lines: this is `recomp/tools/generate.py --rsp-only`,
# which writes recomp/rsp/generated/aspMain.cpp (gitignored). The full
# `generate.py ROM` does this together with the game code.
#
# Copyright (C) 2026 HALBERD contributors
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
ROM=${1:?usage: gen_aspmain.sh ROM [RSPRecomp]}
args=(--rsp-only "$ROM")
[ -n "${2:-}" ] && args+=(--rsprecomp "$2")
exec python3 "$HERE/../tools/generate.py" "${args[@]}"
