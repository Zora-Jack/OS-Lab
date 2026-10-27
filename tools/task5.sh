#!/usr/bin/env bash
set -euo pipefail

usage() {
    echo "Usage: bash tools/task5.sh {build|run} {biglock|split|both}"
    echo "  both is supported by build only; run starts a two-core QEMU."
    echo "  Images: build-task5-biglock/ and build-task5-split/"
}
if [[ $# != 2 ]]; then usage >&2; exit 2; fi
action=$1
mode=$2
case "$action:$mode" in
    build:biglock|build:split|build:both|run:biglock|run:split) ;;
    *) usage >&2; exit 2 ;;
esac
cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.."

build_mode() {
    local selected=$1
    local output="build-task5-$selected"
    # Rebuild all apps in one ordered pass: this Makefile allocates link
    # addresses in recipe order. Also picks up all header/config changes.
    make -j1 -B image LOCK_MODE="$selected" DIR_BUILD="$output"
    {
        echo "LOCK_MODE=$selected"
        echo "COMMIT=$(git rev-parse HEAD)"
        echo 'Timer configuration:'
        sed -n '/^#define TIMER_/p' include/os/time.h
        echo 'Diagnostic configuration (unchanged by this script):'
        grep -H '^#define PERF_DIAG' test/test_project3/{producer,consumer}.c
        sha256sum "$output"/{main,kernel_image,app_image,image}
    } > "$output/task5-build.txt"
    echo "Build record: $output/task5-build.txt"
}

if [[ $mode == both ]]; then
    build_mode biglock
    build_mode split
    cmp build-task5-biglock/app_image build-task5-split/app_image
    echo 'PASS: both modes have identical application images.'
else
    build_mode "$mode"
    if [[ $action == run ]]; then
        exec make -j1 run-smp LOCK_MODE="$mode" DIR_BUILD="build-task5-$mode"
    fi
fi
