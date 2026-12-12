/* Skeleton file for implementing the on-disk LFS image */

#include "lfs.h"
#include "lfs_impl.h"
#include <fcntl.h>
#include <unistd.h>
#include <string.h>
#include <errno.h>
#include <float.h>

// Could change this anytime since < 1028 is the checkpoint
#define LFS_SEGMENT_BASE (1028)
#define START_CLEANING (0.90)
#define STOP_CLEANING (0.80)

// Policy used by segment_alloc's internal auto-clean safety net. Defaults to
// 'g' so existing behavior (and all pytest cases) is unchanged; experimental
// harnesses may call LFS_SetAutoCleanPolicy to match whichever policy they
// are currently measuring, so the auto-trigger (if it ever fires) does not
// silently inject the other policy's behavior into a run.
static char g_auto_clean_policy = 'g';

void LFS_SetAutoCleanPolicy(char policy){
    g_auto_clean_policy = policy;
}

static int segment_index_of(int offset){
    return (offset - LFS_SEGMENT_BASE) / LFS_SEGMENT_SIZE;
}

static void segment_bounds(int segmentNumber, int *start, int *end){
    *start = LFS_SEGMENT_BASE + segmentNumber * LFS_SEGMENT_SIZE;
    *end = *start + LFS_SEGMENT_SIZE;
}

int getAvailableSegments(LFS_Handle_t *handle){
    int unusedSegments = LFS_MAX_SEGMENTS - handle->high_segment;
    int freeSegments = 0;
    for(int i = 0; i < handle->high_segment; i++){
        if(handle->segment_free[i]){
            freeSegments++;
        }
    }
    return freeSegments + unusedSegments;
}

static int find_free_segment(LFS_Handle_t *handle){
    for(int i = 0; i < handle->high_segment; i++){
        if(handle->segment_free[i]){
            return i;
        }
    }
    return -1;
}

static void update_segment_recent_modification(LFS_Handle_t *handle, int offset){
    int segment = segment_index_of(offset);
    if(segment < 0 || segment >= LFS_MAX_SEGMENTS){
        return;
    }
    //TODO: depends on how we often we want to update clock
    // This here is per write.
    handle->write_clock++;
    handle->segment_recent_mod[segment] = handle->write_clock;
}

static int segment_alloc(LFS_Handle_t *handle, int size){
    int seg, segStart, segEnd;

    seg = segment_index_of(handle->alloc_offset);
    segment_bounds(seg, &segStart, &segEnd);

    if(!handle->is_cleaning){
        int available = getAvailableSegments(handle);
        long double percentage = 1.0L - ((long double)available / LFS_MAX_SEGMENTS);

        if(percentage >= START_CLEANING){
            while(percentage > STOP_CLEANING){
                if(LFS_Clean(handle, g_auto_clean_policy) == -1){
                    return -1;
                }
                available = getAvailableSegments(handle);
                percentage = 1.0L - ((long double)available / LFS_MAX_SEGMENTS);
            }
        }
    }

    if(handle->alloc_offset + size > segEnd){
        int newSeg = find_free_segment(handle);
        if(newSeg == -1){
            if (handle->high_segment >= LFS_MAX_SEGMENTS) {
                return -1;
            }
            newSeg = handle->high_segment++;
        }



        handle->segment_free[newSeg] = 0;
        // TODO: this clock update is per segment allocated
//        handle->segment_birth[newSeg] = ++handle->write_clock;
        segment_bounds(newSeg, &segStart, &segEnd);
        //TODO may need to check this for correctness
        handle->alloc_offset = segStart;
    }

    int offset = handle->alloc_offset;
    handle->alloc_offset += size;
    if(handle->alloc_offset > handle->checkpoint.loglen){
        handle->checkpoint.loglen = handle->alloc_offset;
    }
    return offset;
}


