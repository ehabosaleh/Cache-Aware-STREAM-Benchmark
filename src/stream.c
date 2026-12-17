/*-----------------------------------------------------------------------*/
/* Program: STREAM                                                       */
/* Revision: $Id: stream.c,v 5.10 2013/01/17 16:01:06 mccalpin Exp mccalpin $ */
/* Original code developed by John D. McCalpin                           */
/* Programmers: John D. McCalpin                                         */
/*              Joe R. Zagar                                             */
/*                                                                       */
/* This program measures memory transfer rates in MB/s for simple        */
/* computational kernels coded in C.                                     */
/*-----------------------------------------------------------------------*/
/* Copyright 1991-2013: John D. McCalpin                                 */
/*-----------------------------------------------------------------------*/
/* This is a modified VARIANT of STREAM 5.10: the arrays are allocated   */
/* at run time and sized from the detected last-level cache. Published   */
/* results must be labelled as coming from a variant (see 3b below).     */
/*-----------------------------------------------------------------------*/
/* License:                                                              */
/*  1. You are free to use this program and/or to redistribute           */
/*     this program.                                                     */
/*  2. You are free to modify this program for your own use,             */
/*     including commercial use, subject to the publication              */
/*     restrictions in item 3.                                           */
/*  3. You are free to publish results obtained from running this        */
/*     program, or from works that you derive from this program,         */
/*     with the following limitations:                                   */
/*     3a. In order to be referred to as "STREAM benchmark results",     */
/*         published results must be in conformance to the STREAM        */
/*         Run Rules, (briefly reviewed below) published at              */
/*         http://www.cs.virginia.edu/stream/ref.html                    */
/*         and incorporated herein by reference.                         */
/*         As the copyright holder, John McCalpin retains the            */
/*         right to determine conformity with the Run Rules.             */
/*     3b. Results based on modified source code or on runs not in       */
/*         accordance with the STREAM Run Rules must be clearly          */
/*         labelled whenever they are published.  Examples of            */
/*         proper labelling include:                                     */
/*           "tuned STREAM benchmark results"                            */
/*           "based on a variant of the STREAM benchmark code"           */
/*         Other comparable, clear, and reasonable labelling is          */
/*         acceptable.                                                   */
/*     3c. Submission of results to the STREAM benchmark web site        */
/*         is encouraged, but not required.                              */
/*  4. Use of this program or creation of derived works based on this    */
/*     program constitutes acceptance of these licensing restrictions.   */
/*  5. Absolutely no warranty is expressed or implied.                   */
/*-----------------------------------------------------------------------*/
# include <stdio.h>
# include <unistd.h>
# include <math.h>
# include <float.h>
# include <limits.h>
# include <sys/time.h>
# include <stdlib.h>
# include <stdint.h>
# include <errno.h>
# include <string.h>
# include <glob.h>
# include <getopt.h>
# include "llc_detect.h"

/*-----------------------------------------------------------------------
 * INSTRUCTIONS:
 *
 *	1) STREAM requires different amounts of memory to run on different
 *           systems, depending on both the system cache size(s) and the
 *           granularity of the system timer.
 *     By default this variant detects the total last-level cache size and
 *           makes each array LLC_SCALE times as large. Use --array-size=N or
 *           --llc-scale=N to override this at run time.
 *     The array size must meet *both* of the following criteria:
 *       (a) Each array must be at least 4 times the size of the
 *           available cache memory. I don't worry about the difference
 *           between 10^6 and 2^20, so in practice the minimum array size
 *           is about 3.8 times the cache size.
 *           Example 1: One Xeon E3 with 8 MB L3 cache
 *               STREAM_ARRAY_SIZE should be >= 4 million, giving
 *               an array size of 30.5 MB and a total memory requirement
 *               of 91.5 MB.  
 *           Example 2: Two Xeon E5's with 20 MB L3 cache each (using OpenMP)
 *               STREAM_ARRAY_SIZE should be >= 20 million, giving
 *               an array size of 153 MB and a total memory requirement
 *               of 458 MB.  
 *       (b) The size should be large enough so that the 'timing calibration'
 *           output by the program is at least 20 clock-ticks.  
 *           Example: most versions of Windows have a 10 millisecond timer
 *               granularity.  20 "ticks" at 10 ms/tic is 200 milliseconds.
 *               If the chip is capable of 10 GB/s, it moves 2 GB in 200 msec.
 *               This means the each array must be at least 1 GB, or 128M elements.
 *
 *      Version 5.10 changes the loop index variables from "register int"
 *          to "ssize_t", which allows array indices >2^32 (4 billion)
 *          on properly configured 64-bit systems.
 *
 *      A fixed array size can also be set at compile time, which disables
 *          cache detection unless --llc-scale is given.  E.g.,
 *                -DSTREAM_ARRAY_SIZE=100000000
 *          gives 100M elements per array.
 */
