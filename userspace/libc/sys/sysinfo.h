#ifndef C_SYS_SYSINFO_H
#define C_SYS_SYSINFO_H

#include "../__kos_c.h"
__KOS_BEGIN_C

// Linux's sysinfo (linux.c): memory (as sysconf's _SC_PHYS_PAGES and
// _SC_AVPHYS_PAGES see it), uptime and how many programs run. No swap,
// no load averages (0).

struct sysinfo {
    long uptime;
    unsigned long loads[3];
    unsigned long totalram;
    unsigned long freeram;
    unsigned long sharedram;
    unsigned long bufferram;
    unsigned long totalswap;
    unsigned long freeswap;
    unsigned short procs;
    unsigned long totalhigh;
    unsigned long freehigh;
    unsigned int mem_unit;
};

int sysinfo(struct sysinfo* info) __KOS_NOTHROW;
// How many CPUs run programs (sysconf's _SC_NPROCESSORS_ONLN).
int get_nprocs(void) __KOS_NOTHROW;
int get_nprocs_conf(void) __KOS_NOTHROW;

__KOS_END_C
#endif // C_SYS_SYSINFO_H
