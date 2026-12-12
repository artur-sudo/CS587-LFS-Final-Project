/* Student header for internal state for the implementation */

#define LFS_SEGMENT_SIZE (64*1024)
#define LFS_MAX_SEGMENTS (2048)

struct __LFS_Handle_t {

    int fd;
    LFS_Checkpoint_t checkpoint;
    int imap[4096];

    int alloc_offset;
    int write_clock;
    int high_segment;
    int segment_birth[LFS_MAX_SEGMENTS];
    char segment_free[LFS_MAX_SEGMENTS];
    int segment_recent_mod[LFS_MAX_SEGMENTS];
    int is_cleaning;

};
