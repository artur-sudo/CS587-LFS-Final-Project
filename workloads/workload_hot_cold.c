//#include "lfs.h"
//#include <stdio.h>
//#include <string.h>
//
//#define BLOCK_SIZE 4096
//
//int main(void) {
//  LFS_Handle_t *handle;
//
//  // Initialize filesystem
//  if (LFS_Init("hot_cold.img", &handle) == -1) {
//    perror("LFS_Init");
//    return 1;
//  }
//
//  // Create files
//  LFS_Creat(handle, 0, "hot_1", LFS_REGULAR_FILE);
//  LFS_Creat(handle, 0, "hot_2", LFS_REGULAR_FILE);
//  LFS_Creat(handle, 0, "cold_1", LFS_REGULAR_FILE);
//  LFS_Creat(handle, 0, "cold_2", LFS_REGULAR_FILE);
//
//  char data[BLOCK_SIZE];
//
//  // Initialize all files
//  memset(data, 'A', BLOCK_SIZE);
//
//  // You will need the inode numbers returned or looked up
//  // using your filesystem's public API.
//
//  // Repeatedly overwrite hot files
//  for (int i = 0; i < 30; i++) {
//    memset(data, 'B' + (i % 20), BLOCK_SIZE);
//
//    // LFS_Write(handle, hot_1_inum, 0, data);
//    // LFS_Write(handle, hot_2_inum, 0, data);
//  }
//
//  // Invoke cleaner
//  // LFS_Clean(handle, victim_segment);
//
//  // Verify file contents using LFS_Read()
//
//  LFS_Close(handle);
//  return 0;
//}
//
////////////////////////////////////////////
//
//
//


#include "lfs.h"
#include "lfs_impl.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define NUM_HOT  3
#define NUM_COLD 6
#define NUM_TEMP 3

#define HOT_UPDATES  12
#define TEMP_UPDATES 4

#define SEGMENT_BASE 1028

typedef struct {
  char name[28];
  int inum;
  int expected_tag;
} TestFile;


// Generate deterministic block contents.
static void fill_block(char *buffer, int tag) {
  for (int i = 0; i < LFS_BLOCK_SIZE; i++) {
    buffer[i] = (char)((tag * 31 + i * 7) & 0xff);
  }
}


// Create a file in the root directory.
static int create_file(LFS_Handle_t *h, TestFile *file,
                       const char *name) {
  strcpy(file->name, name);

  if (LFS_Creat(h, 0, LFS_REGULAR_FILE, file->name) != 0) {
    fprintf(stderr, "Failed to create %s\n", name);
    return -1;
  }

  file->inum = LFS_Lookup(h, 0, file->name);

  if (file->inum < 0) {
    fprintf(stderr, "Failed to look up %s\n", name);
    return -1;
  }

  file->expected_tag = -1;
  return 0;
}


// Write a new version of a file.
static int update_file(LFS_Handle_t *h, TestFile *file, int tag) {
  char buffer[LFS_BLOCK_SIZE];

  fill_block(buffer, tag);

  if (LFS_Write(h, file->inum, buffer, 0) != 0) {
    fprintf(stderr, "Failed to write %s\n", file->name);
    return -1;
  }

  file->expected_tag = tag;
  return 0;
}


// Verify that a file contains its latest expected version.
static int verify_file(LFS_Handle_t *h, TestFile *file) {
  char actual[LFS_BLOCK_SIZE];
  char expected[LFS_BLOCK_SIZE];

  fill_block(expected, file->expected_tag);

  if (LFS_Read(h, file->inum, actual, 0) != 0) {
    fprintf(stderr, "Read failed: %s\n", file->name);
    return -1;
  }

  if (memcmp(actual, expected, LFS_BLOCK_SIZE) != 0) {
    fprintf(stderr, "Data mismatch: %s\n", file->name);
    return -1;
  }

  return 0;
}


