# Greedy vs. Cost-Benefit cleaning benchmark

This benchmark compares the `LFS_GreedyPolicy` and `LFS_CostBenefitPolicy`
cleaning policies implemented in `src/lfs_impl.c` across five hot/cold
write-ratio workloads, 5 trials each (50 total runs).

It is entirely separate from the graded build (`src/`, `test/`, the
top-level `CMakeLists.txt`): nothing here is referenced by
`add_subdirectory()` at the project root, so `cmake --build build && ctest`
at the repo root is unaffected by anything in this directory.

## The one `src/` change

`src/lfs_impl.c`'s internal auto-clean safety net (inside `segment_alloc`,
triggered when used segments cross 90% of `LFS_MAX_SEGMENTS`) used to always
clean with the greedy policy, regardless of which policy the caller was
actually testing. This risked silently injecting greedy cleans into a
cost-benefit run. `LFS_SetAutoCleanPolicy(char policy)` (declared in
`src/lfs.h`) lets a caller tell that safety net which policy to use;
`g_auto_clean_policy` defaults to `'g'`, so **nothing about default behavior
or the existing 28 pytest cases changed** -- this is purely additive. The
benchmark calls it right after `LFS_Init` in every run.

The benchmark also independently measures `clean_call_count_auto_triggered`
(segments freed between writes, outside the harness's own explicit
`LFS_Clean` calls) and flags any run where it's nonzero, so contamination is
caught rather than silently reported as valid.

## Building

```sh
workloads/bench/build.sh
# or manually:
cmake -S workloads/bench -B workloads/bench/build
cmake --build workloads/bench/build
```

This builds `workloads/bench/build/bench_runner`, which links its own
object file of `src/lfs_impl.c` with `-Wl,--wrap=pwrite,--wrap=pread` so
every physical read/write the implementation issues can be observed from
outside without modifying any call site in `lfs_impl.c`.

## Running

### Smoke test (run this first)

```sh
workloads/bench/build/bench_runner --smoke
```

Runs one short trial (50/50 hot/cold, greedy policy), prints a
human-readable report, and checks that: the trial completed, at least one
cleaning cycle happened, cleaning actually relocated bytes and/or changed
occupancy, and data integrity held. Exits nonzero (with a diagnosis) if any
of those checks fail.

### Full 50-run matrix

Requires matplotlib for the `plot` step:

```sh
.venv/bin/pip install -r workloads/requirements.txt
.venv/bin/python3 workloads/analyze.py all
```

This:
1. **Generates 25 shared sequence files** (5 configs x 5 trials), one
   `.seq` file per (config, trial) pair. Each sequence file is a flat list
   of file-index draws produced by a seeded `rand_r` generator; the seed is
   derived only from `(config, trial)`, **never from policy**, by the
   formula `seed = base_seed*1000 + config_index*10 + trial_index`
   (`--base-seed`, default `12345`, always printed).
2. **Replays each sequence file under both policies** (50 subprocess runs):
   `bench_runner --policy g --sequence-file <seq>` and
   `bench_runner --policy c --sequence-file <seq>`, both reading the exact
   same file -- so greedy and cost-benefit see a byte-identical write
   sequence for a given (config, trial), and any difference in their
   resulting metrics is attributable only to the cleaning policy.
3. **Analyzes** `workloads/bench/results/raw_results.csv` into
   `workloads/bench/results/aggregate_results.csv` (mean/stdev per
   (config, policy) for every metric).
4. **Plots** comparison charts into `workloads/bench/results/plots/`.

Each step can also be run independently:

```sh
.venv/bin/python3 workloads/analyze.py run       # sequence gen + replay matrix
.venv/bin/python3 workloads/analyze.py analyze   # raw CSV -> aggregate CSV
.venv/bin/python3 workloads/analyze.py plot       # aggregate CSV -> plots
```

## Metrics recorded (per run, in `raw_results.csv`)

- `success`, `failure_reason` -- whether the trial completed and passed its
  data-integrity checks (every file re-read and compared against an
  in-memory record of its last write, both before and after a `LFS_Close`
  + reopen round trip).
- `logical_bytes_total` -- bytes the benchmark asked `LFS_Write` to write.
- `physical_bytes_total`, `physical_bytes_read_total` -- every byte observed
  going through the wrapped `pwrite`/`pread` calls `lfs_impl.c` issues
  (data blocks, inode appends, imap fragment appends, checkpoint writes,
  and cleaning relocations).
