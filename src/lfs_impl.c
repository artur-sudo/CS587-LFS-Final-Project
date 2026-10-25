/* Skeleton file for implementing the on-disk LFS image */

#include "lfs.h"
#include "lfs_impl.h"
#include <fcntl.h>
#include <unistd.h>
#include <string.h>

//TODO: may be a possibility that one of the fields doesn't
// need to be prefilled with -1, it might be
// __LFS_Inode_t.blockaddr[]

// Initialize and return the LFS handle for state of the open log. Also 
// initialize the log itself if it does not exist.
int LFS_Init(LFS_Handle_t *handle, char *filename){

    int fd = open(filename, O_RDWR);

    //TODO: handle file creation errors

    //TODO: if file does not exist, create it and force it to disk
    if(fd == -1){

        // Creating the file
        fd = open(filename, O_RDWR | O_CREAT, 0666);
        handle->fd = fd;

        // Initializing checkpoint values
        LFS_Checkpoint_t checkpoint;
        checkpoint.loglen = 5252;
        for(int i = 0; i < 256; i++){
            checkpoint.imapents[i] = -1;
        }
        checkpoint.imapents[0] = 5124;

        // Creating the directory and directory entries
        LFS_DirBlock_t rootDirectory;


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

        pwrite(fd, &rootDirectory, sizeof(rootDirectory),1028);
        pwrite(fd, &rootFragment, sizeof(rootFragment),5124);
        pwrite(fd, &rootInode, sizeof(rootInode),5188);
        pwrite(fd, &checkpoint, sizeof(checkpoint),0);

        fsync(fd);

        for(int i = 0; i < LFS_BLOCK_SIZE; i++){
            handle->imap[i] = -1;
        }
        handle->imap[0] = 5124;
        handle->checkpoint = checkpoint;

        //return 0;

    }else{
        handle->fd = fd;

        LFS_Checkpoint_t checkpoint;
        for(int i = 0; i < 256; i++){
            checkpoint.imapents[i] = -1;
        }

        ssize_t t = pread(handle->fd, &checkpoint, sizeof(checkpoint), 0);
        if(t != sizeof(checkpoint)){
            //TODO: handle this
            return -1;
        }
        handle->checkpoint = checkpoint;

        if(handle->checkpoint.loglen < 5252){
            return -1;
        }

        for(int i = 0; i < LFS_BLOCK_SIZE; i++){
            handle->imap[i] = -1;
        }

        // retrieve imap fragments
        for(int i = 0; i < 256; i++){
            int fragmentOffset = checkpoint.imapents[i];

            if(fragmentOffset == -1){
                continue;
            }
            LFS_InodeMapEntry_t imapFragment;

            ssize_t n = pread(fd,imapFragment,
                              sizeof(imapFragment), fragmentOffset);

            if(n != sizeof(fragmentOffset)){
                //TODO: handle this
                return -1;
            }
            // filling in imap found in handle
            for(int j = 0; j < 16; j++){
                handle->imap[i * 16 + j] = imapFragment[j];
            }
        }

        //return 0;
    }
    return -1; // Return 0 for success when implemented
}

