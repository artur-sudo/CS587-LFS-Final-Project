#include "bench_instrument.h"
#include "lfs.h"

#include <sys/types.h>
#include <unistd.h>

static BenchCounters g_counters;
static int g_in_cleaning = 0;

/* Provided by the linker for the real syscalls, via -Wl,--wrap=pwrite,--wrap=pread */
extern ssize_t __real_pwrite(int fd, const void *buf, size_t count, off_t offset);
extern ssize_t __real_pread(int fd, void *buf, size_t count, off_t offset);

void bench_instrument_reset(void){
    g_counters.physical_bytes_total = 0;
    g_counters.physical_bytes_during_clean = 0;
    g_counters.physical_write_calls_total = 0;
    g_counters.physical_write_calls_during_clean = 0;
    g_counters.physical_bytes_read_total = 0;
    g_counters.logical_bytes_total = 0;
    g_in_cleaning = 0;
}

void bench_instrument_mark_cleaning(int cleaning){
    g_in_cleaning = cleaning;
}

void bench_instrument_begin_logical_write(size_t n){
    g_counters.logical_bytes_total += (long long)n;
}

const BenchCounters *bench_instrument_counters(void){
    return &g_counters;
}

ssize_t __wrap_pwrite(int fd, const void *buf, size_t count, off_t offset){
    ssize_t ret = __real_pwrite(fd, buf, count, offset);
    if(ret > 0){
        g_counters.physical_bytes_total += ret;
        g_counters.physical_write_calls_total += 1;
        if(g_in_cleaning){
            g_counters.physical_bytes_during_clean += ret;
            g_counters.physical_write_calls_during_clean += 1;
        }
    }
    return ret;
}

ssize_t __wrap_pread(int fd, void *buf, size_t count, off_t offset){
    ssize_t ret = __real_pread(fd, buf, count, offset);
    if(ret > 0){
        g_counters.physical_bytes_read_total += ret;
    }
    return ret;
}