// Print live bytes and utilization for each segment.
static void print_segments(LFS_Handle_t *h) {
  printf("\n--- Segment Statistics ---\n");

  int active = (h->alloc_offset - SEGMENT_BASE)
               / LFS_SEGMENT_SIZE;

  for (int s = 0; s < h->high_segment; s++) {
    int live_bytes;
    int birth;

    if (h->segment_free[s]) {
      printf("Segment %d: FREE\n", s);
      continue;
    }

    if (LFS_SegmentInfo(h, s, &live_bytes, &birth) != 0) {
      continue;
    }

    double utilization =
      100.0 * live_bytes / LFS_SEGMENT_SIZE;

    printf("Segment %d: live=%d bytes, "
           "utilization=%.1f%%, birth=%d",
           s, live_bytes, utilization, birth);

    if (s == active) {
      printf(" [ACTIVE]");
    }

    printf("\n");
  }
}


// Select a victim using greedy or cost-benefit.
static int select_victim(LFS_Handle_t *h, int cost_benefit) {
  int active = (h->alloc_offset - SEGMENT_BASE)
               / LFS_SEGMENT_SIZE;

  int best_segment = -1;
  double best_score = -1.0;

  int lowest_live = 0x7fffffff;

  for (int s = 0; s < h->high_segment; s++) {

    // Never clean the active or already-free segment.
    if (s == active || h->segment_free[s]) {
      continue;
    }

    int live_bytes;
    int birth;

    if (LFS_SegmentInfo(h, s, &live_bytes, &birth) != 0) {
      continue;
    }

    if (!cost_benefit) {
      // Greedy: choose the segment with the least live data.
      if (live_bytes < lowest_live) {
        lowest_live = live_bytes;
        best_segment = s;
      }
    } else {
      // Cost-benefit: favor low utilization and older segments.
      double utilization =
        (double)live_bytes / LFS_SEGMENT_SIZE;

      double age = (double)(h->write_clock - birth);

      double score =
        ((1.0 - utilization) * age)
        / (1.0 + utilization);

      if (score > best_score) {
        best_score = score;
        best_segment = s;
      }
    }
  }

  return best_segment;
}


