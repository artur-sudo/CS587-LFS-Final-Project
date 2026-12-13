#!/usr/bin/env python3
"""Orchestrates and analyzes the greedy-vs-cost-benefit cleaning benchmark.

Subcommands:
  run      -- generate shared sequence files, then run both policies against
              each one (the full 50-run matrix by default).
  analyze  -- compute per-(config, policy) mean/stdev from a raw results CSV.
  plot     -- generate comparison plots from an aggregate results CSV.
  all      -- run -> analyze -> plot.

Uses only the stdlib for run/analyze; plot requires matplotlib (see
requirements.txt, install into the project's .venv).
"""
import argparse
import csv
import statistics
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
BENCH_DIR = HERE / "bench"
RESULTS_DIR = BENCH_DIR / "results"
RUNNER = BENCH_DIR / "build" / "bench_runner"

CONFIGS = [
    ("hot90_cold10", 0.9),
    ("hot70_cold30", 0.7),
    ("hot50_cold50", 0.5),
    ("hot30_cold70", 0.3),
    ("hot10_cold90", 0.1),
]
TRIALS = 5
POLICIES = ["g", "c"]

NUMERIC_FIELDS = [
    "lfs_max_segments", "success",
    "logical_bytes_total", "physical_bytes_total", "physical_bytes_read_total",
    "bytes_appended_normal", "bytes_relocated_cleaning", "blocks_relocated", "data_bytes_relocated",
    "write_amplification", "write_cost",
    "clean_call_count", "clean_call_count_auto_triggered",
    "total_clean_time_ms", "avg_clean_time_ms",
    "avg_utilization_before_clean", "avg_utilization_after_clean",
    "avg_occupied_utilization_before_clean", "avg_occupied_utilization_after_clean",
    "avg_victim_utilization", "victim_utilization_samples",
    "occupied_segments_final", "free_segments_final", "active_segment_final",
]


def seed_for(config_index, trial_index, base_seed):
    """Deterministic seed from (config, trial) only -- no policy term, so
    both policies replaying the resulting sequence file see identical draws."""
    return base_seed * 1000 + config_index * 10 + trial_index


def run_cmd(args, timeout):
    try:
        proc = subprocess.run(args, capture_output=True, text=True, timeout=timeout)
    except subprocess.TimeoutExpired:
        print(f"TIMEOUT (subprocess) running: {' '.join(args)}", file=sys.stderr)
        return 1
    if proc.returncode != 0:
        print(f"NONZERO EXIT ({proc.returncode}) running: {' '.join(args)}", file=sys.stderr)
        print(proc.stdout, file=sys.stderr)
        print(proc.stderr, file=sys.stderr)
    else:
        print(proc.stdout)
    return proc.returncode


def cmd_run(args):
    if not RUNNER.exists():
        print(f"ERROR: {RUNNER} not found -- build it first with workloads/bench/build.sh",
              file=sys.stderr)
        return 1

    RESULTS_DIR.mkdir(parents=True, exist_ok=True)
    seq_dir = RESULTS_DIR / "sequences"
    seq_dir.mkdir(parents=True, exist_ok=True)
    img_dir = RESULTS_DIR / "images"
    img_dir.mkdir(parents=True, exist_ok=True)
    raw_csv = RESULTS_DIR / "raw_results.csv"

    if raw_csv.exists() and not args.append:
        raw_csv.unlink()

    print(f"Base seed: {args.base_seed}")

    # Phase A: generate one shared sequence file per (config, trial).
    seq_paths = {}
    for ci, (name, hot_fraction) in enumerate(CONFIGS):
        for ti in range(args.trials):
            seed = seed_for(ci, ti, args.base_seed)
            seq_path = seq_dir / f"{name}_trial{ti}.seq"
            seq_paths[(name, ti)] = (seq_path, seed)
            rc = run_cmd([
                str(RUNNER), "--gen-sequence",
                "--config", name,
                "--hot-fraction", str(hot_fraction),
                "--seed", str(seed),
                "--total-writes", str(args.total_writes),
                "--out", str(seq_path),
            ], timeout=args.subprocess_timeout)
            if rc != 0:
                print(f"ERROR: sequence generation failed for {name} trial {ti}", file=sys.stderr)
                return 1

    # Phase B: replay each sequence file under both policies.
    failures = []
    contaminated = []
    for ci, (name, hot_fraction) in enumerate(CONFIGS):
        for ti in range(args.trials):
            seq_path, seed = seq_paths[(name, ti)]
            for policy in POLICIES:
                image_path = img_dir / f"{name}_{policy}_trial{ti}.img"
                rc = run_cmd([
                    str(RUNNER),
                    "--config", name,
                    "--hot-fraction", str(hot_fraction),
                    "--policy", policy,
                    "--trial", str(ti),
                    "--seed", str(seed),
                    "--sequence-file", str(seq_path),
                    "--total-writes", str(args.total_writes),
                    "--clean-interval", str(args.clean_interval),
                    "--timeout", str(args.timeout),
                    "--image", str(image_path),
                    "--out", str(raw_csv),
                ], timeout=args.subprocess_timeout)
                if rc != 0:
                    failures.append((name, policy, ti))

    # Flag any contamination/failure from the raw CSV itself (authoritative).
    if raw_csv.exists():
        with open(raw_csv, newline="") as f:
            for row in csv.DictReader(f):
                if row["success"] != "1":
                    failures.append((row["config_name"], row["policy"], row["trial"]))
                if int(row["clean_call_count_auto_triggered"]) > 0:
                    contaminated.append((row["config_name"], row["policy"], row["trial"]))

    print(f"\nCompleted {len(CONFIGS) * args.trials * len(POLICIES)} runs.")
    if failures:
        print(f"FAILED RUNS ({len(failures)}): {failures}", file=sys.stderr)
    if contaminated:
        print(f"CONTAMINATED RUNS (auto-clean fired) ({len(contaminated)}): {contaminated}",
              file=sys.stderr)
    if not failures and not contaminated:
        print("All runs succeeded with no auto-clean contamination.")

    return 1 if failures else 0


