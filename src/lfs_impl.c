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
        rootInode.len = 4096;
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

        for(int i = 0; i < 4096; i++){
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

        for(int i = 0; i < 4096; i++){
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

int LFS_Lookup(LFS_Handle_t *handle, int pinum, char *name)
{
    return -1; // Return 0 for success when implemented
}

int LFS_Stat(LFS_Handle_t *handle, int inum, int *type, int *size)
{
    return -1; // Return 0 for success when implemented
}

int LFS_Write(LFS_Handle_t *handle, int inum, char *buffer, int block)
{
    return -1; // Return 0 for success when implemented
}

int LFS_Read(LFS_Handle_t *handle, int inum, char *buffer, int block)
{
    return -1; // Return 0 for success when implemented
}

int LFS_Creat(LFS_Handle_t *handle, int pinum, int type, char *name)
{
    return -1; // Return 0 for success when implemented
}

int LFS_Unlink(LFS_Handle_t *handle, int pinum, char *name) 
{
    return -1; // Return 0 for success when implemented
}

int LFS_Close(LFS_Handle_t *handle)
{
    return -1;
}