int main(int argc, char **argv) {

  if (argc != 2 ||
      (strcmp(argv[1], "greedy") != 0 &&
       strcmp(argv[1], "cb") != 0)) {

    printf("Usage: %s greedy|cb\n", argv[0]);
    return 1;
  }

  int use_cb = (strcmp(argv[1], "cb") == 0);

  const char *image = use_cb
                      ? "workload_cb.img"
                      : "workload_greedy.img";

  // Start from a fresh filesystem image.
  remove(image);

  LFS_Handle_t h;

  if (LFS_Init(&h, (char *)image) != 0) {
    fprintf(stderr, "LFS_Init failed\n");
    return 1;
  }

  TestFile hot[NUM_HOT];
  TestFile cold[NUM_COLD];
  TestFile temp[NUM_TEMP];

  int failed = 0;

  // --------------------------------------------------
  // PHASE 1: Create files.
  // --------------------------------------------------

  printf("\nPHASE 1: Creating files\n");

  for (int i = 0; i < NUM_HOT; i++) {
    char name[28];
    snprintf(name, sizeof(name), "hot%d", i);

    if (create_file(&h, &hot[i], name) != 0)
      failed = 1;
  }

  for (int i = 0; i < NUM_COLD; i++) {
    char name[28];
    snprintf(name, sizeof(name), "cold%d", i);

    if (create_file(&h, &cold[i], name) != 0)
      failed = 1;
  }

  for (int i = 0; i < NUM_TEMP; i++) {
    char name[28];
    snprintf(name, sizeof(name), "temp%d", i);

    if (create_file(&h, &temp[i], name) != 0)
      failed = 1;
  }

  if (failed) goto cleanup;

  // --------------------------------------------------
  // PHASE 2: Initial population.
  // --------------------------------------------------

  printf("PHASE 2: Initial writes\n");

  for (int i = 0; i < NUM_HOT; i++) {
    if (update_file(&h, &hot[i], 100 + i) != 0)
      failed = 1;
  }

  for (int i = 0; i < NUM_COLD; i++) {
    if (update_file(&h, &cold[i], 200 + i) != 0)
      failed = 1;
  }

  for (int i = 0; i < NUM_TEMP; i++) {
    if (update_file(&h, &temp[i], 300 + i) != 0)
      failed = 1;
  }

  if (failed) goto cleanup;

  // --------------------------------------------------
  // PHASE 3: Hot file overwrites.
  // --------------------------------------------------

  printf("PHASE 3: Overwriting hot files\n");

  for (int round = 0; round < HOT_UPDATES; round++) {
    for (int i = 0; i < NUM_HOT; i++) {
      int tag = 1000 + round * NUM_HOT + i;

      if (update_file(&h, &hot[i], tag) != 0)
        failed = 1;
    }
  }

  if (failed) goto cleanup;

  // --------------------------------------------------
  // PHASE 4: Temporary file overwrites.
  // --------------------------------------------------

  printf("PHASE 4: Overwriting temporary files\n");

  for (int round = 0; round < TEMP_UPDATES; round++) {
    for (int i = 0; i < NUM_TEMP; i++) {
      int tag = 2000 + round * NUM_TEMP + i;

      if (update_file(&h, &temp[i], tag) != 0)
        failed = 1;
    }
  }

  if (failed) goto cleanup;

  // --------------------------------------------------
  // PHASE 5: Delete temporary files.
  // --------------------------------------------------

  printf("PHASE 5: Deleting temporary files\n");

  for (int i = 0; i < NUM_TEMP; i++) {
    if (LFS_Unlink(&h, 0, temp[i].name) != 0) {
      fprintf(stderr, "Unlink failed: %s\n",
              temp[i].name);
      failed = 1;
    }
  }

  if (failed) goto cleanup;

  // --------------------------------------------------
  // PHASE 6: Print segment information.
  // --------------------------------------------------

  printf("\nPHASE 6: Before cleaning\n");
  print_segments(&h);

  // --------------------------------------------------
  // PHASE 7: Select victim and clean.
  // --------------------------------------------------

  printf("\nPHASE 7: Victim selection\n");

  int victim = select_victim(&h, use_cb);

  if (victim == -1) {
    printf("No eligible victim segment found.\n");
    goto cleanup;
  }

  int before_live;
  int birth;

  LFS_SegmentInfo(&h, victim, &before_live, &birth);

  printf("Policy: %s\n",
         use_cb ? "Cost-benefit" : "Greedy");

  printf("Selected victim: Segment %d\n", victim);
  printf("Live bytes before cleaning: %d\n", before_live);

  if (LFS_Clean(&h, victim) != 0) {
    fprintf(stderr, "LFS_Clean failed\n");
    failed = 1;
    goto cleanup;
  }

  printf("Cleaning completed successfully.\n");

  // --------------------------------------------------
  // PHASE 8: Verify surviving files.
  // --------------------------------------------------

  printf("\nPHASE 8: Verifying files\n");

  for (int i = 0; i < NUM_HOT; i++) {
    if (verify_file(&h, &hot[i]) != 0)
      failed = 1;
  }

  for (int i = 0; i < NUM_COLD; i++) {
    if (verify_file(&h, &cold[i]) != 0)
      failed = 1;
  }

  // Deleted files should no longer be found.
  for (int i = 0; i < NUM_TEMP; i++) {
    if (LFS_Lookup(&h, 0, temp[i].name) != -1) {
      fprintf(stderr, "Deleted file still exists: %s\n",
              temp[i].name);
      failed = 1;
    }
  }

  if (!failed) {
    printf("All surviving files verified successfully.\n");
    printf("Deleted files verified successfully.\n");
  }

  // --------------------------------------------------
  // PHASE 9: Print final segment information.
  // --------------------------------------------------

  printf("\nPHASE 9: After cleaning\n");
  print_segments(&h);

  cleanup:

  if (LFS_Close(&h) != 0) {
    fprintf(stderr, "LFS_Close failed\n");
    failed = 1;
  }

  printf("\nWorkload result: %s\n",
         failed ? "FAILED" : "PASSED");

  return failed ? 1 : 0;
}