def cmd_analyze(args):
    raw_csv = Path(args.input)
    if not raw_csv.exists():
        print(f"ERROR: {raw_csv} not found", file=sys.stderr)
        return 1

    groups = {}
    with open(raw_csv, newline="") as f:
        for row in csv.DictReader(f):
            key = (row["config_name"], row["policy"])
            groups.setdefault(key, []).append(row)

    out_path = Path(args.output)
    out_path.parent.mkdir(parents=True, exist_ok=True)

    fieldnames = ["config_name", "policy", "n_trials"]
    for field in NUMERIC_FIELDS:
        fieldnames.append(f"{field}_mean")
        fieldnames.append(f"{field}_stdev")

    with open(out_path, "w", newline="") as out_f:
        writer = csv.DictWriter(out_f, fieldnames=fieldnames)
        writer.writeheader()
        for (config_name, policy), rows in sorted(groups.items()):
            record = {"config_name": config_name, "policy": policy, "n_trials": len(rows)}
            for field in NUMERIC_FIELDS:
                values = [float(r[field]) for r in rows]
                record[f"{field}_mean"] = statistics.mean(values)
                record[f"{field}_stdev"] = statistics.stdev(values) if len(values) > 1 else 0.0
            writer.writerow(record)

    print(f"Wrote aggregate results to {out_path}")
    return 0