static ssize_t array_size;

/* Size of each array as a multiple of the total last-level cache size.
 * The STREAM rules require at least 4. */
#define LLC_SCALE	8
#define MIN_LLC_SCALE	4

/*  2) STREAM runs each kernel "NTIMES" times and reports the *best* result
 *         for any iteration after the first, therefore the minimum value
 *         for NTIMES is 2.
 *      There are no rules on maximum allowable values for NTIMES, but
 *         values larger than the default are unlikely to noticeably
 *         increase the reported performance.
 *      NTIMES can also be set on the compile line without changing the source
 *         code using, for example, "-DNTIMES=7".
 */
#ifdef NTIMES
#if NTIMES<=1
#   define NTIMES	10
#endif
#endif
#ifndef NTIMES
#   define NTIMES	10
#endif

/*  Users are allowed to modify the "OFFSET" variable, which *may* change the
 *         relative alignment of the arrays.  Each array starts on a page
 *         boundary, then b[] is shifted by OFFSET elements and c[] by 2*OFFSET.
 *      Use of non-zero values for OFFSET can be especially helpful if the
 *         STREAM_ARRAY_SIZE is set to a value close to a large power of 2.
 *      OFFSET can also be set on the compile line without changing the source
 *         code using, for example, "-DOFFSET=56".
 */
#ifndef OFFSET
#   define OFFSET	0
#endif

/*
 *	3) Compile the code with optimization.  Many compilers generate
 *       unreasonably bad code before the optimizer tightens things up.  
 *     If the results are unreasonably good, on the other hand, the
 *       optimizer might be too smart for me!
 *
 *     For a simple single-core version, try compiling with:
 *            cc -O stream.c mysecond.c llc_detect.c -o stream -lm
 *     This is known to work on many, many systems....
 *
 *     To use multiple cores, you need to tell the compiler to obey the OpenMP
 *       directives in the code.  This varies by compiler, but a common example is
 *            gcc -O -fopenmp stream.c mysecond.c llc_detect.c -o stream_omp -lm
 *       The environment variable OMP_NUM_THREADS allows runtime control of the 
 *         number of threads/cores used when the resulting "stream_omp" program
 *         is executed.
 *
 *     To run with single-precision variables and arithmetic, simply add
 *         -DSTREAM_TYPE=float
 *     to the compile line.
 *     Note that this changes the minimum array sizes required --- see (1) above.
 *
 *     The preprocessor directive "TUNED" does not do much -- it simply causes the 
 *       code to call separate functions to execute each kernel.  Trivial versions
 *       of these functions are provided, but they are *not* tuned -- they just 
 *       provide predefined interfaces to be replaced with tuned code.
 *
 *
 *	4) Optional: Mail the results to mccalpin@cs.virginia.edu
 *	   Be sure to include info that will help me understand:
 *		a) the computer hardware configuration (e.g., processor model, memory type)
 *		b) the compiler name/version and compilation flags
 *      c) any run-time information (such as OMP_NUM_THREADS)
 *		d) all of the output from the test case.
 *
 * Thanks!
 *
 *-----------------------------------------------------------------------*/