int LFS_Lookup(LFS_Handle_t *handle, int pinum, char *name){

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

    for(int i = 0; i < 14; i++){
        if(inode.blockaddr[i] == -1 || inode.type == LFS_REGULAR_FILE){
            continue;
        }
        LFS_DirBlock_t directory;
        ssize_t n = pread(handle->fd, &directory, sizeof(directory), inode.blockaddr[i]);

        if(n != sizeof(directory)){
            //TODO: handle this
            return -1;
        }

        for(int j = 0; j < 128; j++){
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
    if(inum < 0 || inum >= LFS_BLOCK_SIZE){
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

    LFS_Inode_t inode;
    int inodeOffset = handle->imap[inum];

    ssize_t t;
    t = pread(handle->fd, &inode, sizeof(inode), inodeOffset);
    if(t != sizeof(inode)){
        //TODO: handle this
        return -1;
    }

    LFS_Inode_t newInode = inode;
    int totalOffset = handle->checkpoint.loglen;

    newInode.blockaddr[block] = totalOffset;

    int newInodeOffset = totalOffset + LFS_BLOCK_SIZE;

    t = pwrite(handle->fd, buffer, LFS_BLOCK_SIZE, totalOffset);
    if(t != LFS_BLOCK_SIZE){
        //TODO: handle this
        return -1;
    }

    LFS_InodeMapEntry_t entry;
    t = pread(handle->fd, &entry, sizeof(entry), inodeOffset + 64);
    if(t != sizeof(entry)){
        //TODO: handle this
        return -1;
    }

    int indexInImapFragment = inum % 16;
    entry[indexInImapFragment] = newInodeOffset;


    //TODO: may need to check all these writes
    pwrite(handle->fd, &newInode, sizeof(newInode), newInodeOffset);
    handle->imap[inum] = newInodeOffset;

    int newImapFragmentOffset = newInodeOffset + 64;
    pwrite(handle->fd, &entry, sizeof(entry), newImapFragmentOffset);


    int indexInCheckpoint = inum / 16;
    handle->checkpoint.imapents[indexInCheckpoint] = newImapFragmentOffset;


    handle->checkpoint.loglen = newImapFragmentOffset + 64;

    return 0;
//    return -1; // Return 0 for success when implemented

    //TODO: might need to flush everything here


}

int LFS_Read(LFS_Handle_t *handle, int inum, char *buffer, int block){

    //TODO: may need to call find?

    //TODO: failure
    // invalid num, invalid block
    //      (outside 0 through 13, or at or past end of file)

    LFS_Inode_t inode;
    int inodeOffset = handle->imap[inum];

    ssize_t t;

    if(block < 0 || block > 13){
        //TODO: handle this
        return -1;
    }

    t = pread(handle->fd, &inode, sizeof(inode), inodeOffset);
    if(t != sizeof(inode)){
        //TODO: handle this
        return -1;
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

    //TODO: pinum does not exist,
    // pinum is not a directory,
    // name is too long,
    // no inode is free,
    // or pinum is full

    //TODO: If name already exists, return success

    int pInodeOffset = handle->imap[pinum];
    LFS_Inode_t pInode;
    ssize_t t;

    //TODO: add the entry bacl into the direcotry (Dir)
    int totalOffset = handle->checkpoint.loglen;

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

    //TODO: assumption is that entries start at blockaddr[0]
    // since DirBlock is max 4096 bytes

    // Using parent inode, read and load its first data block
    // into a DirBlock
    LFS_DirBlock_t directoryBlock;
    t = pread(handle->fd, &directoryBlock, sizeof(directoryBlock), pInode.blockaddr[0]);
    if(t != sizeof(directoryBlock)){
        //TODO: handle this
        return -1;
    }

    // Find the first available slot in the DirBlock
    int dirEntryIndex = -1;
    for(int i = 0; i < LFS_BLOCK_SIZE / sizeof(LFS_DirEnt_t); i++){
        if(directoryBlock.entries[i].inum == -1){
            dirEntryIndex = i;
        }
    }
    if(dirEntryIndex == -1){
        //TODO: handle this
        return -1;
    }

    // Loop through entire imap to find first available inode for
    // created object
    int imapIndex = -1;
    for(int i = 0; i < 4096; i++){
        if(handle->imap[i] == -1){
            imapIndex = i;
        }
    }
    if(imapIndex == -1){
        //TODO: handle this
        return -1;
    }

    // Fill the Dir_Ent the name and inum field
    //TODO; proboably check error for this
    strcpy(directoryBlock.entries[dirEntryIndex].name, name);
    directoryBlock.entries[dirEntryIndex].inum = imapIndex;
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
        t = pread(handle->fd, &imapEntry, sizeof(imapEntry), inodeEntryOffset);
        if(t != sizeof(imapEntry)){
            //TODO: handle this
            return -1;
        }
        imapEntry[inodeEntryIndex] = newInodeOffset;

        t = pwrite(handle->fd, &imapEntry, sizeof(imapEntry), newInodeOffset + 64);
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
    pImapEntry[pInodeEntryIndex] = newParentInodeOffset;
    if(pInodeFragmentIndex == inodeFragmentIndex){
        pImapEntry[inodeEntryIndex] = newInodeOffset;
    }

    t = pwrite(handle->fd, &pImapEntry, sizeof(pImapEntry), newParentInodeOffset + 64);
    if(t != sizeof(pImapEntry)){
        //TODO: handle this
        return -1;
    }

    handle->checkpoint.loglen = newParentInodeOffset + 128;

    return 0;

//    return -1; // Return 0 for success when implemented
}

int LFS_Unlink(LFS_Handle_t *handle, int pinum, char *name) 
{
    return -1; // Return 0 for success when implemented
}

int LFS_Close(LFS_Handle_t *handle)
{
    return -1;
}
