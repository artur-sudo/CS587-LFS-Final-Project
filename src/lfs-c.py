# Code to interface the C LFS implementation with the python test code
# For C implementations, we use the Python ctypes module to directly interface 
# to the underlying C code loaded as a shared library.
import os
import sys
from ctypes import *

LFS_REGULAR_FILE = 1
LFS_DIRECTORY = 0

# CMake names the shared library after the platform it built on, and puts it
# in the same directory it configures this file into. Loading it by full path
# from there means the tests find it whether or not a library search path is
# set, which on macOS it usually is not: the system strips
# DYLD_LIBRARY_PATH from the environment of anything it launches.
LFS_LIBRARY = os.path.join(
    os.path.dirname(os.path.abspath(__file__)),
    "liblfs.dylib" if sys.platform == "darwin" else "liblfs.so")

# The exception the tests check for. Each method below turns the -1 its C
# counterpart returns into one of these, so a C implementation reports errors
# by return code and never has to know this exists.
class LFSError(Exception):
    pass

class LFS_Log:
    # Open the log file and define any internal state
    def __init__(self, filename):
        self.lfslib = cdll.LoadLibrary(LFS_LIBRARY)
        # We allocate lots of memory for the handle as a bytearray and pass its
        # address to LFS init, assuming it is large enough. Must stay >=
        # sizeof(LFS_Handle_t) (currently ~35KB with the per-segment cleaning
        # state) or LFS_Init overflows the buffer and corrupts the heap.
        self.handle = create_string_buffer(4096*16)
        self.lfslib.LFS_Init.argtypes=c_char_p,c_char_p
        ret = self.lfslib.LFS_Init(self.handle, filename.encode('utf-8'))
        if ret != 0:
            raise LFSError("LFS_Init returned " + str(ret))
        self.opened = True

    def __del__(self):
        # Python still runs this after __init__ raises, and by then LFS_Init
        # has reported that it left the handle unusable. Closing it anyway
        # would hand LFS_Close a file descriptor it never opened.
        if getattr(self, 'opened', False):
            self.lfslib.LFS_Close(self.handle)

    # Lookup a name in a directory given by inode number returning an inode
    def lookup(self, pinum, name):
        ret = self.lfslib.LFS_Lookup(self.handle, pinum, name.encode('utf-8'))
        # Translate the error into a generic exception
        if ret < 0:
            raise LFSError("LFS_Lookup returned " + str(ret))
        return ret

    # Stat an inode, returning a tuple of the type and size
    def stat(self, inum):
        type = c_int(0)
        size = c_int(0)
        ret = self.lfslib.LFS_Stat(self.handle, inum, byref(type), byref(size))
        if ret < 0:
            raise LFSError("LFS_Stat returned " + str(ret))
        return (type.value, size.value)

    # Write to an inode, throwing an exception on failure
    def write(self, inum, buffer, block):
        self.lfslib.LFS_Write.argtypes=c_char_p,c_int,c_char_p,c_int
        ret = self.lfslib.LFS_Write(self.handle, inum, buffer, block)
        if ret < 0:
            raise LFSError("LFS_Write returned " + str(ret))

    # Read from an inode, returning a bytes object
    def read(self, inum, block):
        buffer = create_string_buffer(4096)
        ret = self.lfslib.LFS_Read(self.handle, inum, buffer, block)
        if ret < 0:
            raise LFSError("LFS_Read returned " + str(ret))
        return bytes(buffer)

    # Create a file or directory with a given name in a directory
    def creat(self, pinum, type, name):
        ret = self.lfslib.LFS_Creat(self.handle, pinum, type, name.encode('utf-8'))
        # Translate the error into a generic exception
        if ret != 0:
            raise LFSError("LFS_Creat returned " + str(ret))

    # Unlink a named file or directory with a given name in a directory
    def unlink(self, pinum, name):
        ret = self.lfslib.LFS_Unlink(self.handle, pinum, name.encode('utf-8'))
        # Translate the error into a generic exception
        if ret != 0:
            raise LFSError("LFS_Unlink returned " + str(ret))

    # Reclaim exactly the given segment, relocating any still-live inodes,
    # data blocks, and inode map fragments it holds so the segment can be
    # reused. Does not choose which segment to clean itself.

    # def clean(self, segment):
    #     ret = self.lfslib.LFS_Clean(self.handle, segment)
    #     if ret != 0:
    #         raise LFSError("LFS_Clean returned " + str(ret))
    def clean(self, policy):
        ret = self.lfslib.LFS_Clean(self.handle, policy.encode('utf-8'))
        if ret != 0:
            raise LFSError("LFS_Clean returned " + str(ret))

    # Debug/introspection only: returns a tuple (live_bytes, birth) for the
    # given segment, where birth is the logical write-clock value stamped on
    # it when it was last (re)started.
    def segment_info(self, segment):
        live_bytes = c_int(0)
        birth = c_int(0)
        ret = self.lfslib.LFS_SegmentInfo(self.handle, segment, byref(live_bytes), byref(birth))
        if ret < 0:
            raise LFSError("LFS_SegmentInfo returned " + str(ret))
        return (live_bytes.value, birth.value)