# define HLINE "-------------------------------------------------------------\n"

# ifndef MIN
# define MIN(x,y) ((x)<(y)?(x):(y))
# endif
# ifndef MAX
# define MAX(x,y) ((x)>(y)?(x):(y))
# endif

#ifndef STREAM_TYPE
#define STREAM_TYPE double
#endif
static STREAM_TYPE  *a, *b,*c;
static double   avgtime[4] = {0}, maxtime[4] = {0}, mintime[4] = {FLT_MAX,FLT_MAX,FLT_MAX,FLT_MAX};
static char     *label[4] = {"Copy:      ", "Scale:     ", "Add:       ", "Triad:     "};
static double   bytes[4];

#define ARRAY_ALIGNMENT	4096

static STREAM_TYPE *alloc_array(size_t size, size_t offset)
{
	void *p;

	if (posix_memalign(&p, ARRAY_ALIGNMENT, (size + offset) * sizeof(STREAM_TYPE)) != 0) {
		fprintf(stderr, "Could not allocate %.1f MiB for an array. Try a smaller --array-size.\n",
			(double) sizeof(STREAM_TYPE) * (size + offset) / 1024.0 / 1024.0);
		exit(EXIT_FAILURE);
	}
	return (STREAM_TYPE *) p + offset;
}

static void init_array(size_t size)
{
	a = alloc_array(size, 0);
	b = alloc_array(size, OFFSET);
	c = alloc_array(size, 2 * OFFSET);
	bytes[0] = 2.0 * sizeof(STREAM_TYPE) * size;
	bytes[1] = 2.0 * sizeof(STREAM_TYPE) * size;
	bytes[2] = 3.0 * sizeof(STREAM_TYPE) * size;
	bytes[3] = 3.0 * sizeof(STREAM_TYPE) * size;
}

static void usage(FILE *out, const char *argv0)
{
	fprintf(out,
		"Usage: %s [--array-size=N | --llc-scale=N]\n"
		"  --array-size=N  use N elements per array and skip cache detection\n"
		"  --llc-scale=N   make each array N times the total last-level cache\n"
		"                  (default %d; the STREAM rules require at least %d)\n"
		"  --help          show this message\n",
		argv0, LLC_SCALE, MIN_LLC_SCALE);
}

/* Parse a positive integer no larger than max, or exit. */
static size_t parse_count(const char *name, const char *text, size_t max)
{
	char *end;
	unsigned long long value;

	errno = 0;
	value = strtoull(text, &end, 10);
	if (text[0] < '0' || text[0] > '9' || *end != '\0' || errno != 0 ||
	    value == 0 || value > max) {
		fprintf(stderr, "Invalid value for --%s: '%s'\n", name, text);
		exit(EXIT_FAILURE);
	}
	return (size_t) value;
}

/* Number of elements per array, based on the size of the cache. */
static size_t size_from_llc(size_t scale)
{
	size_t llc = detect_llc_size();
	double want = (double) llc * scale;
	long pages = sysconf(_SC_PHYS_PAGES), page_size = sysconf(_SC_PAGESIZE);

	/* Linux overcommits memory, so arrays that do not fit would get the
	 * process killed rather than make the allocation fail. */
	if (pages > 0 && page_size > 0) {
		double limit = (double) pages * page_size / 2.0 / 3.0;
		if (want > limit) {
			printf("WARNING: limiting the three arrays to half of physical memory.\n");
			want = limit;
		}
	}
	if (want < (double) llc * MIN_LLC_SCALE)
		printf("WARNING: each array is less than %d times the cache size, so the\n"
		       "results may measure cache rather than memory bandwidth.\n", MIN_LLC_SCALE);
	return (size_t) (want / sizeof(STREAM_TYPE));
}

