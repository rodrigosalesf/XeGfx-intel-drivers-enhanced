#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause
# Offline host gate. Never select live GPU, KCs, firmware or installer jobs.
set -euo pipefail
if [ "$#" -ne 1 ]; then
    echo "usage: bash tools/ci.sh NEW_EVIDENCE_DIRECTORY" >&2
    exit 2
fi
out=$(python3 -IB -c 'import pathlib,sys; print(pathlib.Path(sys.argv[1]).absolute())' "$1")
cd "$(dirname "$0")/.."
if ! python3 -IB -c 'import pathlib,sys; sys.exit(pathlib.Path(sys.argv[1]).resolve().is_relative_to(pathlib.Path.cwd()))' "$out"; then
    echo "Use an output directory outside the checkout" >&2
    exit 2
fi
if [ -n "$(git status --porcelain --untracked-files=normal)" ]; then
    echo "Run the CI gate from a clean checkout" >&2
    exit 2
fi
py=(python3 -IB tools/test.py)
required=()
for job in runner_contract display_ids xifb_tiles xifb_vblank xifb_hidpi13 xifb_hdmi \
           xifb_hdmi_probe xifb_sim panel_depth visual_reference visual_roundtrip colour_writer \
           xg_idle xg_pm_gates xg_pm_up xg_pm_down xg_pressure shim_t_taskq_cancel \
           taskq_address taskq_thread feedback_address host_keep_address xe_residency \
           icb_range shader_modes sparse_tiles mesh_grid spirv_live player_evidence stream_evidence web_evidence video_hdr translator_fixtures
do
    required+=(--require "$job")
done
"${py[@]}" --only runner_contract "${required[@]}" --output "$out" --jobs 2
"${py[@]}" --verify "$out" "${required[@]}" --same-revision