- `write_amplification` = `physical_bytes_total / logical_bytes_total`.
- `write_cost` (WC) = `(physical_bytes_total + physical_bytes_read_total) / logical_bytes_total`.
  Both counters are snapshotted immediately after the write/clean workload
  loop finishes, *before* the post-workload data-integrity verification
  pass (and its close/reopen round trip) runs -- that verification issues
  its own `LFS_Read`/`LFS_Init` I/O which is unrelated to the cleaning
  policy being measured and must not be counted toward WA/WC.
- `logical_bytes_total` -- counts only application data submitted via the
  workload's `LFS_Write` calls (`LFS_BLOCK_SIZE` per write); it never
  includes inode, imap-fragment, or checkpoint metadata bytes.
- `bytes_appended_normal` / `bytes_relocated_cleaning` -- physical bytes
  written outside vs. inside an `LFS_Clean` call's window.
  `bytes_relocated_cleaning` is the *full* physical write cost of cleaning:
  relocated data blocks plus the inode/imap-fragment rewrites and
  checkpoint sync `segment_reclaim` performs for the segment being cleaned.
- `blocks_relocated` / `data_bytes_relocated` -- ground-truth count (and
  byte total) of live *data* blocks specifically relocated by
  `segment_reclaim`, incremented at the exact relocation site in
  `src/lfs_impl.c` (via `LFS_GetRelocationStats`), not inferred from
  observed write sizes outside the implementation. `data_bytes_relocated`
  is a subset of `bytes_relocated_cleaning` (which also includes metadata).
- `clean_call_count` -- number of cleaning operations (explicit
  `LFS_Clean` calls issued by the harness).
- `clean_call_count_auto_triggered` -- segments freed by the internal
  auto-clean safety net outside the harness's own explicit calls; should
  always be 0, flagged otherwise.
- `total_clean_time_ms` / `avg_clean_time_ms` -- wall-clock cleaning time
  (`CLOCK_MONOTONIC`), total and per-call.
- `avg_utilization_before_clean` / `avg_utilization_after_clean` -- mean,
  across *all* segments 0..high_segment-1 (a free segment counts as 0%),
  of per-segment live-byte utilization, averaged over every clean call in
  the run. Reflects overall log occupancy.
- `avg_occupied_utilization_before_clean` / `avg_occupied_utilization_after_clean`
  -- the same, but averaged only over *occupied* (non-free) segments at
  each snapshot. Reflects how full the segments that actually hold data
  are, independent of how many segments happen to be free at the time.
- `avg_victim_utilization` -- mean pre-cleaning utilization of the segment
  actually chosen and reclaimed as the cleaning victim (identified by
  diffing `segment_free[]` before/after each `LFS_Clean` call) -- this is
  the direct greedy-vs-cost-benefit victim-quality comparison.
- `occupied_segments_final` / `free_segments_final` / `active_segment_final`
  -- segment occupancy at the end of the run.
- `lfs_max_segments` -- the `LFS_MAX_SEGMENTS` value this binary was built
  with (always the real `2048` from `src/lfs_impl.h`; recorded for clarity).

## Workload design

- 10 hot files + 90 cold files (100 total), created in a fixed order
  identical across every policy/trial for a given config.
- Each write targets a uniformly-random file within the hot or cold group,
  chosen by a per-entry coin flip at the configured hot-write-fraction
  (0.9, 0.7, 0.5, 0.3, 0.1).
- Every file stays at a single 4096-byte block (block 0); only *which*
  file/block gets overwritten and *when* varies, isolating the hot/cold
  access-pattern effect from file-growth effects.
- An explicit `LFS_Clean` call happens every `--clean-interval` writes
  (default 50), bracketed by the instrumentation above.
- Hang/runaway protection: every `LFS_Write`/`LFS_Clean` return value is
  checked (no retry loops), plus a wall-clock `alarm()`-based timeout
  (`--timeout`, default 120s) and a second subprocess-level timeout in
  `analyze.py` (`--subprocess-timeout`, default 180s).

## Directory layout

```
workloads/
  workload.c            (pre-existing, untouched)
  analyze.py             orchestrator/analysis/plotting
  requirements.txt       matplotlib
  README.md              this file
  bench/
    bench_common.h/.c    shared types, segment snapshots, sequence files, CSV I/O
    bench_instrument.h/.c  pwrite/pread wrapping via -Wl,--wrap
    bench_workload.c     hot/cold workload generator + run_trial()
    bench_main.c         CLI: --gen-sequence, normal replay, --smoke
    CMakeLists.txt        standalone build (not wired into the graded build)
    build.sh              convenience build script
    results/              generated CSVs/images/plots (gitignored)
```
