#include <glob.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#if defined(__x86_64__) || defined(__i386__)
#include <cpuid.h>
#define HAVE_CPUID 1
#endif

#include "llc_detect.h"

#define HLINE "-------------------------------------------------------------\n"

static size_t apply_unit(size_t size, char unit)
{
	switch (unit) {
	case 'K': return size * 1024;
	case 'M': return size * 1024 * 1024;
	case 'G': return size * 1024 * 1024 * 1024;
	default:  return size;
	}
}

int read_attr(const char *dir, const char *name, char *buf, int len)
{
	char path[512];
	FILE *f;
	int ok;

	snprintf(path, sizeof(path), "%s/%s", dir, name);
	f = fopen(path, "r");
	if (!f)
		return 0;
	ok = fgets(buf, len, f) != NULL;
	fclose(f);
	return ok;
}

int read_cache_levels(size_t total[MAX_CACHE_LEVEL + 1])
{
	size_t largest[MAX_CACHE_LEVEL + 1] = {0};
	glob_t g;
	size_t i;
	int level, highest = 0;

	memset(total, 0, (MAX_CACHE_LEVEL + 1) * sizeof(total[0]));
	if (glob(SYSFS_CPU_DIR "/cpu[0-9]*/cache/index[0-9]*", 0, NULL, &g) != 0)
		return 0;

	for (i = 0; i < g.gl_pathc; i++) {
		const char *dir = g.gl_pathv[i];
		char buf[256], unit = 0;
		size_t size;
		int cpu, first_cpu;

		if (!read_attr(dir, "type", buf, sizeof(buf)) ||
		    strncmp(buf, "Instruction", 11) == 0)
			continue;
		if (!read_attr(dir, "level", buf, sizeof(buf)) ||
		    sscanf(buf, "%d", &level) != 1 ||
		    level < 1 || level > MAX_CACHE_LEVEL)
			continue;
		if (!read_attr(dir, "size", buf, sizeof(buf)) ||
		    sscanf(buf, "%zu%c", &size, &unit) < 1)
			continue;
		size = apply_unit(size, unit);
		if (size > largest[level])
			largest[level] = size;

		if (sscanf(dir, SYSFS_CPU_DIR "/cpu%d/", &cpu) == 1 &&
		    read_attr(dir, "shared_cpu_list", buf, sizeof(buf)) &&
		    sscanf(buf, "%d", &first_cpu) == 1 && cpu == first_cpu)
			total[level] += size;
	}
	globfree(&g);

	for (level = 1; level <= MAX_CACHE_LEVEL; level++) {
		if (total[level] == 0)
			total[level] = largest[level];
		if (total[level] > 0)
			highest = level;
	}
	return highest;
}

size_t detect_cache_sysfs(void)
{
	size_t total[MAX_CACHE_LEVEL + 1];
	int highest = read_cache_levels(total);

	return total[highest];
}

#ifdef HAVE_CPUID
size_t detect_cache_cpuid(void)
{
	unsigned int eax, ebx, ecx, edx, leaf = 4, i;
	size_t size = 0, sharing = 1, instances;
	int best_level = 0;
	long ncpu;

	/* AMD and Hygon describe their caches in a different leaf from Intel,
	 * with the same layout. It is only valid with topology extensions. */
	if (!__get_cpuid(0, &eax, &ebx, &ecx, &edx))
		return 0;
	if (ecx == 0x444d4163 /* AuthenticAMD */ ||
	    ecx == 0x656e6975 /* HygonGenuine */) {
		if (!__get_cpuid(0x80000001, &eax, &ebx, &ecx, &edx) ||
		    !(ecx & (1u << 22)))
			return 0;
		leaf = 0x8000001D;
	}

	for (i = 0; i < 16; i++) {
		int type, level;

		if (!__get_cpuid_count(leaf, i, &eax, &ebx, &ecx, &edx))
			break;
		type = eax & 0x1f;
		level = (eax >> 5) & 0x7;
		if (type == 0)
			break;
		if (type == 2 /* instruction */ || level <= best_level)
			continue;
		best_level = level;
		size = (size_t)(((ebx >> 22) & 0x3ff) + 1)	/* ways */
		     * (((ebx >> 12) & 0x3ff) + 1)		/* partitions */
		     * ((ebx & 0xfff) + 1)			/* line size */
		     * ((size_t)ecx + 1);			/* sets */
		sharing = ((eax >> 14) & 0xfff) + 1;
	}

	ncpu = sysconf(_SC_NPROCESSORS_ONLN);
	instances = ncpu > 0 ? ((size_t)ncpu + sharing - 1) / sharing : 1;
	return size * instances;
}
#else
size_t detect_cache_cpuid(void)
{
	return 0;
}
#endif

size_t detect_cache_cpuinfo(void)
{
	char line[4096];
	size_t size = 0, value;
	int package, packages = 1;
	FILE *f = fopen(PROC_CPUINFO, "r");

	if (!f)
		return 0;
	while (fgets(line, sizeof(line), f)) {
		char unit[3] = "";

		if (sscanf(line, "cache size : %zu %2s", &value, unit) >= 1) {
			value = apply_unit(value, unit[0]);
			if (value > size)
				size = value;
		} else if (sscanf(line, "physical id : %d", &package) == 1 &&
			   package >= packages) {
			packages = package + 1;
		}
	}
	fclose(f);
	return size * packages;
}

size_t detect_llc_size(void)
{
	const char *method = "sysfs";
	size_t size = detect_cache_sysfs();

	if (size == 0) {
		method = "cpuid";
		size = detect_cache_cpuid();
	}
	if (size == 0) {
		method = "cpuinfo (may be inaccurate)";
		size = detect_cache_cpuinfo();
	}

	printf(HLINE);
	if (size == 0) {
		size = DEFAULT_LLC_SIZE;
		printf("WARNING: could not detect the cache size. Assuming %zu bytes.\n", size);
		printf("Use --array-size if this system has more cache than that.\n");
	} else {
		printf("Total last-level cache: %zu bytes, detected using %s\n", size, method);
	}
	return size;
}
