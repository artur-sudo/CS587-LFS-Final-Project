#include "bench_common.h"
#include "bench_instrument.h"

#include <signal.h>
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

typedef struct {
    char name[28];
    int inum;
    int written;
    unsigned char pattern;
} FileRecord;

static sig_atomic_t g_timed_out = 0;
static sigjmp_buf g_jmpbuf;

static void alarm_handler(int signum){
    (void)signum;
    g_timed_out = 1;
    siglongjmp(g_jmpbuf, 1);
}

static int count_free_segments(LFS_Handle_t *fs){
    int n = 0;
    for(int i = 0; i < fs->high_segment; i++){
        if(fs->segment_free[i]){
            n++;
        }
    }
    return n;
}

static int create_files(LFS_Handle_t *fs, FileRecord *files, TrialResult *out){
    int idx = 0;
    for(int i = 0; i < BENCH_HOT_COUNT; i++, idx++){
        snprintf(files[idx].name, sizeof(files[idx].name), "hot%02d", i);
        if(LFS_Creat(fs, 0, LFS_REGULAR_FILE, files[idx].name) < 0){
            snprintf(out->failure_reason, sizeof(out->failure_reason),
                      "LFS_Creat failed for %s", files[idx].name);
            return -1;
        }
        files[idx].inum = LFS_Lookup(fs, 0, files[idx].name);
        if(files[idx].inum < 0){
            snprintf(out->failure_reason, sizeof(out->failure_reason),
                      "LFS_Lookup failed for %s", files[idx].name);
            return -1;
        }
    }
    for(int i = 0; i < BENCH_COLD_COUNT; i++, idx++){
        snprintf(files[idx].name, sizeof(files[idx].name), "cold%02d", i);
        if(LFS_Creat(fs, 0, LFS_REGULAR_FILE, files[idx].name) < 0){
            snprintf(out->failure_reason, sizeof(out->failure_reason),
                      "LFS_Creat failed for %s", files[idx].name);
            return -1;
        }
        files[idx].inum = LFS_Lookup(fs, 0, files[idx].name);
        if(files[idx].inum < 0){
            snprintf(out->failure_reason, sizeof(out->failure_reason),
                      "LFS_Lookup failed for %s", files[idx].name);
            return -1;
        }
    }
    return 0;
}

static int verify_files(LFS_Handle_t *fs, FileRecord *files, TrialResult *out){
    char rbuf[LFS_BLOCK_SIZE];
    char expected[LFS_BLOCK_SIZE];

    for(int idx = 0; idx < BENCH_FILE_COUNT; idx++){
        if(!files[idx].written){
            continue;
        }
        int inum = LFS_Lookup(fs, 0, files[idx].name);
        if(inum != files[idx].inum){
            snprintf(out->failure_reason, sizeof(out->failure_reason),
                      "data integrity check failed: %s not found or inum mismatch", files[idx].name);
            return -1;
        }
        if(LFS_Read(fs, inum, rbuf, 0) < 0){
            snprintf(out->failure_reason, sizeof(out->failure_reason),
                      "data integrity check failed: could not read %s", files[idx].name);
            return -1;
        }
        memset(expected, files[idx].pattern, sizeof(expected));
        if(memcmp(rbuf, expected, LFS_BLOCK_SIZE) != 0){
            snprintf(out->failure_reason, sizeof(out->failure_reason),
                      "data integrity check failed: content mismatch in %s", files[idx].name);
            return -1;
        }
    }
    return 0;
}

