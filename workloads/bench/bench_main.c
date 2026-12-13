#include "bench_common.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void usage(const char *prog){
    fprintf(stderr,
        "Usage:\n"
        "  %s --gen-sequence --config <name> --hot-fraction <p> --seed <n> \\\n"
        "         --total-writes <N> --out <sequence-file>\n"
        "\n"
        "  %s --config <name> --policy g|c --trial <n> --seed <n> \\\n"
        "         --sequence-file <seq-file> --total-writes <N> --clean-interval <N> \\\n"
        "         --timeout <seconds> --out <results.csv> [--image <path>]\n"
        "\n"
        "  %s --smoke [--total-writes <N>] [--clean-interval <N>] [--timeout <seconds>]\n",
        prog, prog, prog);
}

static int has_flag(int argc, char **argv, const char *flag){
    for(int i = 1; i < argc; i++){
        if(strcmp(argv[i], flag) == 0){
            return 1;
        }
    }
    return 0;
}

static const char *get_opt(int argc, char **argv, const char *name, const char *def){
    for(int i = 1; i < argc - 1; i++){
        if(strcmp(argv[i], name) == 0){
            return argv[i + 1];
        }
    }
    return def;
}

static int run_gen_sequence(int argc, char **argv){
    const char *config = get_opt(argc, argv, "--config", "config");
    double hot_fraction = atof(get_opt(argc, argv, "--hot-fraction", "0.5"));
    unsigned int seed = (unsigned int)strtoul(get_opt(argc, argv, "--seed", "1"), NULL, 10);
    int total_writes = atoi(get_opt(argc, argv, "--total-writes", "1000"));
    const char *out = get_opt(argc, argv, "--out", NULL);

    if(!out){
        fprintf(stderr, "ERROR: --gen-sequence requires --out <sequence-file>\n");
        return 1;
    }

    if(generate_sequence_file(out, seed, hot_fraction, total_writes) != 0){
        fprintf(stderr, "ERROR: could not write sequence file %s\n", out);
        return 1;
    }

    printf("Generated sequence: config=%s seed=%u hot_fraction=%.2f total_writes=%d -> %s\n",
           config, seed, hot_fraction, total_writes, out);
    return 0;
}

static void print_result(const TrialResult *r){
    printf("config=%s policy=%c trial=%d seed=%u max_segments=%d\n",
           r->config_name, r->policy, r->trial, r->seed, r->lfs_max_segments);
    printf("  success=%d failure_reason=\"%s\"\n", r->success, r->failure_reason);
    printf("  logical_bytes_total=%lld physical_bytes_total=%lld physical_bytes_read_total=%lld\n",
           r->logical_bytes_total, r->physical_bytes_total, r->physical_bytes_read_total);
    printf("  bytes_appended_normal=%lld bytes_relocated_cleaning=%lld\n",
           r->bytes_appended_normal, r->bytes_relocated_cleaning);
    printf("  blocks_relocated=%lld data_bytes_relocated=%lld\n",
           r->blocks_relocated, r->data_bytes_relocated);
    printf("  write_amplification=%.4f write_cost=%.4f\n", r->write_amplification, r->write_cost);
    printf("  clean_call_count=%d clean_call_count_auto_triggered=%d\n",
           r->clean_call_count, r->clean_call_count_auto_triggered);
    printf("  total_clean_time_ms=%.4f avg_clean_time_ms=%.4f\n",
           r->total_clean_time_ms, r->avg_clean_time_ms);
    printf("  avg_utilization_before_clean=%.4f avg_utilization_after_clean=%.4f (all segments)\n",
           r->avg_utilization_before_clean, r->avg_utilization_after_clean);
    printf("  avg_occupied_utilization_before_clean=%.4f avg_occupied_utilization_after_clean=%.4f (occupied only)\n",
           r->avg_occupied_utilization_before_clean, r->avg_occupied_utilization_after_clean);
    printf("  avg_victim_utilization=%.4f (samples=%d)\n",
           r->avg_victim_utilization, r->victim_utilization_samples);
    printf("  occupied_segments_final=%d free_segments_final=%d active_segment_final=%d\n",
           r->occupied_segments_final, r->free_segments_final, r->active_segment_final);
}

