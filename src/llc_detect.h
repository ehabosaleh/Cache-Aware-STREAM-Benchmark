#ifndef LLC_DETECT_H
#define LLC_DETECT_H

#include <stddef.h>

#define DEFAULT_LLC_SIZE ((size_t)32 * 1024 * 1024)
#define MAX_CACHE_LEVEL 8

#ifndef SYSFS_CPU_DIR
#define SYSFS_CPU_DIR "/sys/devices/system/cpu"
#endif
#ifndef PROC_CPUINFO
#define PROC_CPUINFO "/proc/cpuinfo"
#endif

size_t detect_llc_size(void);


int read_cache_levels(size_t total[MAX_CACHE_LEVEL + 1]);
/* Read the first line of <dir>/<name>. Returns 1 on success, 0 on failure. */
int read_attr(const char *dir, const char *name, char *buf, int len);

size_t detect_cache_sysfs(void);
size_t detect_cache_cpuid(void);
size_t detect_cache_cpuinfo(void);

#endif