int run_trial(const TrialConfig *cfg, TrialResult *out){
    memset(out, 0, sizeof(*out));
    snprintf(out->config_name, sizeof(out->config_name), "%s", cfg->config_name);
    out->policy = cfg->policy;
    out->trial = cfg->trial;
    out->seed = cfg->seed;
    out->lfs_max_segments = LFS_MAX_SEGMENTS;

    int *sequence = malloc(sizeof(int) * (size_t)cfg->total_writes);
    if(!sequence){
        snprintf(out->failure_reason, sizeof(out->failure_reason), "out of memory for sequence buffer");
        return -1;
    }
    if(load_sequence_file(cfg->sequence_file, sequence, cfg->total_writes) != 0){
        snprintf(out->failure_reason, sizeof(out->failure_reason),
                  "could not load sequence file %s", cfg->sequence_file);
        free(sequence);
        return -1;
    }

    unlink(cfg->image_path);
    bench_instrument_reset();
    LFS_ResetRelocationStats();

    FileRecord files[BENCH_FILE_COUNT];
    memset(files, 0, sizeof(files));

    double sum_util_before = 0.0, sum_util_after = 0.0, sum_victim_util = 0.0;
    double sum_occ_util_before = 0.0, sum_occ_util_after = 0.0;
    int util_before_samples = 0, util_after_samples = 0, victim_samples = 0;
    double total_clean_ms = 0.0;
    int clean_count = 0;
    int auto_triggered = 0;
    int occupied_final = 0, free_final = 0, active_final = 0;

    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = alarm_handler;
    sigaction(SIGALRM, &sa, NULL);
    g_timed_out = 0;

    if(sigsetjmp(g_jmpbuf, 1) != 0){
        alarm(0);
        out->success = 0;
        snprintf(out->failure_reason, sizeof(out->failure_reason),
                  "timeout after %d seconds", cfg->timeout_seconds);
        free(sequence);
        return 0;
    }

    alarm(cfg->timeout_seconds);

    LFS_Handle_t fs;
    memset(&fs, 0, sizeof(fs));

    if(LFS_Init(&fs, (char *)cfg->image_path) < 0){
        snprintf(out->failure_reason, sizeof(out->failure_reason), "LFS_Init failed");
        goto fail;
    }

    LFS_SetAutoCleanPolicy(cfg->policy);

    if(create_files(&fs, files, out) < 0){
        goto fail;
    }

    {
        char buffer[LFS_BLOCK_SIZE];
        for(int w = 0; w < cfg->total_writes; w++){
            int fidx = sequence[w];
            if(fidx < 0 || fidx >= BENCH_FILE_COUNT){
                snprintf(out->failure_reason, sizeof(out->failure_reason),
                          "sequence file contained out-of-range file index %d", fidx);
                goto fail;
            }

            unsigned char pattern = (unsigned char)((w % 250) + 1);
            memset(buffer, pattern, sizeof(buffer));

            int free_before_write = count_free_segments(&fs);
            bench_instrument_begin_logical_write(LFS_BLOCK_SIZE);
            if(LFS_Write(&fs, files[fidx].inum, buffer, 0) < 0){
                snprintf(out->failure_reason, sizeof(out->failure_reason),
                          "LFS_Write returned -1 at write %d (file %s)", w, files[fidx].name);
                goto fail;
            }
            files[fidx].written = 1;
            files[fidx].pattern = pattern;

            int free_after_write = count_free_segments(&fs);
            if(free_after_write > free_before_write){
                auto_triggered += (free_after_write - free_before_write);
            }

            if((w + 1) % cfg->clean_interval == 0){
                SegmentSnapshot before_snap[LFS_MAX_SEGMENTS];
                SegmentSnapshot after_snap[LFS_MAX_SEGMENTS];
                int n_before, occ_b, free_b, active_b;
                int n_after, occ_a, free_a, active_a;

                if(capture_segment_snapshot(&fs, before_snap, &n_before, &occ_b, &free_b, &active_b) < 0){
                    snprintf(out->failure_reason, sizeof(out->failure_reason),
                              "capture_segment_snapshot (before) failed at write %d", w);
                    goto fail;
                }

                struct timespec t0, t1;
                clock_gettime(CLOCK_MONOTONIC, &t0);
                bench_instrument_mark_cleaning(1);
                int rc = LFS_Clean(&fs, cfg->policy);
                bench_instrument_mark_cleaning(0);
                clock_gettime(CLOCK_MONOTONIC, &t1);

                if(rc == 0){
                    double elapsed_ms = (t1.tv_sec - t0.tv_sec) * 1000.0
                                       + (t1.tv_nsec - t0.tv_nsec) / 1e6;
                    total_clean_ms += elapsed_ms;
                    clean_count++;

                    if(capture_segment_snapshot(&fs, after_snap, &n_after, &occ_a, &free_a, &active_a) < 0){
                        snprintf(out->failure_reason, sizeof(out->failure_reason),
                                  "capture_segment_snapshot (after) failed at write %d", w);
                        goto fail;
                    }

                    double sum_b = 0.0, sum_occ_b = 0.0;
                    for(int s = 0; s < n_before; s++){
                        sum_b += before_snap[s].utilization;
                        if(!before_snap[s].is_free){
                            sum_occ_b += before_snap[s].utilization;
                        }
                    }
                    sum_util_before += (n_before > 0) ? (sum_b / n_before) : 0.0;
                    sum_occ_util_before += (occ_b > 0) ? (sum_occ_b / occ_b) : 0.0;
                    util_before_samples++;

                    double sum_a = 0.0, sum_occ_a = 0.0;
                    for(int s = 0; s < n_after; s++){
                        sum_a += after_snap[s].utilization;
                        if(!after_snap[s].is_free){
                            sum_occ_a += after_snap[s].utilization;
                        }
                    }
                    sum_util_after += (n_after > 0) ? (sum_a / n_after) : 0.0;
                    sum_occ_util_after += (occ_a > 0) ? (sum_occ_a / occ_a) : 0.0;
                    util_after_samples++;

                    int flipped = -1, flip_count = 0;
                    for(int s = 0; s < n_before; s++){
                        if(!before_snap[s].is_free && after_snap[s].is_free){
                            flipped = s;
                            flip_count++;
                        }
                    }
                    if(flip_count == 1){
                        sum_victim_util += before_snap[flipped].utilization;
                        victim_samples++;
                    }
                }
                /* rc != 0 means no eligible segment yet -- expected early in
                 * a run before any segment has accumulated dead bytes, not a
                 * failure. We simply don't count it as a completed clean. */
            }
        }
    }

    {
        SegmentSnapshot final_snap[LFS_MAX_SEGMENTS];
        int n_final;
        if(capture_segment_snapshot(&fs, final_snap, &n_final, &occupied_final, &free_final, &active_final) < 0){
            snprintf(out->failure_reason, sizeof(out->failure_reason), "final capture_segment_snapshot failed");
            goto fail;
        }
    }

    /* Snapshot physical I/O counters here, before any data-integrity
     * verification runs. verify_files()/the reopen-and-reverify pass below
     * issue their own LFS_Read/LFS_Init pread calls that are not part of the
     * workload being measured; counting them would inflate write cost (and,
     * to a lesser extent, write amplification) with I/O that has nothing to
     * do with the cleaning policy under test. */
    BenchCounters workload_counters = *bench_instrument_counters();
    long long workload_blocks_relocated, workload_bytes_relocated;
    LFS_GetRelocationStats(&workload_blocks_relocated, &workload_bytes_relocated);

    if(verify_files(&fs, files, out) < 0){
        goto fail;
    }

    if(LFS_Close(&fs) < 0){
        snprintf(out->failure_reason, sizeof(out->failure_reason), "LFS_Close failed");
        goto fail;
    }

    {
        LFS_Handle_t fs2;
        memset(&fs2, 0, sizeof(fs2));
        if(LFS_Init(&fs2, (char *)cfg->image_path) < 0){
            snprintf(out->failure_reason, sizeof(out->failure_reason), "second LFS_Init (reopen) failed");
            goto fail;
        }
        if(verify_files(&fs2, files, out) < 0){
            LFS_Close(&fs2);
            goto fail;
        }
        if(LFS_Close(&fs2) < 0){
            snprintf(out->failure_reason, sizeof(out->failure_reason), "second LFS_Close (reopen) failed");
            goto fail;
        }
    }

    alarm(0);
    free(sequence);

    {
        const BenchCounters *c = &workload_counters;
        out->logical_bytes_total = c->logical_bytes_total;
        out->physical_bytes_total = c->physical_bytes_total;
        out->physical_bytes_read_total = c->physical_bytes_read_total;
        /* bytes_appended_normal / bytes_relocated_cleaning split physical
         * writes by WHEN they happened (outside vs. inside an LFS_Clean
         * call), so bytes_relocated_cleaning includes not just relocated
         * data blocks but also the inode/imap-fragment rewrites and
         * checkpoint sync segment_reclaim performs for the segment being
         * cleaned -- the full physical I/O cost of that cleaning operation.
         * blocks_relocated/the data-only byte count below are the ground-
         * truth subset of that cost attributable specifically to relocating
         * live data blocks (segment_reclaim's `pwrite(... LFS_BLOCK_SIZE
         * ...)` relocation copies, not its inode/imap rewrites). */
        out->bytes_appended_normal = c->physical_bytes_total - c->physical_bytes_during_clean;
        out->bytes_relocated_cleaning = c->physical_bytes_during_clean;
        out->blocks_relocated = workload_blocks_relocated;
        out->data_bytes_relocated = workload_bytes_relocated;
        out->write_amplification = (c->logical_bytes_total > 0)
            ? (double)c->physical_bytes_total / (double)c->logical_bytes_total : 0.0;
        out->write_cost = (c->logical_bytes_total > 0)
            ? (double)(c->physical_bytes_total + c->physical_bytes_read_total) / (double)c->logical_bytes_total
            : 0.0;
    }

    out->clean_call_count = clean_count;
    out->clean_call_count_auto_triggered = auto_triggered;
    out->total_clean_time_ms = total_clean_ms;
    out->avg_clean_time_ms = (clean_count > 0) ? (total_clean_ms / clean_count) : 0.0;
    out->avg_utilization_before_clean = (util_before_samples > 0) ? (sum_util_before / util_before_samples) : 0.0;
    out->avg_utilization_after_clean = (util_after_samples > 0) ? (sum_util_after / util_after_samples) : 0.0;
    out->avg_occupied_utilization_before_clean =
        (util_before_samples > 0) ? (sum_occ_util_before / util_before_samples) : 0.0;
    out->avg_occupied_utilization_after_clean =
        (util_after_samples > 0) ? (sum_occ_util_after / util_after_samples) : 0.0;
    out->avg_victim_utilization = (victim_samples > 0) ? (sum_victim_util / victim_samples) : 0.0;
    out->victim_utilization_samples = victim_samples;
    out->occupied_segments_final = occupied_final;
    out->free_segments_final = free_final;
    out->active_segment_final = active_final;
    out->success = 1;

    return 0;

fail:
    alarm(0);
    out->success = 0;
    out->clean_call_count = clean_count;
    out->clean_call_count_auto_triggered = auto_triggered;
    free(sequence);
    return 0;
}
