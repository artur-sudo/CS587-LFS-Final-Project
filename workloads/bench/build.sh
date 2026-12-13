#!/usr/bin/env bash
# Convenience script: configures and builds workloads/bench standalone.
# Does not touch the top-level graded build in any way.
set -euo pipefail
cd "$(dirname "$0")"
cmake -S . -B build
cmake --build build
echo "Built: $(pwd)/build/bench_runner"