/* Choose the array size from the command line, compile-time setting or cache. */
static size_t choose_array_size(int argc, char **argv)
{
	static const struct option options[] = {
		{"array-size", required_argument, NULL, 'a'},
		{"llc-scale",  required_argument, NULL, 's'},
		{"help",       no_argument,       NULL, 'h'},
		{NULL, 0, NULL, 0}
	};
	size_t size = 0, scale = 0;
	int opt;

	while ((opt = getopt_long(argc, argv, "h", options, NULL)) != -1) {
		switch (opt) {
		case 'a':
			size = parse_count("array-size", optarg,
					   SIZE_MAX / 8 / sizeof(STREAM_TYPE));
			break;
		case 's':
			scale = parse_count("llc-scale", optarg, 1024);
			break;
		case 'h':
			usage(stdout, argv[0]);
			exit(EXIT_SUCCESS);
		default:
			usage(stderr, argv[0]);
			exit(EXIT_FAILURE);
		}
	}
	if (optind < argc || (size && scale)) {
		usage(stderr, argv[0]);
		exit(EXIT_FAILURE);
	}
	if (size)
		return size;
#ifdef STREAM_ARRAY_SIZE
	if (!scale)
		return STREAM_ARRAY_SIZE;
#endif
	return size_from_llc(scale ? scale : LLC_SCALE);
}

#ifndef SYSFS_PMU_GLOB
#define SYSFS_PMU_GLOB "/sys/devices/cpu*/caps/pmu_name"
#endif

/* Family and model ranges follow the Linux kernel's arch/x86/kernel/cpu/amd.c. */
static const char *amd_microarch(int family, int model)
{
	static const struct { int family, first, last; const char *name; } zen[] = {
		{0x17, 0x00, 0x2f, "Zen/Zen+"}, {0x17, 0x50, 0x5f, "Zen/Zen+"},
		{0x17, 0x30, 0x4f, "Zen 2"},    {0x17, 0x60, 0x7f, "Zen 2"},
		{0x17, 0x90, 0x91, "Zen 2"},    {0x17, 0xa0, 0xaf, "Zen 2"},
		{0x19, 0x00, 0x0f, "Zen 3"},    {0x19, 0x20, 0x5f, "Zen 3"},
		{0x19, 0x10, 0x1f, "Zen 4"},    {0x19, 0x60, 0xaf, "Zen 4"},
		{0x1a, 0x00, 0x2f, "Zen 5"},    {0x1a, 0x40, 0x4f, "Zen 5"},
		{0x1a, 0x60, 0x7f, "Zen 5"},
	};
	size_t i;

	for (i = 0; i < sizeof(zen) / sizeof(zen[0]); i++)
		if (family == zen[i].family && model >= zen[i].first && model <= zen[i].last)
			return zen[i].name;
	return NULL;
}

static const char *arm_microarch(unsigned int part)
{
	static const struct { unsigned int part; const char *name; } cores[] = {
		{0xd03, "Cortex-A53"},  {0xd07, "Cortex-A57"},  {0xd08, "Cortex-A72"},
		{0xd0b, "Cortex-A76"},  {0xd0c, "Neoverse N1"}, {0xd40, "Neoverse V1"},
		{0xd49, "Neoverse N2"}, {0xd4f, "Neoverse V2"}, {0xd84, "Neoverse V3"},
		{0xd8e, "Neoverse N3"},
	};
	size_t i;

	for (i = 0; i < sizeof(cores) / sizeof(cores[0]); i++)
		if (part == cores[i].part)
			return cores[i].name;
	return NULL;
}

/* Count CPUs that come first in their own topology list, i.e. the number of
 * distinct cores or sockets. */
static int count_topology(const char *list)
{
	glob_t g;
	size_t i;
	int count = 0;

	if (glob(SYSFS_CPU_DIR "/cpu[0-9]*/topology", 0, NULL, &g) != 0)
		return 0;
	for (i = 0; i < g.gl_pathc; i++) {
		char buf[256];
		int cpu, first;

		if (sscanf(g.gl_pathv[i], SYSFS_CPU_DIR "/cpu%d/", &cpu) == 1 &&
		    read_attr(g.gl_pathv[i], list, buf, sizeof(buf)) &&
		    sscanf(buf, "%d", &first) == 1 && cpu == first)
			count++;
	}
	globfree(&g);
	return count;
}

