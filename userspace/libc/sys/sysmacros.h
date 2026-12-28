#ifndef C_SYS_SYSMACROS_H
#define C_SYS_SYSMACROS_H
// A device number's parts (Linux's encoding).
#define major(dev) ((unsigned int)(((dev) >> 8) & 0xfff))
#define minor(dev) ((unsigned int)(((dev) & 0xff) | (((dev) >> 12) & 0xfff00)))
#define makedev(ma, mi) ((((unsigned long)(ma) & 0xfff) << 8) | ((unsigned long)(mi) & 0xff) | (((unsigned long)(mi) & 0xfff00) << 12))
#endif // C_SYS_SYSMACROS_H
