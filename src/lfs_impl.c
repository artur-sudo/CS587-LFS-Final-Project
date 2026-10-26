/* Skeleton file for implementing the on-disk LFS image */

#include "lfs.h"
#include "lfs_impl.h"
#include <fcntl.h>
#include <unistd.h>
#include <string.h>
#include <errno.h>

//TODO: may be a possibility that one of the fields doesn't
// need to be prefilled with -1, it might be
// __LFS_Inode_t.blockaddr[]

// Initialize and return the LFS handle for state of the open log. Also 
// initialize the log itself if it does not exist.
int LFS_Init(LFS_Handle_t *handle, char *filename){

    int fd = open(filename, O_RDWR);
    ssize_t t;

    //TODO: handle file creation errors

    //TODO: if file does not exist, create it and force it to disk
    if(fd == -1){

        // Creating the file
        fd = open(filename, O_RDWR | O_CREAT, 0666);

        if(errno != ENOENT){
            //TODO: handle this
            return -1;
        }

        handle->fd = fd;

        // Initializing checkpoint values
        LFS_Checkpoint_t checkpoint;
        checkpoint.loglen = 5252;
        for(int i = 0; i < 256; i++){
            checkpoint.imapents[i] = -1;
        }
        //TODO Probably wrong, should point to fragment, not inode
        checkpoint.imapents[0] = 5188;

        // Creating the directory and directory entries
        LFS_DirBlock_t rootDirectory;

        memset(&rootDirectory, 0, sizeof(rootDirectory));
        for(int i = 0; i < 128; i++){
            rootDirectory.entries[i].inum = -1;
        }
        strcpy(rootDirectory.entries[0].name, ".");
        rootDirectory.entries[0].inum = 0;
        strcpy(rootDirectory.entries[1].name, "..");
        rootDirectory.entries[1].inum = 0;

        LFS_Inode_t rootInode;
        rootInode.len = LFS_BLOCK_SIZE;
        rootInode.type = LFS_DIRECTORY;
        //TODO: maybe
        for(int i = 0; i < 14; i++){
            rootInode.blockaddr[i] = -1;
        }
        rootInode.blockaddr[0] = 1028;

        LFS_InodeMapEntry_t rootFragment;
        for(int i = 0; i < 16; i++){
            rootFragment[i] = -1;
        }
        rootFragment[0] = 5124;

        t = pwrite(fd, &rootDirectory, sizeof(rootDirectory),1028);
        if(t != sizeof(rootDirectory)){
            //TODO: handle this
            return -1;
        }
        t = pwrite(fd, &rootInode, sizeof(rootInode),5124);
        if(t != sizeof(rootInode)){
            //TODO: handle this
            return -1;
        }
        t = pwrite(fd, &rootFragment, sizeof(rootFragment),5188);
        if(t != sizeof(rootFragment)){
            //TODO: handle this
            return -1;
        }
        t = pwrite(fd, &checkpoint, sizeof(checkpoint),0);
        if(t != sizeof(checkpoint)){
            //TODO: handle this
            return -1;
        }

        fsync(fd);

        for(int i = 0; i < 4096; i++){
            handle->imap[i] = -1;
        }
        handle->imap[0] = 5124;
        handle->checkpoint = checkpoint;

        return 0;

    }else{
        handle->fd = fd;

        LFS_Checkpoint_t checkpoint;
        for(int i = 0; i < 256; i++){
            checkpoint.imapents[i] = -1;
        }

        t = pread(handle->fd, &checkpoint, sizeof(checkpoint), 0);
        if(t != sizeof(checkpoint)){
            //TODO: handle this
            return -1;
        }
        handle->checkpoint = checkpoint;

        if(handle->checkpoint.loglen < 5252){
            return -1;
        }

        for(int i = 0; i < 4096; i++){
            handle->imap[i] = -1;
        }

        // retrieve imap fragments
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
                //TODO: handle this
                return -1;
            }
            // filling in imap found in handle
            for(int j = 0; j < 16; j++){
                handle->imap[i * 16 + j] = imapFragment[j];
            }
        }

        return 0;
    }
    return -1; // Return 0 for success when implemented
}

