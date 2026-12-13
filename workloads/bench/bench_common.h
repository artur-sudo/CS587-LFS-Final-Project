#ifndef BENCH_COMMON_H
#define BENCH_COMMON_H

#include "lfs.h"
#include "lfs_impl.h"
#include <stdio.h>

#define BENCH_HOT_COUNT  (10)
#define BENCH_COLD_COUNT (90)
#define BENCH_FILE_COUNT (BENCH_HOT_COUNT + BENCH_COLD_COUNT)

typedef struct {
    char config_name[32];
    double hot_fraction;          /* 0.9, 0.7, 0.5, 0.3, 0.1 -- recorded for the CSV; the
                                    * sequence file already encodes its effect on file choice */
    int trial;
    unsigned int seed;            /* recorded for reproducibility; actual draws come from sequence_file */
    const char *sequence_file;    /* pre-generated file-index sequence shared by both policies */
    int total_writes;
    int clean_interval;           /* explicit LFS_Clean call every N writes */
    char policy;                  /* 'g' or 'c' */
    const char *image_path;
    const char *out_csv;
    int timeout_seconds;
    int verbose;
} TrialConfig;

typedef struct {
    /* identity */
    char config_name[32];
    char policy;
    int trial;
    unsigned int seed;
    int lfs_max_segments;             /* the -D value this binary was built with, always recorded */

    /* outcome */
    int success;                      /* 1 = completed + integrity verified, 0 = failed */
    char failure_reason[256];

    /* core metrics */
    long long logical_bytes_total;
    long long physical_bytes_total;
    long long physical_bytes_read_total;
    long long bytes_appended_normal;      /* physical bytes written outside any LFS_Clean call */
    long long bytes_relocated_cleaning;   /* physical bytes written during LFS_Clean (relocated data
                                            * blocks + rewritten inodes/imap fragments + checkpoint sync) */
    long long blocks_relocated;           /* ground truth count of live data blocks relocated,
                                            * from LFS_GetRelocationStats (not inferred from write size) */
    long long data_bytes_relocated;       /* ground truth bytes of relocated data blocks only
                                            * (blocks_relocated * LFS_BLOCK_SIZE); subset of
                                            * bytes_relocated_cleaning, which also includes metadata */
    double write_amplification;       /* physical_bytes_total / logical_bytes_total */
    double write_cost;                /* (physical_bytes_total + physical_bytes_read_total) / logical_bytes_total */

    int clean_call_count;
    int clean_call_count_auto_triggered; /* should be 0; >0 is flagged as contamination */
    double total_clean_time_ms;
    double avg_clean_time_ms;

    /* Utilization averaged over ALL segments 0..high_segment-1 (a free
     * segment counts as 0% utilized) -- reflects overall log occupancy. */
    double avg_utilization_before_clean;
    double avg_utilization_after_clean;
    /* Utilization averaged over only OCCUPIED (non-free) segments -- reflects
     * how full the segments that actually hold data are, independent of how
     * many segments happen to be free at the time. */
    double avg_occupied_utilization_before_clean;
    double avg_occupied_utilization_after_clean;
    double avg_victim_utilization;    /* mean pre-cleaning utilization of the segment chosen as victim */
    int victim_utilization_samples;   /* number of clean calls where exactly one segment flipped free */

    int occupied_segments_final;
    int free_segments_final;
    int active_segment_final;
} TrialResult;

typedef struct {
    int segment;
    int live_bytes;
    double utilization;   /* live_bytes / LFS_SEGMENT_SIZE */
    int is_free;
} SegmentSnapshot;

/* Captures every segment 0..high_segment-1's (live_bytes, utilization, free),
 * plus counts of occupied / free / active segments, at the moment it's called.
 * `out` must have room for at least handle->high_segment entries (<= LFS_MAX_SEGMENTS). */
int capture_segment_snapshot(LFS_Handle_t *fs, SegmentSnapshot *out, int *n,
                              int *occupied, int *free_segs, int *active_seg);

/* Generates a sequence of `count` file indices (0..BENCH_FILE_COUNT-1), where
 * index < BENCH_HOT_COUNT is "hot" and the rest "cold", drawing uniformly
 * within each group, with hot chosen with probability hot_fraction. Writes
 * the sequence as whitespace-separated integers to `path`. Uses rand_r seeded
 * only from `seed`, independent of any policy. */
int generate_sequence_file(const char *path, unsigned int seed, double hot_fraction,
                            int count);

/* Loads a sequence file written by generate_sequence_file into `out`, which
 * must have room for `count` ints. Returns 0 on success, -1 on error
 * (including a file that doesn't contain at least `count` entries). */
int load_sequence_file(const char *path, int *out, int count);

int run_trial(const TrialConfig *cfg, TrialResult *out);

void write_csv_header(FILE *f);
void write_csv_row(FILE *f, const TrialResult *r);

#endif /* BENCH_COMMON_H */