static int lfs_append_imap_fragment(LFS_Handle_t *handle, int fragmentIndex, LFS_InodeMapEntry_t entry){

    int offset = segment_alloc(handle, sizeof(LFS_InodeMapEntry_t));
    if(offset == -1){
        return -1;
    }
    ssize_t t = pwrite(handle->fd, entry, sizeof(LFS_InodeMapEntry_t), offset);
    if(t != sizeof(LFS_InodeMapEntry_t)){
        return -1;
    }
    update_segment_recent_modification(handle, offset);
    handle->checkpoint.imapents[fragmentIndex] = offset;
    return 0;
}


static int lfs_append_inode(LFS_Handle_t *handle, int inum, LFS_Inode_t *inode){
    int offset = segment_alloc(handle, sizeof(LFS_Inode_t));
    if(offset == -1){
        return -1;
    }
    ssize_t t = pwrite(handle->fd, inode, sizeof(LFS_Inode_t), offset);
    if(t != sizeof(LFS_Inode_t)){
        return -1;
    }
    update_segment_recent_modification(handle, offset);
    handle->imap[inum] = offset;

    int fragmentIndex = inum / 16;
    int entryIndex = inum % 16;
    LFS_InodeMapEntry_t entry;
    int fragmentOffset = handle->checkpoint.imapents[fragmentIndex];
    if(fragmentOffset == -1){
        for(int i = 0; i < 16; i++){
            entry[i] = -1;
        }
    }else{
        t = pread(handle->fd, &entry, sizeof(entry), fragmentOffset);
        if(t != sizeof(entry)){
            return -1;
        }
    }
    entry[entryIndex] = offset;

    return lfs_append_imap_fragment(handle, fragmentIndex, entry);
}

