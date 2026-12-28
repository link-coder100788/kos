#ifndef C_LINUX_FS_H
#define C_LINUX_FS_H
// Linux's block-device and file ioctls (KOS's ioctl fails with ENOTTY).
#define BLKGETSIZE64 0x80081272
#define FICLONE 0x40049409
#define FS_IOC_GETFLAGS 0x80086601
#endif // C_LINUX_FS_H