static int run_replay(int argc, char **argv){
    TrialConfig cfg;
    memset(&cfg, 0, sizeof(cfg));

    const char *config = get_opt(argc, argv, "--config", "config");
    snprintf(cfg.config_name, sizeof(cfg.config_name), "%s", config);
    cfg.hot_fraction = atof(get_opt(argc, argv, "--hot-fraction", "0.5"));
    const char *policy_str = get_opt(argc, argv, "--policy", NULL);
    cfg.trial = atoi(get_opt(argc, argv, "--trial", "0"));
    cfg.seed = (unsigned int)strtoul(get_opt(argc, argv, "--seed", "1"), NULL, 10);
    cfg.sequence_file = get_opt(argc, argv, "--sequence-file", NULL);
    cfg.total_writes = atoi(get_opt(argc, argv, "--total-writes", "1000"));
    cfg.clean_interval = atoi(get_opt(argc, argv, "--clean-interval", "50"));
    cfg.timeout_seconds = atoi(get_opt(argc, argv, "--timeout", "60"));
    const char *out_path = get_opt(argc, argv, "--out", NULL);
    const char *image_path = get_opt(argc, argv, "--image", NULL);

    if(!policy_str || (policy_str[0] != 'g' && policy_str[0] != 'c')){
        fprintf(stderr, "ERROR: --policy g|c is required\n");
        return 1;
    }
    cfg.policy = policy_str[0];

    if(!cfg.sequence_file){
        fprintf(stderr, "ERROR: --sequence-file is required\n");
        return 1;
    }
    if(!out_path){
        fprintf(stderr, "ERROR: --out <results.csv> is required\n");
        return 1;
    }

    char image_buf[512];
    if(!image_path){
        snprintf(image_buf, sizeof(image_buf), "bench_%s_%c_%d.img", cfg.config_name, cfg.policy, cfg.trial);
        image_path = image_buf;
    }
    cfg.image_path = image_path;

    TrialResult result;
    run_trial(&cfg, &result);
    print_result(&result);

    int file_existed = (access(out_path, F_OK) == 0);
    FILE *f = fopen(out_path, "a");
    if(!f){
        fprintf(stderr, "ERROR: could not open %s for append\n", out_path);
        return 1;
    }
    if(!file_existed){
        write_csv_header(f);
    }
    write_csv_row(f, &result);
    fclose(f);

    return result.success ? 0 : 1;
}

static int run_smoke(int argc, char **argv){
    TrialConfig cfg;
    memset(&cfg, 0, sizeof(cfg));

    snprintf(cfg.config_name, sizeof(cfg.config_name), "smoke");
    cfg.hot_fraction = 0.5;
    cfg.policy = 'g';
    cfg.trial = 0;
    cfg.seed = 42;
    cfg.total_writes = atoi(get_opt(argc, argv, "--total-writes", "2000"));
    cfg.clean_interval = atoi(get_opt(argc, argv, "--clean-interval", "50"));
    cfg.timeout_seconds = atoi(get_opt(argc, argv, "--timeout", "60"));
    cfg.image_path = "bench_smoke.img";

    const char *seq_path = "bench_smoke.seq";
    if(generate_sequence_file(seq_path, cfg.seed, cfg.hot_fraction, cfg.total_writes) != 0){
        fprintf(stderr, "ERROR: could not generate smoke sequence file\n");
        return 1;
    }
    cfg.sequence_file = seq_path;

    printf("Running smoke test: total_writes=%d clean_interval=%d max_segments=%d timeout=%ds\n",
           cfg.total_writes, cfg.clean_interval, LFS_MAX_SEGMENTS, cfg.timeout_seconds);

    TrialResult result;
    run_trial(&cfg, &result);
    print_result(&result);

    if(!result.success){
        printf("SMOKE TEST FAILED: %s\n", result.failure_reason);
        return 1;
    }
    if(result.clean_call_count == 0){
        printf("SMOKE TEST WARNING: no cleaning cycles occurred -- increase --total-writes "
               "or reduce LFS_MAX_SEGMENTS for the bench build.\n");
        return 1;
    }
    if(result.occupied_segments_final + result.free_segments_final > 0 &&
       result.free_segments_final == 0 && result.clean_call_count > 0){
        printf("SMOKE TEST WARNING: %d cleaning call(s) ran but zero segments are free "
               "at the end of the run -- cleaning may not be reclaiming space.\n",
               result.clean_call_count);
        return 1;
    }
    if(result.clean_call_count_auto_triggered > 0){
        printf("SMOKE TEST WARNING: internal auto-clean trigger fired %d time(s) -- "
               "clean_interval may be too large relative to LFS_MAX_SEGMENTS.\n",
               result.clean_call_count_auto_triggered);
    }

    printf("SMOKE TEST PASSED\n");
    return 0;
}

int main(int argc, char **argv){
    if(argc < 2){
        usage(argv[0]);
        return 1;
    }

    if(has_flag(argc, argv, "--gen-sequence")){
        return run_gen_sequence(argc, argv);
    }
    if(has_flag(argc, argv, "--smoke")){
        return run_smoke(argc, argv);
    }
    return run_replay(argc, argv);
}