int LFS_Init(LFS_Handle_t *handle, char *filename){

    int fd = open(filename, O_RDWR);
    ssize_t t;

    // Branch for file creation
    if(fd == -1){

        // Creating the file
        fd = open(filename, O_RDWR | O_CREAT, 0666);

        if(errno != ENOENT){
            return -1;
        }

        handle->fd = fd;

        // Initializing checkpoint values
        LFS_Checkpoint_t checkpoint;
        checkpoint.loglen = 5252;
        for(int i = 0; i < 256; i++){
            checkpoint.imapents[i] = -1;
        }

        checkpoint.imapents[0] = 5188;

        // Creating the directory and directory entries
        LFS_DirBlock_t rootDirectory;

        // Initializing and setting inode values
        memset(&rootDirectory, 0, sizeof(rootDirectory));
        for(int i = 0; i < 128; i++){
            rootDirectory.entries[i].inum = -1;
        }

        // Creating . and ..
        strcpy(rootDirectory.entries[0].name, ".");
        rootDirectory.entries[0].inum = 0;
        strcpy(rootDirectory.entries[1].name, "..");
        rootDirectory.entries[1].inum = 0;

        LFS_Inode_t rootInode;
        rootInode.len = LFS_BLOCK_SIZE;
        rootInode.type = LFS_DIRECTORY;

        // Initializing and setting block addresses
        for(int i = 0; i < 14; i++){
            rootInode.blockaddr[i] = -1;
        }
        rootInode.blockaddr[0] = 1028;

        // Initializing and setting inode addresses in imap fragment
        LFS_InodeMapEntry_t rootFragment;
        for(int i = 0; i < 16; i++){
            rootFragment[i] = -1;
        }
        rootFragment[0] = 5124;

        // Writing everything to the log
        t = pwrite(fd, &rootDirectory, sizeof(rootDirectory),1028);
        if(t != sizeof(rootDirectory)){
            return -1;
        }
        t = pwrite(fd, &rootInode, sizeof(rootInode),5124);
        if(t != sizeof(rootInode)){
            return -1;
        }
        t = pwrite(fd, &rootFragment, sizeof(rootFragment),5188);
        if(t != sizeof(rootFragment)){
            return -1;
        }
        t = pwrite(fd, &checkpoint, sizeof(checkpoint),0);
        if(t != sizeof(checkpoint)){
            return -1;
        }

        fsync(fd);

        // Initializing and setting inode addresses in imap
        for(int i = 0; i < 4096; i++){
            handle->imap[i] = -1;
        }
        handle->imap[0] = 5124;
        handle->checkpoint = checkpoint;


        handle->alloc_offset = checkpoint.loglen;
        handle->write_clock = 1;
        handle->high_segment = 1;
        memset(handle->segment_free, 0, sizeof(handle->segment_free));
        memset(handle->segment_birth, 0, sizeof(handle->segment_birth));
        handle->segment_birth[0] = 1;
        memset(handle->segment_recent_mod, 0,
               sizeof(handle->segment_recent_mod));
        handle->segment_recent_mod[0] = handle->write_clock;

        return 0;

    }else{
        // Branch for file opening
        handle->fd = fd;

        // Initializing checkpoint values
        LFS_Checkpoint_t checkpoint;
        for(int i = 0; i < 256; i++){
            checkpoint.imapents[i] = -1;
        }


        t = pread(handle->fd, &checkpoint, sizeof(checkpoint), 0);
        if(t != sizeof(checkpoint)){
            return -1;
        }
        handle->checkpoint = checkpoint;

        if(handle->checkpoint.loglen < 5252){
            return -1;
        }

        // Initializing and setting inode addresses in imap
        for(int i = 0; i < 4096; i++){
            handle->imap[i] = -1;
        }

        // Retrieve imap fragments
        for(int i = 0; i < 256; i++){
            int fragmentOffset = checkpoint.imapents[i];

            if(fragmentOffset == -1){
                continue;
            }

            if( fragmentOffset >= 0 &&  fragmentOffset < 1028 ||
                fragmentOffset > checkpoint.loglen - (int)sizeof(LFS_InodeMapEntry_t)){
                close(fd);
                return -1;
            }

            LFS_InodeMapEntry_t imapFragment;

            ssize_t n = pread(fd,imapFragment,sizeof(imapFragment), fragmentOffset);
            if(n != sizeof(imapFragment)){
                return -1;
            }
            // Filling in imap found in handle
            for(int j = 0; j < 16; j++){
                handle->imap[i * 16 + j] = imapFragment[j];
            }
        }


        handle->alloc_offset = handle->checkpoint.loglen;
        handle->high_segment = segment_index_of(handle->checkpoint.loglen - 1) + 1;
        if(handle->high_segment < 1){
            handle->high_segment = 1;
        }
        memset(handle->segment_free, 0, sizeof(handle->segment_free));
        // TODO: Review
        //  assumption is that this is actual age (assigning age)
        for(int i = 0; i < handle->high_segment; i++){
            handle->segment_birth[i] = i + 1;
        }
        handle->write_clock = handle->high_segment;
        // TODO: may cause issues since we have no definitive
        //  time for the segments in the log.
        //  May need ot prefill recent access times with x value
        memset(handle->segment_recent_mod, 0,
               sizeof(handle->segment_recent_mod));

        return 0;
    }
    return -1; // Return 0 for success when implemented
}

int LFS_Lookup(LFS_Handle_t *handle, int pinum, char *name){

    if(pinum < 0 || pinum >= 4096){
        return -1;
    }

    int inodeOffset = handle->imap[pinum];

    if(inodeOffset == -1){
        return -1;
    }


    LFS_Inode_t inode;
    ssize_t t = pread(handle->fd, &inode, sizeof(inode), inodeOffset);
    if(t != sizeof(inode)){
        return -1;
    }
    if(inode.type == LFS_REGULAR_FILE){
        return -1;
    }

    // Look through inode blocks
    for(int i = 0; i < 14; i++){
        if(inode.blockaddr[i] == -1){
            continue;
        }
        LFS_DirBlock_t directory;
        ssize_t n = pread(handle->fd, &directory, sizeof(directory), inode.blockaddr[i]);
        if(n != sizeof(directory)){
            return -1;
        }

        // Look through directory entries per block
        for(int j = 0; j < 128; j++){
            if(directory.entries[j].inum == -1){
                continue;
            }
            int comparison = strcmp(directory.entries[j].name, name);
            if(comparison == 0){
                return directory.entries[j].inum;
            }
        }
    }
    return -1; // Return 0 for success when implemented
}