def cmd_plot(args):
    try:
        import matplotlib
        matplotlib.use("Agg")
        import matplotlib.pyplot as plt
    except ImportError:
        print("ERROR: matplotlib is required for plotting. "
              "Install into the project's .venv: pip install -r workloads/requirements.txt",
              file=sys.stderr)
        return 1

    agg_csv = Path(args.input)
    if not agg_csv.exists():
        print(f"ERROR: {agg_csv} not found", file=sys.stderr)
        return 1

    rows = []
    with open(agg_csv, newline="") as f:
        for row in csv.DictReader(f):
            rows.append(row)

    config_order = [name for name, _ in CONFIGS]
    hot_fraction_by_name = {name: hf for name, hf in CONFIGS}

    def series_for(policy, field_mean, field_stdev):
        xs, ys, errs = [], [], []
        for name in config_order:
            match = [r for r in rows if r["config_name"] == name and r["policy"] == policy]
            if not match:
                continue
            xs.append(hot_fraction_by_name[name])
            ys.append(float(match[0][field_mean]))
            errs.append(float(match[0][field_stdev]))
        return xs, ys, errs

    out_dir = Path(args.output_dir)
    out_dir.mkdir(parents=True, exist_ok=True)

    plots = [
        ("write_amplification_mean", "write_amplification_stdev",
         "Write Amplification", "write_amplification.png"),
        ("write_cost_mean", "write_cost_stdev",
         "Write Cost (WC)", "write_cost.png"),
        ("clean_call_count_mean", "clean_call_count_stdev",
         "Number of Cleaning Operations", "clean_call_count.png"),
        ("total_clean_time_ms_mean", "total_clean_time_ms_stdev",
         "Total Cleaning Time (ms)", "total_clean_time.png"),
        ("blocks_relocated_mean", "blocks_relocated_stdev",
         "Live Blocks Relocated", "blocks_relocated.png"),
        ("avg_victim_utilization_mean", "avg_victim_utilization_stdev",
         "Average Utilization of Segments Selected for Cleaning (Victim Quality)",
         "victim_utilization.png"),
    ]

    for mean_field, stdev_field, title, filename in plots:
        fig, ax = plt.subplots(figsize=(7, 5))
        for policy, label, marker in [("g", "Greedy", "o"), ("c", "Cost-Benefit", "s")]:
            xs, ys, errs = series_for(policy, mean_field, stdev_field)
            ax.errorbar(xs, ys, yerr=errs, marker=marker, label=label, capsize=4)
        ax.set_xlabel("Hot-write fraction")
        ax.set_ylabel(title, wrap=True)
        ax.set_title(f"{title} vs. Hot-write Fraction", wrap=True)
        ax.legend()
        ax.grid(True, alpha=0.3)
        fig.tight_layout()
        fig.savefig(out_dir / filename, dpi=150)
        plt.close(fig)
        print(f"Wrote {out_dir / filename}")

    # Before/after utilization on one chart, per policy -- once over ALL
    # segments (free segments count as 0%, reflecting overall log occupancy),
    # once over only OCCUPIED segments (reflecting how full the segments that
    # actually hold data are, independent of how many happen to be free).
    for scope, before_field, after_field, ylabel, filename in [
        ("all", "avg_utilization_before_clean", "avg_utilization_after_clean",
         "Average segment utilization (all segments)", "utilization_before_after_all.png"),
        ("occupied", "avg_occupied_utilization_before_clean", "avg_occupied_utilization_after_clean",
         "Average segment utilization (occupied segments only)", "utilization_before_after_occupied.png"),
    ]:
        fig, ax = plt.subplots(figsize=(7, 5))
        for policy, label in [("g", "Greedy"), ("c", "Cost-Benefit")]:
            xs, ys_before, _ = series_for(policy, f"{before_field}_mean", f"{before_field}_stdev")
            _, ys_after, _ = series_for(policy, f"{after_field}_mean", f"{after_field}_stdev")
            ax.plot(xs, ys_before, marker="o", linestyle="--", label=f"{label} (before)")
            ax.plot(xs, ys_after, marker="s", linestyle="-", label=f"{label} (after)")
        ax.set_xlabel("Hot-write fraction")
        ax.set_ylabel(ylabel)
        ax.set_title(f"Segment Utilization Before/After Cleaning ({scope} segments)")
        ax.legend()
        ax.grid(True, alpha=0.3)
        fig.tight_layout()
        fig.savefig(out_dir / filename, dpi=150)
        plt.close(fig)
        print(f"Wrote {out_dir / filename}")

    return 0


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest="command", required=True)

    p_run = sub.add_parser("run", help="Run the full sequence-generation + replay matrix")
    p_run.add_argument("--base-seed", type=int, default=12345)
    p_run.add_argument("--trials", type=int, default=TRIALS)
    p_run.add_argument("--total-writes", type=int, default=2000)
    p_run.add_argument("--clean-interval", type=int, default=50)
    p_run.add_argument("--timeout", type=int, default=120, help="in-binary alarm() timeout (seconds)")
    p_run.add_argument("--subprocess-timeout", type=int, default=180,
                        help="python subprocess timeout (seconds), second safety net above --timeout")
    p_run.add_argument("--append", action="store_true", help="append to existing raw_results.csv")
    p_run.set_defaults(func=cmd_run)

    p_analyze = sub.add_parser("analyze", help="Compute mean/stdev from raw results")
    p_analyze.add_argument("--input", default=str(RESULTS_DIR / "raw_results.csv"))
    p_analyze.add_argument("--output", default=str(RESULTS_DIR / "aggregate_results.csv"))
    p_analyze.set_defaults(func=cmd_analyze)

    p_plot = sub.add_parser("plot", help="Generate comparison plots")
    p_plot.add_argument("--input", default=str(RESULTS_DIR / "aggregate_results.csv"))
    p_plot.add_argument("--output-dir", default=str(RESULTS_DIR / "plots"))
    p_plot.set_defaults(func=cmd_plot)

    p_all = sub.add_parser("all", help="run -> analyze -> plot")
    p_all.add_argument("--base-seed", type=int, default=12345)
    p_all.add_argument("--trials", type=int, default=TRIALS)
    p_all.add_argument("--total-writes", type=int, default=2000)
    p_all.add_argument("--clean-interval", type=int, default=50)
    p_all.add_argument("--timeout", type=int, default=120)
    p_all.add_argument("--subprocess-timeout", type=int, default=180)
    p_all.add_argument("--append", action="store_true")

    def cmd_all(args):
        rc = cmd_run(args)
        rc2 = cmd_analyze(argparse.Namespace(
            input=str(RESULTS_DIR / "raw_results.csv"),
            output=str(RESULTS_DIR / "aggregate_results.csv"),
        ))
        if rc2 != 0:
            return rc2
        rc3 = cmd_plot(argparse.Namespace(
            input=str(RESULTS_DIR / "aggregate_results.csv"),
            output_dir=str(RESULTS_DIR / "plots"),
        ))
        return rc or rc3

    p_all.set_defaults(func=cmd_all)

    args = parser.parse_args()
    return args.func(args)


if __name__ == "__main__":
    sys.exit(main())
