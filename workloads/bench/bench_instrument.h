/* Observes every pwrite/pread lfs_impl.c issues, from outside, via GNU ld's
 * --wrap=pwrite,--wrap=pread. No call site in lfs_impl.c is touched. */
#ifndef BENCH_INSTRUMENT_H
#define BENCH_INSTRUMENT_H

#include <stddef.h>

typedef struct {
    long long physical_bytes_total;           /* sum of all wrapped pwrite sizes */
    long long physical_bytes_during_clean;    /* subset of total, attributed to relocation */
    long long physical_write_calls_total;
    long long physical_write_calls_during_clean;
    long long physical_bytes_read_total;      /* sum of all wrapped pread sizes (for write cost) */
    long long logical_bytes_total;            /* bytes the workload driver asked LFS_Write to write
                                                * (application data only -- see begin_logical_write) */
} BenchCounters;

void bench_instrument_reset(void);

/* Bracket every explicit LFS_Clean call with mark_cleaning(1) / mark_cleaning(0)
 * so wrapped pwrite/pread calls made during that window are attributed to
 * cleaning rather than normal log appends. */
void bench_instrument_mark_cleaning(int cleaning);

/* Call immediately before each workload LFS_Write call. */
void bench_instrument_begin_logical_write(size_t n);

const BenchCounters *bench_instrument_counters(void);

#endif /* BENCH_INSTRUMENT_H */