int LFS_Stat(LFS_Handle_t *handle, int inum, int *type, int *size){

    if(inum < 0 || inum >= 4096){
        return -1;
    }

    LFS_Inode_t inode;
    int inodeOffset = handle->imap[inum];

    if(inodeOffset == -1){
        return -1;
    }

    ssize_t t = pread(handle->fd, &inode, sizeof(inode), inodeOffset);
    if(t != sizeof(inode)){
        return -1;
    }

    *type = inode.type;
    *size = inode.len;

    return 0;
}

int LFS_Write(LFS_Handle_t *handle, int inum, char *buffer, int block){
    if (inum < 0 || inum >= 4096) {
        return -1;
    }
    if (block < 0 || block >= 14) {
        return -1;
    }

    LFS_Inode_t inode;
    int inodeOffset = handle->imap[inum];
    if(inodeOffset == -1){
        return -1;
    }

    // Read existing inode
    ssize_t t;
    t = pread(handle->fd, &inode, sizeof(inode), inodeOffset);
    if(t != sizeof(inode)){
        return -1;
    }

    if(inode.type == LFS_DIRECTORY){
        return -1;
    }

    LFS_Inode_t newInode = inode;
    int totalOffset = segment_alloc(handle, LFS_BLOCK_SIZE);
    if(totalOffset == -1){
        return -1;
    }
    newInode.blockaddr[block] = totalOffset;

    // Update the file size
    if((block + 1) * LFS_BLOCK_SIZE > newInode.len){
        newInode.len = (block + 1) * LFS_BLOCK_SIZE;
    }

    // Append data to end of log
    t = pwrite(handle->fd, buffer, LFS_BLOCK_SIZE, totalOffset);
    if(t != LFS_BLOCK_SIZE){
        return -1;
    }
    update_segment_recent_modification(handle, totalOffset);

    int segment = segment_index_of(totalOffset);

    // Append updated inode (and its imap fragment) to the log
    if(lfs_append_inode(handle, inum, &newInode) == -1){
        return -1;
    }

    fsync(handle->fd);

    return 0;
}

int LFS_Read(LFS_Handle_t *handle, int inum, char *buffer, int block){
    if(inum < 0 || inum >= 4096){
        return -1;
    }

    if(block < 0 || block >= 14){
        return -1;
    }

    LFS_Inode_t inode;
    int inodeOffset = handle->imap[inum];
    ssize_t t;

    if(inodeOffset == -1){
        return -1;
    }

    t = pread(handle->fd, &inode, sizeof(inode), inodeOffset);
    if(t != sizeof(inode)){
        return -1;
    }

    if(block * LFS_BLOCK_SIZE >= inode.len){
        return -1;
    }

    if(inode.blockaddr[block] == -1){
        memset(buffer, 0, LFS_BLOCK_SIZE);
        return 0;
    }

    t = pread(handle->fd, buffer, LFS_BLOCK_SIZE, inode.blockaddr[block]);
    if(t != LFS_BLOCK_SIZE){
        return -1;
    }

    return 0;
}