int LFS_Lookup(LFS_Handle_t *handle, int pinum, char *name){

    if(pinum < 0 || pinum >= 4096){
        return -1;
    }

    char nameToFind[28];
    int inodeOffset = handle->imap[pinum];

    if(inodeOffset == -1){
        return -1;
    }


    LFS_Inode_t inode;
    ssize_t t = pread(handle->fd, &inode, sizeof(inode), inodeOffset);
    if(t != sizeof(inode)){
        //TODO: handle this
        return -1;
    }
    if(inode.type == LFS_REGULAR_FILE){
        //TODO: handle this
        return -1;
    }

    for(int i = 0; i < 14; i++){
        if(inode.blockaddr[i] == -1){
            continue;
        }
        LFS_DirBlock_t directory;
        ssize_t n = pread(handle->fd, &directory, sizeof(directory), inode.blockaddr[i]);
        if(n != sizeof(directory)){
            //TODO: handle this
            return -1;
        }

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
    //TODO: make sure inode is within indexing range
    if(inum < 0 || inum >= 4096){
        //TODO: handle this
        return -1;
    }

    LFS_Inode_t inode;
    int inodeOffset = handle->imap[inum];
    //TODO: may need to check the other piece of the range
    if(inodeOffset == -1){
        //TODO: handle this
        return -1;
    }

    ssize_t t = pread(handle->fd, &inode, sizeof(inode), inodeOffset);
    if(t != sizeof(inode)){
        //TODO: handle this
        return -1;
    }

    *type = inode.type;
    *size = inode.len;

    return 0;

//    return -1; // Return 0 for success when implemented
}

int LFS_Write(LFS_Handle_t *handle, int inum, char *buffer, int block){
    //TODO: implement invalid inum, invalid block, not regular file

    //TODO: must find out if

    if (inum < 0 || inum >= 4096) {
        return -1;
    }
    if (block < 0 || block >= 14) {
        return -1;
    }

    LFS_Inode_t inode;
    int inodeOffset = handle->imap[inum];
    if(inodeOffset == -1){
        //TODO: handle this
        return -1;
    }

    ssize_t t;
    t = pread(handle->fd, &inode, sizeof(inode), inodeOffset);
    if(t != sizeof(inode)){
        //TODO: handle this
        return -1;
    }

    if(inode.type == LFS_DIRECTORY){
        //TODO: handle this
        return -1;
    }

    LFS_Inode_t newInode = inode;
    int totalOffset = handle->checkpoint.loglen;

    newInode.blockaddr[block] = totalOffset;

    unsigned int neededLen = (unsigned int)(block + 1) * LFS_BLOCK_SIZE;
    if(neededLen > newInode.len){
        newInode.len = neededLen;
    }

    int newInodeOffset = totalOffset + LFS_BLOCK_SIZE;

    t = pwrite(handle->fd, buffer, LFS_BLOCK_SIZE, totalOffset);
    if(t != LFS_BLOCK_SIZE){
        //TODO: handle this
        return -1;
    }

    int checkpointIndex = inum / 16;
    int fragmentIndex = inum % 16;

    LFS_InodeMapEntry_t entry;
    t = pread(handle->fd, &entry, sizeof(entry), handle->checkpoint.imapents[checkpointIndex]);
    if(t != sizeof(entry)){
        //TODO: handle this
        return -1;
    }
    entry[fragmentIndex] = newInodeOffset;

    //TODO: may need to check all these writes
    t = pwrite(handle->fd, &newInode, sizeof(newInode), newInodeOffset);
    if(t != sizeof(newInode)){
        //TODO: handle this
        return -1;
    }
    handle->imap[inum] = newInodeOffset;

    int newImapFragmentOffset = newInodeOffset + 64;
    t = pwrite(handle->fd, &entry, sizeof(entry), newImapFragmentOffset);
    if(t != sizeof(entry)){
        //TODO: handle this
        return -1;
    }

    handle->checkpoint.imapents[checkpointIndex] = newImapFragmentOffset;

    handle->checkpoint.loglen = newImapFragmentOffset + 64;

    //May need this
    fsync(handle->fd);

    //TODO flush to disk

    return 0;
//    return -1; // Return 0 for success when implemented

    //TODO: might need to flush everything here
}

int LFS_Read(LFS_Handle_t *handle, int inum, char *buffer, int block){

    //TODO: may need to call find?

    //TODO: failure
    // invalid num, invalid block
    //      (outside 0 through 13, or at or past end of file)

    if(inum < 0 || inum >= 4096){
        //TODO: handle this
        return -1;
    }

    if(block < 0 || block >= 14){
        //TODO: handle this
        return -1;
    }
    //May not need this
//    if(block * LFS_BLOCK_SIZE >= handle->checkpoint.loglen){
//        //TODO: handle this
//        return -1;
//    }

    LFS_Inode_t inode;
    int inodeOffset = handle->imap[inum];

    ssize_t t;

    if(inodeOffset == -1){
        //TODO: handle this
        return -1;
    }

    t = pread(handle->fd, &inode, sizeof(inode), inodeOffset);
    if(t != sizeof(inode)){
        //TODO: handle this
        return -1;
    }

    if(block * LFS_BLOCK_SIZE >= inode.len){
        //TODO: handle this
        return -1;
    }

    if(inode.blockaddr[block] == -1){
        memset(buffer, 0, LFS_BLOCK_SIZE);
        return 0;
    }

    t = pread(handle->fd, buffer, LFS_BLOCK_SIZE, inode.blockaddr[block]);
    if(t != LFS_BLOCK_SIZE){
        //TODO: handle this
        return -1;
    }

//    if(inode.type == LFS_REGULAR_FILE){
//
//    }else if(inode.type == LFS_DIRECTORY){
//
//    }


    return 0;
//    return -1; // Return 0 for success when implemented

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
        //TODO: handle this
        return -1;
    }
    // Check if the parent inode is a directory
    if(pInode.type == LFS_REGULAR_FILE){
        //TODO: handle this
        return -1;
    }

    // Scan every existing directory block for a duplicate name, remembering
    // the first free slot (and which block it is in) along the way.
    int dupInum = -1;
    int freeBlockIndex = -1;
    int freeEntryIndex = -1;
    LFS_DirBlock_t directoryBlock;
    for(int i = 0; i < 14; i++){
        if(pInode.blockaddr[i] == -1){
            continue;
        }
        LFS_DirBlock_t block;
        t = pread(handle->fd, &block, sizeof(block), pInode.blockaddr[i]);
        if(t != sizeof(block)){
            //TODO: handle this
            return -1;
        }
        for(int j = 0; j < 128; j++){
            if(block.entries[j].inum == -1){
                if(freeBlockIndex == -1){
                    freeBlockIndex = i;
                    freeEntryIndex = j;
                    directoryBlock = block;
                }
                continue;
            }
            if(strcmp(block.entries[j].name, name) == 0){
                dupInum = block.entries[j].inum;
                break;
            }
        }
        if(dupInum != -1){
            break;
        }
    }

    // creat of a name that already exists succeeds and changes nothing.
    if(dupInum != -1){
        return 0;
    }

    // No free slot in any existing block: allocate a new directory block if
    // the parent directory has room for one.
    if(freeBlockIndex == -1){
        for(int i = 0; i < 14; i++){
            if(pInode.blockaddr[i] == -1){
                freeBlockIndex = i;
                break;
            }
        }
        if(freeBlockIndex == -1){
            //TODO: handle this
            return -1;
        }
        memset(&directoryBlock, 0, sizeof(directoryBlock));
        for(int j = 0; j < 128; j++){
            directoryBlock.entries[j].inum = -1;
        }
        freeEntryIndex = 0;
    }

    int totalOffset = handle->checkpoint.loglen;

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
        //TODO: handle this
        return -1;
    }

    // Fill the Dir_Ent the name and inum field
    strcpy(directoryBlock.entries[freeEntryIndex].name, name);
    directoryBlock.entries[freeEntryIndex].inum = imapIndex;
    int inum = imapIndex;

    // Creating the new inode accordingly
    LFS_Inode_t newInode;
    newInode.type = type;
    int newInodeOffset = 0; //TODO may cause crash
    if(type == LFS_REGULAR_FILE){
        newInode.len = 0;
        for(int i = 0; i < 14; i++){
            newInode.blockaddr[i] = -1;
        }
        newInodeOffset = totalOffset;
    }else if(type == LFS_DIRECTORY){
        //TODO Might need to initialize every other field to null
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
        newInode.blockaddr[0] = totalOffset;


        t = pwrite(handle->fd, &newDirectory, sizeof(newDirectory), totalOffset);
        if(t != sizeof(newDirectory)){
            //TODO: handle this
            return -1;
        }
        newInodeOffset = totalOffset + 4096;
    }
    // Writing inode
    t = pwrite(handle->fd, &newInode, sizeof(newInode), newInodeOffset);
    if(t != sizeof(newInode)){
        //TODO: handle this
        return -1;
    }

    int inodeFragmentIndex = inum / 16;
    int inodeEntryIndex = inum % 16;
    int pInodeFragmentIndex = pinum / 16;
    int pInodeEntryIndex = pinum % 16;

    // Check if inodes fall in same imap fragment
    int newParentDataOffset = 0; //TODO may cause crash
    int inodeEntryOffset = handle->checkpoint.imapents[inodeFragmentIndex];
    if(inodeFragmentIndex == pInodeFragmentIndex){
        // If in same fragment, don't append imap, simply set newParentDataOffset
        // to offset after the newInode
        newParentDataOffset = newInodeOffset + 64;
    }else{
        // If not in same fragment, create and append updated imapEntry
        LFS_InodeMapEntry_t imapEntry;
        if(inodeEntryOffset == -1){
            for(int i = 0; i < 16; i++){
                imapEntry[i] = -1;
            }
        }else{
            t = pread(handle->fd, &imapEntry, sizeof(imapEntry), inodeEntryOffset);
            if(t != sizeof(imapEntry)){
                //TODO: handle this
                return -1;
            }
        }
        int newImapOffset = newInodeOffset + 64;

        imapEntry[inodeEntryIndex] = newInodeOffset;
        handle->checkpoint.imapents[inodeFragmentIndex] = newImapOffset;

        t = pwrite(handle->fd, &imapEntry, sizeof(imapEntry), newImapOffset);
        if(t != sizeof(imapEntry)){
            //TODO: handle this
            return -1;
        }

        newParentDataOffset = newInodeOffset + 128;
    }

    // Writing parent data block
    t = pwrite(handle->fd, &directoryBlock, sizeof(directoryBlock), newParentDataOffset);
    if(t != sizeof(directoryBlock)){
        //TODO: handle this
        return -1;
    }

    // Writing parent inode
    pInode.blockaddr[freeBlockIndex] = newParentDataOffset;
    unsigned int neededParentLen = (unsigned int)(freeBlockIndex + 1) * LFS_BLOCK_SIZE;
    if(neededParentLen > pInode.len){
        pInode.len = neededParentLen;
    }
    int newParentInodeOffset = newParentDataOffset + 4096;
    t = pwrite(handle->fd, &pInode, sizeof(pInode), newParentInodeOffset);
    if(t != sizeof(pInode)){
        //TODO: handle this
        return -1;
    }

    //////
    // Read and load parent imap fragment
    // Update the fragment then write it to the end of the log
    int pInodeEntryOffset = handle->checkpoint.imapents[pInodeFragmentIndex];
    LFS_InodeMapEntry_t pImapEntry;
    t = pread(handle->fd, &pImapEntry, sizeof(pImapEntry), pInodeEntryOffset);
    if(t != sizeof(pImapEntry)){
        //TODO: handle this
        return -1;
    }
    int newParentImapOffset = newParentInodeOffset + 64;

    pImapEntry[pInodeEntryIndex] = newParentInodeOffset;
    handle->checkpoint.imapents[pInodeFragmentIndex] = newParentImapOffset;
    if(pInodeFragmentIndex == inodeFragmentIndex){
        pImapEntry[inodeEntryIndex] = newInodeOffset;
    }

    t = pwrite(handle->fd, &pImapEntry, sizeof(pImapEntry), newParentImapOffset);
    if(t != sizeof(pImapEntry)){
        //TODO: handle this
        return -1;
    }

    handle->imap[pinum] = newParentInodeOffset;
    handle->imap[inum] = newInodeOffset;
    handle->checkpoint.loglen = newParentInodeOffset + 128;

    return 0;