static void print_cpu_info(void)
{
	char line[4096], model_name[128] = "", vendor[32] = "", pmu[64] = "";
	const char *microarch = NULL;
	int family = -1, model = -1, stepping = -1, level, highest, cores, sockets;
	unsigned int implementer = 0, part = 0;
	size_t cache[MAX_CACHE_LEVEL + 1];
	glob_t g;
	FILE *f = fopen(PROC_CPUINFO, "r");

	if (f) {
		/* Only the first CPU: entries are separated by a blank line. */
		while (fgets(line, sizeof(line), f) && line[0] != '\n') {
			sscanf(line, "model name : %127[^\n]", model_name);
			sscanf(line, "vendor_id : %31s", vendor);
			sscanf(line, "cpu family : %d", &family);
			sscanf(line, "model : %d", &model);
			sscanf(line, "stepping : %d", &stepping);
			sscanf(line, "CPU implementer : %x", &implementer);
			sscanf(line, "CPU part : %x", &part);
		}
		fclose(f);
	}

	if (strcmp(vendor, "AuthenticAMD") == 0)
		microarch = amd_microarch(family, model);
	else if (implementer == 0x41)
		microarch = arm_microarch(part);
	/* On Intel the kernel reports the name itself. */
	if (!microarch && glob(SYSFS_PMU_GLOB, 0, NULL, &g) == 0) {
		if ((f = fopen(g.gl_pathv[0], "r")) != NULL) {
			if (fscanf(f, "%63s", pmu) == 1)
				microarch = pmu;
			fclose(f);
		}
		globfree(&g);
	}

	printf("CPU type           : %s\n", model_name[0] ? model_name : "unknown");
	printf("Microarchitecture  : %s", microarch ? microarch : "unknown");
	if (family >= 0)
		printf(" (family %d, model %d, stepping %d)", family, model, stepping);
	else if (implementer)
		printf(" (implementer 0x%x, part 0x%x)", implementer, part);
	printf("\n");

	cores = count_topology("thread_siblings_list");
	sockets = count_topology("core_siblings_list");
	if (cores > 0)
		printf("Physical cores     : %d (%d socket%s)\n", cores, sockets,
		       sockets == 1 ? "" : "s");
	else
		printf("Physical cores     : unknown\n");
	printf("Logical CPUs       : %ld\n", sysconf(_SC_NPROCESSORS_ONLN));

	highest = read_cache_levels(cache);
	if (highest == 0)
		printf("Cache              : unknown\n");
	for (level = 1; level <= highest; level++)
		if (cache[level] > 0)
			printf("L%d%s cache (total) : %.0f KiB\n", level,
			       level == 1 ? "d" : " ", cache[level] / 1024.0);
}

