#include "bench_common.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int capture_segment_snapshot(LFS_Handle_t *fs, SegmentSnapshot *out, int *n,
                              int *occupied, int *free_segs, int *active_seg){
    int active = (fs->alloc_offset - 1028) / LFS_SEGMENT_SIZE;
    int occ = 0, free_count = 0;

    for(int s = 0; s < fs->high_segment; s++){
        int live_bytes = 0;
        int birth = 0;
        out[s].segment = s;
        out[s].is_free = fs->segment_free[s];

        if(fs->segment_free[s]){
            out[s].live_bytes = 0;
            out[s].utilization = 0.0;
            free_count++;
            continue;
        }

        if(LFS_SegmentInfo(fs, s, &live_bytes, &birth) < 0){
            return -1;
        }
        out[s].live_bytes = live_bytes;
        out[s].utilization = (double)live_bytes / (double)LFS_SEGMENT_SIZE;
        occ++;
    }

    *n = fs->high_segment;
    *occupied = occ;
    *free_segs = free_count;
    *active_seg = active;
    return 0;
}

int generate_sequence_file(const char *path, unsigned int seed, double hot_fraction, int count){
    FILE *f = fopen(path, "w");
    if(!f){
        return -1;
    }

    unsigned int state = seed;
    for(int i = 0; i < count; i++){
        /* two draws per entry: which-group, then which-file-in-group --
         * matches rand_r's documented determinism, independent of policy */
        double group_draw = (double)rand_r(&state) / ((double)RAND_MAX + 1.0);
        int file_index;
        if(group_draw < hot_fraction){
            int pick = rand_r(&state) % BENCH_HOT_COUNT;
            file_index = pick;
        } else {
            int pick = rand_r(&state) % BENCH_COLD_COUNT;
            file_index = BENCH_HOT_COUNT + pick;
        }
        fprintf(f, "%d\n", file_index);
    }

    fclose(f);
    return 0;
}

int load_sequence_file(const char *path, int *out, int count){
    FILE *f = fopen(path, "r");
    if(!f){
        return -1;
    }
    for(int i = 0; i < count; i++){
        if(fscanf(f, "%d", &out[i]) != 1){
            fclose(f);
            return -1;
        }
    }
    fclose(f);
    return 0;
}

void write_csv_header(FILE *f){
    fprintf(f,
        "config_name,policy,trial,seed,lfs_max_segments,success,failure_reason,"
        "logical_bytes_total,physical_bytes_total,physical_bytes_read_total,"
        "bytes_appended_normal,bytes_relocated_cleaning,blocks_relocated,data_bytes_relocated,"
        "write_amplification,write_cost,"
        "clean_call_count,clean_call_count_auto_triggered,"
        "total_clean_time_ms,avg_clean_time_ms,"
        "avg_utilization_before_clean,avg_utilization_after_clean,"
        "avg_occupied_utilization_before_clean,avg_occupied_utilization_after_clean,"
        "avg_victim_utilization,victim_utilization_samples,"
        "occupied_segments_final,free_segments_final,active_segment_final\n");
}

void write_csv_row(FILE *f, const TrialResult *r){
    fprintf(f,
        "%s,%c,%d,%u,%d,%d,\"%s\","
        "%lld,%lld,%lld,"
        "%lld,%lld,%lld,%lld,"
        "%.6f,%.6f,"
        "%d,%d,"
        "%.6f,%.6f,"
        "%.6f,%.6f,"
        "%.6f,%.6f,"
        "%.6f,%d,"
        "%d,%d,%d\n",
        r->config_name, r->policy, r->trial, r->seed, r->lfs_max_segments, r->success, r->failure_reason,
        r->logical_bytes_total, r->physical_bytes_total, r->physical_bytes_read_total,
        r->bytes_appended_normal, r->bytes_relocated_cleaning, r->blocks_relocated, r->data_bytes_relocated,
        r->write_amplification, r->write_cost,
        r->clean_call_count, r->clean_call_count_auto_triggered,
        r->total_clean_time_ms, r->avg_clean_time_ms,
        r->avg_utilization_before_clean, r->avg_utilization_after_clean,
        r->avg_occupied_utilization_before_clean, r->avg_occupied_utilization_after_clean,
        r->avg_victim_utilization, r->victim_utilization_samples,
        r->occupied_segments_final, r->free_segments_final, r->active_segment_final);
}