int LFS_Creat(LFS_Handle_t *handle, int pinum, int type, char *name){

    if(pinum < 0 || pinum >= 4096){
        return -1;
    }

    int pInodeOffset = handle->imap[pinum];
    if(pInodeOffset == -1){
        return -1;
    }

    if(strlen(name) > 27){
        return -1;
    }

    LFS_Inode_t pInode;
    ssize_t t;

    // Read and load the parent inode
    t = pread(handle->fd, &pInode, sizeof(pInode), pInodeOffset);
    if(t != sizeof(pInode)){
        return -1;
    }
    // Check if the parent inode is a directory
    if(pInode.type == LFS_REGULAR_FILE){
        return -1;
    }

    // Scan every existing directory block for a requested name
    // remembering first free slot and first unused block
    int objectInum = -1;
    int blockIndex = -1;
    int directoryIndex = -1;
    int unavailableBlockIndex = -1;
    LFS_DirBlock_t directoryBlock;
    // Loop through all blocks
    for(int i = 0; i < 14; i++){
        if(pInode.blockaddr[i] == -1){
            if(unavailableBlockIndex == -1){
                unavailableBlockIndex = i;
            }
            continue;
        }
        LFS_DirBlock_t directory;
        t = pread(handle->fd, &directory, sizeof(directory), pInode.blockaddr[i]);
        if(t != sizeof(directory)){
            return -1;
        }
        // Loop through all directory entries
        for(int j = 0; j < 128; j++){
            // Save first found free slot
            if(directory.entries[j].inum == -1){
                if(blockIndex == -1){
                    blockIndex = i;
                    directoryIndex = j;
                    directoryBlock = directory;
                }
                continue;
            }
            // Check whether requested name exists
            if(strcmp(directory.entries[j].name, name) == 0){
                objectInum = directory.entries[j].inum;
                break;
            }
        }
        if(objectInum != -1){
            break;
        }
    }

    if(objectInum != -1){
        return 0;
    }

    // If no free slot in existing blocks, allocate a new directory block.
    if(blockIndex == -1){
        // If no space, return failure
        if(unavailableBlockIndex == -1){
            return -1;
        }
        blockIndex = unavailableBlockIndex;
        memset(&directoryBlock, 0, sizeof(directoryBlock));

        // Initialize block entries
        for(int j = 0; j < 128; j++){
            directoryBlock.entries[j].inum = -1;
        }
        directoryIndex = 0;
    }

    // Loop through entire imap to find first available inode for
    // created object
    int imapIndex = -1;
    for(int i = 0; i < 4096; i++){
        if(handle->imap[i] == -1){
            imapIndex = i;
            break;
        }
    }
    if(imapIndex == -1){
        return -1;
    }

    // Fill the Dir_Ent the name and inum field
    strcpy(directoryBlock.entries[directoryIndex].name, name);
    directoryBlock.entries[directoryIndex].inum = imapIndex;
    int inum = imapIndex;

    // Creating the new inode accordingly
    LFS_Inode_t newInode;
    newInode.type = type;
    if(type == LFS_REGULAR_FILE){
        newInode.len = 0;
        for(int i = 0; i < 14; i++){
            newInode.blockaddr[i] = -1;
        }
    }else if(type == LFS_DIRECTORY){

        // Initialize new directory's first block
        LFS_DirBlock_t newDirectory;
        memset(&newDirectory, 0, sizeof(newDirectory));
        for(int i = 0; i < 128; i++){
            newDirectory.entries[i].inum = -1;
        }
        strcpy(newDirectory.entries[0].name, ".");
        newDirectory.entries[0].inum = inum;
        strcpy(newDirectory.entries[1].name, "..");
        newDirectory.entries[1].inum = pinum;

        newInode.len = LFS_BLOCK_SIZE;
        for(int i = 0; i < 14; i++){
            newInode.blockaddr[i] = -1;
        }

        // Append directory data block to end of log
        int newDirectoryOffset = segment_alloc(handle, sizeof(newDirectory));
        if(newDirectoryOffset == -1){
            return -1;
        }
        t = pwrite(handle->fd, &newDirectory, sizeof(newDirectory), newDirectoryOffset);
        if(t != sizeof(newDirectory)){
            return -1;
        }
        update_segment_recent_modification(handle, newDirectoryOffset);
        newInode.blockaddr[0] = newDirectoryOffset;
    }

    // Append new inode (and its imap fragment) to the log
    if(lfs_append_inode(handle, inum, &newInode) == -1){
        return -1;
    }

    // Append modified parent data block to log
    int newParentDataOffset = segment_alloc(handle, sizeof(directoryBlock));
    if(newParentDataOffset == -1){
        return -1;
    }
    t = pwrite(handle->fd, &directoryBlock, sizeof(directoryBlock), newParentDataOffset);
    if(t != sizeof(directoryBlock)){
        return -1;
    }
    update_segment_recent_modification(handle, newParentDataOffset);

    pInode.blockaddr[blockIndex] = newParentDataOffset;
    unsigned int newLen = (unsigned int)(blockIndex + 1) * LFS_BLOCK_SIZE;
    if(newLen > pInode.len){
        pInode.len = newLen;
    }

    // Append modified parent inode (and its imap fragment) to the log
    if(lfs_append_inode(handle, pinum, &pInode) == -1){
        return -1;
    }

    return 0;
}