//    return -1; // Return 0 for success when implemented
}

int LFS_Unlink(LFS_Handle_t *handle, int pinum, char *name){

    ssize_t t;

    if(pinum < 0 || pinum >= 4096){
      //TODO: handle this
      return -1;
    }

    int pInodeOffset = handle->imap[pinum];
    if(pInodeOffset == -1){
        //TODO: handle this
        return -1;
    }
    LFS_Inode_t pInode;
    t = pread(handle->fd, &pInode, sizeof(pInode), pInodeOffset);
    if(t != sizeof(pInode)){
        //TODO: handle this
        return -1;
    }
    if(pInode.type == LFS_REGULAR_FILE){
        //TODO: handle this
        return -1;
    }

    for(int i = 0; i < 14; i++){
        if(pInode.blockaddr[i] == -1){
          continue;
        }
    }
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
            //TODO: handle this
            return -1;
        }

        for(int j = 0; j < 128; j++){
            if(directory.entries[j].inum == -1){
                continue;
            }
            int comparison = strcmp(directory.entries[j].name, name);
            if(comparison == 0){
                objectInum = directory.entries[j].inum;
                blockIndex = i;
                directoryIndex = j;
                //TODO: keep track,
                // or even delete the actual entry from the directory

            }
        }

    }
    if(objectInum == -1){
        return 0; //Success
    }

    LFS_Inode_t inode;
    int inodeOffset = handle->imap[objectInum];
    t = pread(handle->fd, &inode, sizeof(inode), inodeOffset);
    if(t != sizeof(inode)){
        //TODO: handle this
        return -1;
    }
    if(inode.type == LFS_DIRECTORY){
        for(int i = 0; i < 14; i++){
            if(inode.blockaddr[i] == -1){
                continue;
            }
            LFS_DirBlock_t childDir;
            t = pread(handle->fd, &childDir, sizeof(childDir), inode.blockaddr[i]);
            if(t != sizeof(childDir)){
                //TODO: handle this
                return -1;
            }
            for(int j = 0; j < 128; j++){
                if(childDir.entries[j].inum == -1){
                    continue;
                }
                if(strcmp(childDir.entries[j].name, ".") == 0 ||
                   strcmp(childDir.entries[j].name, "..") == 0){
                    continue;
                }
                //TODO: handle this
                return -1;
            }
        }
    }

    LFS_DirBlock_t directory;
    t = pread(handle->fd, &directory, sizeof(directory), pInode.blockaddr[blockIndex]);
    if(t != sizeof(directory)){
        //TODO: handle this
        return -1;
    }
    directory.entries[directoryIndex].inum = -1;
    handle->imap[objectInum] = -1;

    int inodeFragmentIndex = objectInum / 16;
    int inodeEntryIndex = objectInum % 16;
    int pInodeFragmentIndex = pinum / 16;
    int pInodeEntryIndex = pinum % 16;

    ///////////
    int sameFragment = 0;
    LFS_InodeMapEntry_t parentImap;
    LFS_InodeMapEntry_t childImap;
    if(inodeFragmentIndex == pInodeFragmentIndex){
        sameFragment = 1;
    }else{
        t = pread(handle->fd,&childImap, sizeof(childImap), handle->checkpoint.imapents[inodeFragmentIndex]);
        if(t != sizeof(childImap)){
            //TODO: handle this
            return -1;
        }
        childImap[inodeEntryIndex] = -1;
    }
    t = pread(handle->fd,&parentImap, sizeof(parentImap), handle->checkpoint.imapents[pInodeFragmentIndex]);
    if(t != sizeof(parentImap)){
        //TODO: handle this
        return -1;
    }

    int newParentDataOffset = handle->checkpoint.loglen;
    int newParentInodeOffset = newParentDataOffset + LFS_BLOCK_SIZE;
    int newChildImapOffset = -1;
    int newParentImapOffset = -1;

    if(inodeFragmentIndex == pInodeFragmentIndex){
        newParentImapOffset = newParentInodeOffset + 64;
        parentImap[inodeEntryIndex] = -1;
    }else{
        newChildImapOffset = newParentInodeOffset + 64;
        newParentImapOffset = newChildImapOffset + 64;
    }
    parentImap[pInodeEntryIndex] = newParentInodeOffset;

    t = pwrite(handle->fd, &directory, sizeof(directory), newParentDataOffset);
    if(t != sizeof(directory)){
        //TODO: handle this
        return -1;
    }
    pInode.blockaddr[blockIndex] = newParentDataOffset;
    t = pwrite(handle->fd, &pInode, sizeof(pInode), newParentInodeOffset);
    if(t != sizeof(pInode)){
        //TODO: handle this
        return -1;
    }
    if(newChildImapOffset != -1){
        t = pwrite(handle->fd, &childImap, sizeof(childImap), newChildImapOffset);
        if(t != sizeof(childImap)){
            //TODO: handle this
            return -1;
        }
    }
    t = pwrite(handle->fd, &parentImap, sizeof(parentImap), newParentImapOffset);
    if(t != sizeof(parentImap)){
        //TODO: handle this
        return -1;
    }
    if(newChildImapOffset != -1){
        handle->checkpoint.imapents[inodeFragmentIndex] = newChildImapOffset;
    }
    handle->checkpoint.imapents[pInodeFragmentIndex] = newParentImapOffset;
    handle->imap[pinum] = newParentInodeOffset;
    handle->checkpoint.loglen = newParentImapOffset + 64;

    return 0;

//    return -1; // Return 0 for success when implemented
}

int LFS_Close(LFS_Handle_t *handle){
    ssize_t t = pwrite(handle->fd, &handle->checkpoint, sizeof(handle->checkpoint), 0);
    if(t != sizeof(handle->checkpoint)){
        //TODO: handle this
        return -1;
    }
    fsync(handle->fd);
    close(handle->fd);
    return 0;
}