extern double mysecond();
extern void checkSTREAMresults();
#ifdef TUNED
extern void tuned_STREAM_Copy();
extern void tuned_STREAM_Scale(STREAM_TYPE scalar);
extern void tuned_STREAM_Add();
extern void tuned_STREAM_Triad(STREAM_TYPE scalar);
#endif
#ifdef _OPENMP
extern int omp_get_num_threads();
#endif
int
main(int argc, char **argv)
    {
    int			quantum, checktick();
    int			BytesPerWord;
    int			k;
    ssize_t		j;
    STREAM_TYPE		scalar;
    double		t, times[4][NTIMES];
    array_size = choose_array_size(argc, argv);
    init_array(array_size);
    /* --- SETUP --- determine precision and check timing --- */

    printf(HLINE);
    printf("STREAM variant (modified), based on STREAM version 5.10\n");
    printf(HLINE);
    print_cpu_info();
    printf(HLINE);
    BytesPerWord = sizeof(STREAM_TYPE);
    printf("This system uses %d bytes per array element.\n",
	BytesPerWord);

    printf(HLINE);
    printf("Array size = %llu (elements), Offset = %d (elements)\n" , (unsigned long long) array_size, OFFSET);
    printf("Memory per array = %.1f MiB (= %.1f GiB).\n", 
	BytesPerWord * ( (double) array_size / 1024.0/1024.0),
	BytesPerWord * ( (double) array_size / 1024.0/1024.0/1024.0));
    printf("Total memory required = %.1f MiB (= %.1f GiB).\n",
	(3.0 * BytesPerWord) * ( (double) array_size / 1024.0/1024.),
	(3.0 * BytesPerWord) * ( (double) array_size / 1024.0/1024./1024.));
    printf("Each kernel will be executed %d times.\n", NTIMES);
    printf(" The *best* time for each kernel (excluding the first iteration)\n"); 
    printf(" will be used to compute the reported bandwidth.\n");

#ifdef _OPENMP
    printf(HLINE);
#pragma omp parallel 
    {
#pragma omp master
	{
	    k = omp_get_num_threads();
	    printf ("Number of Threads requested = %i\n",k);
        }
    }
#endif

#ifdef _OPENMP
	k = 0;
#pragma omp parallel
#pragma omp atomic 
		k++;
    printf ("Number of Threads counted = %i\n",k);
#endif

    /* Get initial value for system clock. */
#pragma omp parallel for
    for (j=0; j<array_size; j++) {
	    a[j] = 1.0;
	    b[j] = 2.0;
	    c[j] = 0.0;
	}

    printf(HLINE);

    if  ( (quantum = checktick()) >= 1) 
	printf("Your clock granularity/precision appears to be "
	    "%d microseconds.\n", quantum);
    else {
	printf("Your clock granularity appears to be "
	    "less than one microsecond.\n");
	quantum = 1;
    }

    t = mysecond();
#pragma omp parallel for
    for (j = 0; j < array_size; j++)
		a[j] = 2.0E0 * a[j];
    t = 1.0E6 * (mysecond() - t);

    printf("Each test below will take on the order"
	" of %d microseconds.\n", (int) t  );
    printf("   (= %d clock ticks)\n", (int) (t/quantum) );
    printf("Increase the size of the arrays if this shows that\n");
    printf("you are not getting at least 20 clock ticks per test.\n");

    printf(HLINE);

    printf("WARNING -- The above is only a rough guideline.\n");
    printf("For best results, please be sure you know the\n");
    printf("precision of your system timer.\n");
    printf(HLINE);
    
    /*	--- MAIN LOOP --- repeat test cases NTIMES times --- */

    scalar = 3.0;
    for (k=0; k<NTIMES; k++)
	{
	times[0][k] = mysecond();
#ifdef TUNED
        tuned_STREAM_Copy();
#else
#pragma omp parallel for
	for (j=0; j<array_size; j++)
	    c[j] = a[j];
#endif
	times[0][k] = mysecond() - times[0][k];
	
	times[1][k] = mysecond();
#ifdef TUNED
        tuned_STREAM_Scale(scalar);
#else
#pragma omp parallel for
	for (j=0; j<array_size; j++)
	    b[j] = scalar*c[j];
#endif
	times[1][k] = mysecond() - times[1][k];
	
	times[2][k] = mysecond();
#ifdef TUNED
        tuned_STREAM_Add();
#else
#pragma omp parallel for
	for (j=0; j<array_size; j++)
	    c[j] = a[j]+b[j];
#endif
	times[2][k] = mysecond() - times[2][k];
	
	times[3][k] = mysecond();
#ifdef TUNED
        tuned_STREAM_Triad(scalar);
#else
#pragma omp parallel for
	for (j=0; j<array_size; j++)
	    a[j] = b[j]+scalar*c[j];
#endif
	times[3][k] = mysecond() - times[3][k];
	}

    /*	--- SUMMARY --- */

    for (k=1; k<NTIMES; k++) /* note -- skip first iteration */
	{
	for (j=0; j<4; j++)
	    {
	    avgtime[j] = avgtime[j] + times[j][k];
	    mintime[j] = MIN(mintime[j], times[j][k]);
	    maxtime[j] = MAX(maxtime[j], times[j][k]);
	    }
	}
    
    printf("Function    Best Rate MB/s  Avg time     Min time     Max time\n");
    for (j=0; j<4; j++) {
		avgtime[j] = avgtime[j]/(double)(NTIMES-1);

		printf("%s%12.1f  %11.6f  %11.6f  %11.6f\n", label[j],
	       1.0E-06 * bytes[j]/mintime[j],
	       avgtime[j],
	       mintime[j],
	       maxtime[j]);
    }
    printf(HLINE);

    /* --- Check Results --- */
    checkSTREAMresults();
    printf(HLINE);

    return 0;
}