int LFS_Unlink(LFS_Handle_t *handle, int pinum, char *name){
    ssize_t t;

    if(pinum < 0 || pinum >= 4096){
        return -1;
    }

    int pInodeOffset = handle->imap[pinum];
    if(pInodeOffset == -1){
        return -1;
    }
    LFS_Inode_t pInode;
    t = pread(handle->fd, &pInode, sizeof(pInode), pInodeOffset);
    if(t != sizeof(pInode)){
        return -1;
    }
    if(pInode.type == LFS_REGULAR_FILE){
        return -1;
    }

    // Search parent directory block for requested name
    // remembering inode number, block, and entry containing
    // its directory entry
    int objectInum = -1;
    int blockIndex = -1;
    int directoryIndex = -1;
    for(int i = 0; i < 14; i++){
        if(pInode.blockaddr[i] == -1){
            continue;
        }
        LFS_DirBlock_t directory;
        t = pread(handle->fd, &directory, sizeof(directory), pInode.blockaddr[i]);
        if(t != sizeof(directory)){
            return -1;
        }

        for(int j = 0; j < 128; j++){
            if(directory.entries[j].inum == -1){
                continue;
            }
            // If name match, remember inum and location
            int comparison = strcmp(directory.entries[j].name, name);
            if(comparison == 0){
                objectInum = directory.entries[j].inum;
                blockIndex = i;
                directoryIndex = j;
            }
        }

    }
    if(objectInum == -1){
        return 0;
    }

    // Read inode belonging to object being removed
    LFS_Inode_t inode;
    int inodeOffset = handle->imap[objectInum];
    t = pread(handle->fd, &inode, sizeof(inode), inodeOffset);
    if(t != sizeof(inode)){
        return -1;
    }

    // If its a directory, check whether its empty
    // (only containing '.' and '..' entries
    if(inode.type == LFS_DIRECTORY){
        for(int i = 0; i < 14; i++){
            if(inode.blockaddr[i] == -1){
                continue;
            }
            LFS_DirBlock_t childDirectory;
            t = pread(handle->fd, &childDirectory, sizeof(childDirectory), inode.blockaddr[i]);
            if(t != sizeof(childDirectory)){
                return -1;
            }
            for(int j = 0; j < 128; j++){
                if(childDirectory.entries[j].inum == -1){
                    continue;
                }
                if(strcmp(childDirectory.entries[j].name, ".") == 0 ||
                   strcmp(childDirectory.entries[j].name, "..") == 0){
                    continue;
                }
                return -1;
            }
        }
    }

    // Read parent's directory block containing the entry
    LFS_DirBlock_t directory;
    t = pread(handle->fd, &directory, sizeof(directory), pInode.blockaddr[blockIndex]);
    if(t != sizeof(directory)){
        return -1;
    }
    directory.entries[directoryIndex].inum = -1;
    handle->imap[objectInum] = -1;

    int inodeFragmentIndex = objectInum / 16;
    int inodeEntryIndex = objectInum % 16;

    // Append modified parent directory block to the log
    int newParentDataOffset = segment_alloc(handle, sizeof(directory));
    if(newParentDataOffset == -1){
        return -1;
    }
    t = pwrite(handle->fd, &directory, sizeof(directory), newParentDataOffset);
    if(t != sizeof(directory)){
        return -1;
    }
    update_segment_recent_modification(handle, newParentDataOffset);

    pInode.blockaddr[blockIndex] = newParentDataOffset;

    // Append modified parent inode (and its imap fragment) to the log
    if(lfs_append_inode(handle, pinum, &pInode) == -1){
        return -1;
    }


    LFS_InodeMapEntry_t childImap;
    int childFragmentOffset = handle->checkpoint.imapents[inodeFragmentIndex];
    t = pread(handle->fd, &childImap, sizeof(childImap), childFragmentOffset);
    if(t != sizeof(childImap)){
        return -1;
    }
    childImap[inodeEntryIndex] = -1;
    if(lfs_append_imap_fragment(handle, inodeFragmentIndex, childImap) == -1){
        return -1;
    }

    return 0;
}

