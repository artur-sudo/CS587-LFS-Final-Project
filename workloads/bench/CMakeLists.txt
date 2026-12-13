# Standalone CMake project for the greedy-vs-cost-benefit cleaning benchmark.
# This is NOT referenced by the top-level project's CMakeLists.txt and must
# never be added via add_subdirectory() there -- it is built separately so
# the graded build (src/, test/) is completely unaffected.
#
# Usage:
#   cmake -S workloads/bench -B workloads/bench/build
#   cmake --build workloads/bench/build

cmake_minimum_required(VERSION 3.12)
project(lfs-bench C)

set(CMAKE_C_STANDARD 11)

set(LFS_SRC_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../src")

add_executable(bench_runner
    bench_main.c
    bench_workload.c
    bench_common.c
    bench_instrument.c
    "${LFS_SRC_DIR}/lfs_impl.c"
)

target_include_directories(bench_runner PRIVATE "${LFS_SRC_DIR}")

target_link_options(bench_runner PRIVATE
    -Wl,--wrap=pwrite -Wl,--wrap=pread
)