# define	M	20

int
checktick()
    {
    int		i, minDelta, Delta;
    double	t1, t2, timesfound[M];

/*  Collect a sequence of M unique time values from the system. */

    for (i = 0; i < M; i++) {
	t1 = mysecond();
	while( ((t2=mysecond()) - t1) < 1.0E-6 )
	    ;
	timesfound[i] = t1 = t2;
	}

/*
 * Determine the minimum difference between these M values.
 * This result will be our estimate (in microseconds) for the
 * clock granularity.
 */

    minDelta = 1000000;
    for (i = 1; i < M; i++) {
	Delta = (int)( 1.0E6 * (timesfound[i]-timesfound[i-1]));
	minDelta = MIN(minDelta, MAX(Delta,0));
	}

   return(minDelta);
    }



/* A gettimeofday routine to give access to the wall
   clock timer on most UNIX-like systems.  */

#include <sys/time.h>
/*
double mysecond()
{
        struct timeval tp;
        struct timezone tzp;
        int i;

        i = gettimeofday(&tp,&tzp);
        return ( (double) tp.tv_sec + (double) tp.tv_usec * 1.e-6 );
}
*/
#ifndef abs
#define abs(a) ((a) >= 0 ? (a) : -(a))
#endif
void checkSTREAMresults ()
{
	STREAM_TYPE aj,bj,cj,scalar;
	STREAM_TYPE aSumErr,bSumErr,cSumErr;
	STREAM_TYPE aAvgErr,bAvgErr,cAvgErr;
	double epsilon;
	ssize_t	j;
	int	k,ierr,err;

    /* reproduce initialization */
	aj = 1.0;
	bj = 2.0;
	cj = 0.0;
    /* a[] is modified during timing check */
	aj = 2.0E0 * aj;
    /* now execute timing loop */
	scalar = 3.0;
	for (k=0; k<NTIMES; k++)
        {
            cj = aj;
            bj = scalar*cj;
            cj = aj+bj;
            aj = bj+scalar*cj;
        }

    /* accumulate deltas between observed and expected results */
	aSumErr = 0.0;
	bSumErr = 0.0;
	cSumErr = 0.0;
	for (j=0; j<array_size; j++) {
		aSumErr += abs(a[j] - aj);
		bSumErr += abs(b[j] - bj);
		cSumErr += abs(c[j] - cj);
		// if (j == 417) printf("Index 417: c[j]: %f, cj: %f\n",c[j],cj);	// MCCALPIN
	}
	aAvgErr = aSumErr / (STREAM_TYPE) array_size;
	bAvgErr = bSumErr / (STREAM_TYPE) array_size;
	cAvgErr = cSumErr / (STREAM_TYPE) array_size;

	if (sizeof(STREAM_TYPE) == 4) {
		epsilon = 1.e-6;
	}
	else if (sizeof(STREAM_TYPE) == 8) {
		epsilon = 1.e-13;
	}
	else {
		printf("WEIRD: sizeof(STREAM_TYPE) = %lu\n",sizeof(STREAM_TYPE));
		epsilon = 1.e-6;
	}

	err = 0;
	if (abs(aAvgErr/aj) > epsilon) {
		err++;
		printf ("Failed Validation on array a[], AvgRelAbsErr > epsilon (%e)\n",epsilon);
		printf ("     Expected Value: %e, AvgAbsErr: %e, AvgRelAbsErr: %e\n",aj,aAvgErr,abs(aAvgErr)/aj);
		ierr = 0;
		for (j=0; j<array_size; j++) {
			if (abs(a[j]/aj-1.0) > epsilon) {
				ierr++;
#ifdef VERBOSE
				if (ierr < 10) {
					printf("         array a: index: %ld, expected: %e, observed: %e, relative error: %e\n",
						j,aj,a[j],abs((aj-a[j])/aAvgErr));
				}
#endif
			}
		}
		printf("     For array a[], %d errors were found.\n",ierr);
	}
	if (abs(bAvgErr/bj) > epsilon) {
		err++;
		printf ("Failed Validation on array b[], AvgRelAbsErr > epsilon (%e)\n",epsilon);
		printf ("     Expected Value: %e, AvgAbsErr: %e, AvgRelAbsErr: %e\n",bj,bAvgErr,abs(bAvgErr)/bj);
		printf ("     AvgRelAbsErr > Epsilon (%e)\n",epsilon);
		ierr = 0;
		for (j=0; j<array_size; j++) {
			if (abs(b[j]/bj-1.0) > epsilon) {
				ierr++;
#ifdef VERBOSE
				if (ierr < 10) {
					printf("         array b: index: %ld, expected: %e, observed: %e, relative error: %e\n",
						j,bj,b[j],abs((bj-b[j])/bAvgErr));
				}
#endif
			}
		}
		printf("     For array b[], %d errors were found.\n",ierr);
	}
	if (abs(cAvgErr/cj) > epsilon) {
		err++;
		printf ("Failed Validation on array c[], AvgRelAbsErr > epsilon (%e)\n",epsilon);
		printf ("     Expected Value: %e, AvgAbsErr: %e, AvgRelAbsErr: %e\n",cj,cAvgErr,abs(cAvgErr)/cj);
		printf ("     AvgRelAbsErr > Epsilon (%e)\n",epsilon);
		ierr = 0;
		for (j=0; j<array_size; j++) {
			if (abs(c[j]/cj-1.0) > epsilon) {
				ierr++;
#ifdef VERBOSE
				if (ierr < 10) {
					printf("         array c: index: %ld, expected: %e, observed: %e, relative error: %e\n",
						j,cj,c[j],abs((cj-c[j])/cAvgErr));
				}
#endif
			}
		}
		printf("     For array c[], %d errors were found.\n",ierr);
	}
	if (err == 0) {
		printf ("Solution Validates: avg error less than %e on all three arrays\n",epsilon);
	}
#ifdef VERBOSE
	printf ("Results Validation Verbose Results: \n");
	printf ("    Expected a(1), b(1), c(1): %f %f %f \n",aj,bj,cj);
	printf ("    Observed a(1), b(1), c(1): %f %f %f \n",a[1],b[1],c[1]);
	printf ("    Rel Errors on a, b, c:     %e %e %e \n",abs(aAvgErr/aj),abs(bAvgErr/bj),abs(cAvgErr/cj));
#endif
}

#ifdef TUNED
/* stubs for "tuned" versions of the kernels */
void tuned_STREAM_Copy()
{
	ssize_t j;
#pragma omp parallel for
        for (j=0; j<array_size; j++)
            c[j] = a[j];
}

void tuned_STREAM_Scale(STREAM_TYPE scalar)
{
	ssize_t j;
#pragma omp parallel for
	for (j=0; j<array_size; j++)
	    b[j] = scalar*c[j];
}

void tuned_STREAM_Add()
{
	ssize_t j;
#pragma omp parallel for
	for (j=0; j<array_size; j++)
	    c[j] = a[j]+b[j];
}

void tuned_STREAM_Triad(STREAM_TYPE scalar)
{
	ssize_t j;
#pragma omp parallel for
	for (j=0; j<array_size; j++)
	    a[j] = b[j]+scalar*c[j];
}
/* end of stubs for the "tuned" versions of the kernels */
#endif