int LFS_Close(LFS_Handle_t *handle){
    // Write updated checkpoint to beginning of image
    ssize_t t = pwrite(handle->fd, &handle->checkpoint, sizeof(handle->checkpoint), 0);
    if(t != sizeof(handle->checkpoint)){
        return -1;
    }
    //TODO: maybe
//    update_segment_recent_modification(handle, 0);

    // Synchronize filesystems and close image file
    fsync(handle->fd);
    close(handle->fd);
    return 0;
}

//////////////////////////////////////////////////////
// Segment cleaning
//////////////////////////////////////////////////////

// Walking teh entire segment to find live bytes.
// Live byte percentage = live / segment size
static int segment_live_bytes(LFS_Handle_t *handle, int seg, int *live_bytes){
    if(seg < 0 || seg >= handle->high_segment){
        return -1;
    }

    int segStart, segEnd;
    segment_bounds(seg, &segStart, &segEnd);

    int live = 0;
    for(int inum = 0; inum < 4096; inum++){
        int inodeOffset = handle->imap[inum];
        if(inodeOffset == -1){
            continue;
        }
        if(inodeOffset >= segStart && inodeOffset < segEnd){
            live += sizeof(LFS_Inode_t);
        }

        LFS_Inode_t inode;
        ssize_t t = pread(handle->fd, &inode, sizeof(inode), inodeOffset);
        if(t != sizeof(inode)){
            return -1;
        }
        for(int block = 0; block < 14; block++){
            int blockAddress = inode.blockaddr[block];
            if(blockAddress != -1&& blockAddress < segEnd && blockAddress >= segStart ){
                //TODO value could be tweaked to get
                // precise data space rather than entire block
                live += LFS_BLOCK_SIZE;
            }
        }
    }

    for(int frag = 0; frag < 256; frag++){
        int fragOffset = handle->checkpoint.imapents[frag];
        if(fragOffset != -1 && fragOffset >= segStart && fragOffset < segEnd){
            live += sizeof(LFS_InodeMapEntry_t);
        }
    }

    *live_bytes = live;
    return 1;
}


static int segment_reclaim(LFS_Handle_t *handle, int victim_seg){
    if(victim_seg < 0 || victim_seg >= handle->high_segment){
        return -1;
    }

    int segStart, segEnd;
    segment_bounds(victim_seg, &segStart, &segEnd);


    if(victim_seg == segment_index_of(handle->alloc_offset)){
        return -1;
    }

    for(int inum = 0; inum < 4096; inum++){
        int inodeOffset = handle->imap[inum];
        if(inodeOffset == -1){
            continue;
        }
        LFS_Inode_t inode;
        ssize_t t = pread(handle->fd, &inode, sizeof(inode), inodeOffset);
        if(t != sizeof(inode)){
            return -1;
        }

        int dirty = (inodeOffset >= segStart && inodeOffset < segEnd);
        for(int block = 0; block < 14; block++){
            int blockAddress = inode.blockaddr[block];
            if(blockAddress == -1 || blockAddress < segStart || blockAddress >= segEnd){
                continue;
            }
            char buf[LFS_BLOCK_SIZE];
            t = pread(handle->fd, buf, LFS_BLOCK_SIZE, blockAddress);
            if(t != LFS_BLOCK_SIZE){
                return -1;
            }
            //TODO: maybe, probably extra checks
            int newOffset = segment_alloc(handle, LFS_BLOCK_SIZE);
            if(newOffset == -1){
                return -1;
            }
            t = pwrite(handle->fd, buf, LFS_BLOCK_SIZE, newOffset);
            if(t != LFS_BLOCK_SIZE){
                return -1;
            }
            inode.blockaddr[block] = newOffset;
            dirty = 1;
        }

        if(dirty){
            if(lfs_append_inode(handle, inum, &inode) == -1){
                return -1;
            }
        }
    }

    for(int frag = 0; frag < 256; frag++){
        int fragOffset = handle->checkpoint.imapents[frag];
        if(fragOffset == -1 || fragOffset < segStart || fragOffset >= segEnd){
            continue;
        }

        LFS_InodeMapEntry_t entry;
        ssize_t t = pread(handle->fd, &entry, sizeof(entry), fragOffset);
        if(t != sizeof(entry)){
            return -1;
        }
        if(lfs_append_imap_fragment(handle, frag, entry) == -1){
            return -1;
        }
    }

    ssize_t t = pwrite(handle->fd, &handle->checkpoint, sizeof(handle->checkpoint), 0);
    if(t != sizeof(handle->checkpoint)){
        return -1;
    }
    fsync(handle->fd);

    handle->segment_free[victim_seg] = 1;
    // TODO: return value could be either 1 or 0, doesn't matter
    return 0;
}

int LFS_GreedyPolicy(LFS_Handle_t *handle){

    //TODO: check for liveBytes == 0

    int index = -1;
    int liveBytes;
    long double utilization;
    long double utilizationToCompare = LDBL_MAX;
    for(int i = 0; i < handle->high_segment; i++){

        if(i == segment_index_of(handle->alloc_offset) ||
           handle->segment_free[i]){
            continue;
        }

        // TODO: may need to change function structure rather than having
        //  both percentage and separate return being considered
        if(segment_live_bytes(handle, i, &liveBytes) == -1){
            return -1;
        }

//        if(liveBytes == 0){
//            continue;
//            // return i;
//        }

        utilization = ((long double)liveBytes) / LFS_SEGMENT_SIZE;

        if(utilizationToCompare > utilization){
            index = i;
            utilizationToCompare = utilization;
        }
    }
    return index;
}

int LFS_CostBenefitPolicy(LFS_Handle_t *handle){

    //TODO: check for liveBytes == 0

    int index = -1;
    int liveBytes;
    long double utilization;
    long double age;
    long double costBenefit;
    long double costBenefitToCompare = -1;
    for(int i = 0; i < handle->high_segment; i++){

        if(i == segment_index_of(handle->alloc_offset) ||
           handle->segment_free[i]){
            continue;
        }

        // TODO: may need to change function structure rather than having
        //  both percentage and separate return being considered
        if(segment_live_bytes(handle, i, &liveBytes) == -1){
            return -1;
        }

//        if(liveBytes == 0){
//            continue;
//            // return i;
//        }


        utilization = ((long double)liveBytes) / LFS_SEGMENT_SIZE;
        age = handle->write_clock - handle->segment_recent_mod[i];
        costBenefit = ((1 - utilization) * age) / (1 + utilization);
        if(costBenefitToCompare < costBenefit){
            index = i;
            costBenefitToCompare = costBenefit;
        }
    }
    return index;
}

int LFS_Clean(LFS_Handle_t *handle, char policy){
    int victim;
    //TODO: may not need to return -1 on this, rather do some
    // other error handling method
    if(handle->is_cleaning){
        return -1;
    }
    handle->is_cleaning = 1;

    if(policy == 'g'){
        victim = LFS_GreedyPolicy(handle);
    }else if(policy == 'c'){
        victim = LFS_CostBenefitPolicy(handle);
    }else{
        handle->is_cleaning = 0;
        return -1;
    }
    if(victim == -1){
        handle->is_cleaning = 0;
        return -1;
    }
    int result = segment_reclaim(handle, victim);
    handle->is_cleaning = 0;
    return result;
}

int LFS_SegmentInfo(LFS_Handle_t *handle, int segment, int *live_bytes, int *birth){
    if(segment < 0 || segment >= handle->high_segment){
        return -1;
    }
    if(segment_live_bytes(handle, segment, live_bytes) == -1){
        return -1;
    }
    *birth = handle->segment_birth[segment];
    return 0;
}


// TODO: notes
//  clean() should determine which segment should be cleaned
//  invoke appropriate algorithm
//  pass selected segment to segment_reclaim
//  return result

// TODO: Fix the lfs-c.py wrapper class, specifically the
//  cleaning function

// TODO: Fix the cost-benefit algorithm.
//  Calculate age correctly by getting the most recent time in
//  which the segment itself was modified.
//  Take any modification into consideration:
//  (appending info, removing info