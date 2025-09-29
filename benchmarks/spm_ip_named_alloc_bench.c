/*
 * benchmarks/src/spm_ip_named_alloc_bench.c
 *
 * Cross-platform baseline benchmark for spm_ip_shm_named_allocate.
 * Merges POSIX and Windows implementations into a single file that
 * compiles on both platforms.
 *
 * Usage, features and options same as original POSIX/Windows versions.
 */

#if defined(_WIN32) || defined(_WIN64)
#define PLATFORM_WINDOWS 1
#else
#define PLATFORM_POSIX 1
#endif

#if PLATFORM_POSIX
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <inttypes.h>
#include <stdbool.h>
#include <time.h>
#include <pthread.h>
#include <errno.h>
#include <sys/resource.h>
#include <sys/types.h>
#include <unistd.h>
#include <sys/stat.h>
#endif

#if PLATFORM_WINDOWS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <inttypes.h>
#include <stdbool.h>
#include <psapi.h>
#endif

#include <math.h>

#include "spm_ip_shm.h"

#ifndef DEFAULT_TOTAL_ALLOCS
#define DEFAULT_TOTAL_ALLOCS 1000000
#endif

typedef enum {
    SCENARIO_ALLOC_ONLY = 0,
    SCENARIO_ALLOC_FREE,
    SCENARIO_REPEAT_SAME,
    SCENARIO_REPEAT_DIFF
} scenario_t;

typedef enum {
    NAME_STRATEGY_NUMERIC = 0,
    NAME_STRATEGY_FIXED
} name_strategy_t;

#if PLATFORM_POSIX
typedef struct {
    uint64_t *latencies_ns;
    size_t count;
    size_t capacity;
    pthread_mutex_t lock;
    size_t success_count;
    size_t fail_count;
} thread_stats_t;
#else
typedef struct {
    uint64_t *latencies_ns;
    size_t count;
    size_t capacity;
    CRITICAL_SECTION cs;
    size_t success_count;
    size_t fail_count;
} thread_stats_t;
#endif

typedef struct {
    int thread_id;
    size_t ops;
    size_t size;
    scenario_t scenario;
    name_strategy_t name_strategy;
    const char *shm_name;
    spm_ip_shm_mgr_t *mgr;
    thread_stats_t *stats;
    const char *name_prefix;
} thread_arg_t;

/* High-resolution timer (ns) */
#if PLATFORM_POSIX
static inline uint64_t now_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}
#else
static double perf_freq = 0.0;
static void init_perf_freq(void) {
    if (perf_freq == 0.0) {
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        perf_freq = (double)f.QuadPart;
    }
}
static inline uint64_t now_ns(void) {
    LARGE_INTEGER v;
    QueryPerformanceCounter(&v);
    init_perf_freq();
    double seconds = (double)v.QuadPart / perf_freq;
    return (uint64_t)(seconds * 1e9);
}
#endif

/* stats helpers */
static void stats_init(thread_stats_t *s) {
    if (!s) return;
    s->latencies_ns = NULL;
    s->count = 0;
    s->capacity = 0;
    s->success_count = 0;
    s->fail_count = 0;
#if PLATFORM_POSIX
    pthread_mutex_init(&s->lock, NULL);
#else
    InitializeCriticalSection(&s->cs);
#endif
}

static void stats_free(thread_stats_t *s) {
    if (!s) return;
    free(s->latencies_ns);
    s->latencies_ns = NULL;
    s->count = 0;
    s->capacity = 0;
#if PLATFORM_POSIX
    pthread_mutex_destroy(&s->lock);
#else
    DeleteCriticalSection(&s->cs);
#endif
}

static void stats_record(thread_stats_t *s, uint64_t ns) {
    if (!s) return;
#if PLATFORM_POSIX
    pthread_mutex_lock(&s->lock);
#else
    EnterCriticalSection(&s->cs);
#endif
    if (s->count >= s->capacity) {
        size_t newcap = s->capacity ? s->capacity * 2 : 1024;
        uint64_t *tmp = realloc(s->latencies_ns, newcap * sizeof(uint64_t));
        if (!tmp) {
#if PLATFORM_POSIX
            pthread_mutex_unlock(&s->lock);
#else
            LeaveCriticalSection(&s->cs);
#endif
            return;
        }
        s->latencies_ns = tmp;
        s->capacity = newcap;
    }
    s->latencies_ns[s->count++] = ns;
#if PLATFORM_POSIX
    pthread_mutex_unlock(&s->lock);
#else
    LeaveCriticalSection(&s->cs);
#endif
}

/* simple percentile helper */
static uint64_t percentile(uint64_t *arr, size_t n, double pct) {
    if (n == 0) return 0;
    double idx = (n - 1) * pct;
    size_t lo = (size_t)floor(idx);
    size_t hi = (size_t)ceil(idx);
    if (hi >= n) hi = n - 1;
    double frac = idx - lo;
    uint64_t v = (uint64_t)((1.0 - frac) * arr[lo] + frac * arr[hi]);
    return v;
}

/* memory sampling */
static void read_mem_kb(long *vmrss_kb, long *vmpeak_kb) {
    *vmrss_kb = -1;
    *vmpeak_kb = -1;
#if PLATFORM_POSIX
#ifdef __linux__
    FILE *f = fopen("/proc/self/status", "r");
    if (!f) return;
    char line[256];
    while (fgets(line, sizeof(line), f)) {
        if (strncmp(line, "VmRSS:", 6) == 0) {
            long v = 0;
            if (sscanf(line + 6, "%ld", &v) == 1) *vmrss_kb = v;
        } else if (strncmp(line, "VmPeak:", 7) == 0) {
            long v = 0;
            if (sscanf(line + 7, "%ld", &v) == 1) *vmpeak_kb = v;
        }
    }
    fclose(f);
#endif
#else
    PROCESS_MEMORY_COUNTERS pmc;
    if (GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof(pmc))) {
        *vmrss_kb = (long)(pmc.WorkingSetSize / 1024);
        *vmpeak_kb = (long)(pmc.PeakWorkingSetSize / 1024);
    }
#endif
}

/* CPU sampling */
static void read_cpu_times(double *user_s, double *sys_s, /* optional for POSIX */ struct rusage *ru) {
    *user_s = 0.0;
    *sys_s = 0.0;
#if PLATFORM_POSIX
    if (ru) {
        *user_s = ru->ru_utime.tv_sec + ru->ru_utime.tv_usec / 1e6;
        *sys_s = ru->ru_stime.tv_sec + ru->ru_stime.tv_usec / 1e6;
    }
#else
    HANDLE h = GetCurrentProcess();
    FILETIME ftCreate, ftExit, ftKernel, ftUser;
    if (GetProcessTimes(h, &ftCreate, &ftExit, &ftKernel, &ftUser)) {
        ULARGE_INTEGER ku, kk;
        ku.LowPart = ftUser.dwLowDateTime;
        ku.HighPart = ftUser.dwHighDateTime;
        kk.LowPart = ftKernel.dwLowDateTime;
        kk.HighPart = ftKernel.dwHighDateTime;
        *user_s = (double)ku.QuadPart * 1e-7;
        *sys_s = (double)kk.QuadPart * 1e-7;
    }
#endif
}

/* comparator for qsort */
static int cmp_u64(const void *pa, const void *pb) {
    uint64_t a = *(const uint64_t*)pa;
    uint64_t b = *(const uint64_t*)pb;
    if (a < b) return -1;
    if (a > b) return 1;
    return 0;
}

/* worker */
#if PLATFORM_POSIX
static void *worker_thread(void *arg) {
#else
static DWORD WINAPI worker_thread_win(LPVOID arg) {
#endif
    thread_arg_t *t = (thread_arg_t*)arg;
#if PLATFORM_POSIX
    if (!t) return NULL;
#else
    if (!t) return 0;
#endif
    size_t ops = t->ops;
    size_t thread_id = (size_t)t->thread_id;
    spm_ip_shm_mgr_t *mgr = t->mgr;
    thread_stats_t *stats = t->stats;
    const char *prefix = t->name_prefix ? t->name_prefix : "bench_obj";
    char namebuf[256];

    for (size_t i = 0; i < ops; ++i) {
        if (t->name_strategy == NAME_STRATEGY_NUMERIC) {
            snprintf(namebuf, sizeof(namebuf), "%s_t%zu_i%zu", prefix, thread_id, i);
        } else {
            snprintf(namebuf, sizeof(namebuf), "%s_t%zu", prefix, thread_id);
        }
        void *addr = NULL;
        uint64_t t0 = now_ns();
        spm_ip_error_t rc = spm_ip_shm_named_allocate(mgr, namebuf, t->size, &addr);
        uint64_t t1 = now_ns();
#if PLATFORM_POSIX
        if (rc == SPM_IP_SUCCESS && addr != NULL) {
            stats_record(stats, t1 - t0);
            __sync_fetch_and_add(&stats->success_count, 1);
            if (t->scenario == SCENARIO_ALLOC_FREE) {
                spm_ip_shm_named_deallocate(mgr, namebuf);
            } else if (t->scenario == SCENARIO_REPEAT_SAME) {
                spm_ip_shm_named_deallocate(mgr, namebuf);
            }
        } else {
            __sync_fetch_and_add(&stats->fail_count, 1);
            if (rc != SPM_IP_SUCCESS && t->name_strategy == NAME_STRATEGY_FIXED) {
                spm_ip_shm_named_deallocate(mgr, namebuf);
                uint64_t r0 = now_ns();
                spm_ip_error_t rc2 = spm_ip_shm_named_allocate(mgr, namebuf, t->size, &addr);
                uint64_t r1 = now_ns();
                if (rc2 == SPM_IP_SUCCESS && addr != NULL) {
                    stats_record(stats, r1 - r0);
                    __sync_fetch_and_add(&stats->success_count, 1);
                    if (t->scenario != SCENARIO_ALLOC_ONLY) {
                        spm_ip_shm_named_deallocate(mgr, namebuf);
                    }
                }
            }
        }
#else
        if (rc == SPM_IP_SUCCESS && addr != NULL) {
            stats_record(stats, t1 - t0);
            InterlockedIncrement((volatile LONG*)&stats->success_count);
            if (t->scenario == SCENARIO_ALLOC_FREE) {
                spm_ip_shm_named_deallocate(mgr, namebuf);
            } else if (t->scenario == SCENARIO_REPEAT_SAME) {
                spm_ip_shm_named_deallocate(mgr, namebuf);
            }
        } else {
            InterlockedIncrement((volatile LONG*)&stats->fail_count);
            if (rc != SPM_IP_SUCCESS && t->name_strategy == NAME_STRATEGY_FIXED) {
                spm_ip_shm_named_deallocate(mgr, namebuf);
                uint64_t r0 = now_ns();
                spm_ip_error_t rc2 = spm_ip_shm_named_allocate(mgr, namebuf, t->size, &addr);
                uint64_t r1 = now_ns();
                if (rc2 == SPM_IP_SUCCESS && addr != NULL) {
                    stats_record(stats, r1 - r0);
                    InterlockedIncrement((volatile LONG*)&stats->success_count);
                    if (t->scenario != SCENARIO_ALLOC_ONLY) {
                        spm_ip_shm_named_deallocate(mgr, namebuf);
                    }
                }
            }
        }
#endif
    }

#if PLATFORM_POSIX
    return NULL;
#else
    return 0;
#endif
}

/* combine per-thread stats */
static uint64_t *combine_and_sort(thread_stats_t **arr, int nthreads, size_t *out_n) {
    size_t total = 0;
    for (int i = 0; i < nthreads; ++i) total += arr[i]->count;
    uint64_t *res = malloc(sizeof(uint64_t) * (total ? total : 1));
    if (!res) { *out_n = 0; return NULL; }
    size_t idx = 0;
    for (int i = 0; i < nthreads; ++i) {
        for (size_t j = 0; j < arr[i]->count; ++j) {
            res[idx++] = arr[i]->latencies_ns[j];
        }
    }
    qsort(res, total, sizeof(uint64_t), cmp_u64);
    *out_n = total;
    return res;
}

/* compute and print JSON */
#if PLATFORM_POSIX
static void compute_and_print_stats_json(uint64_t *arr, size_t n, uint64_t total_time_ns, size_t total_ops, struct rusage *ru_start, struct rusage *ru_end, long vmrss_before_kb, long vmrss_after_kb, const char *out_path) {
    double total_sec = (double)total_time_ns / 1e9;
    uint64_t sum = 0;
    uint64_t maxv = 0;
    for (size_t i = 0; i < n; ++i) { sum += arr[i]; if (arr[i] > maxv) maxv = arr[i]; }
    double avg_ns = n ? ((double)sum / n) : 0.0;
    uint64_t median_ns = n ? percentile(arr, n, 0.5) : 0;
    uint64_t p95_ns = n ? percentile(arr, n, 0.95) : 0;
    uint64_t p99_ns = n ? percentile(arr, n, 0.99) : 0;
    double throughput = total_sec > 0.0 ? ((double)total_ops / total_sec) : 0.0;

    double usr_sec = 0.0, sys_sec = 0.0;
    if (ru_start && ru_end) {
        double usr0 = ru_start->ru_utime.tv_sec + ru_start->ru_utime.tv_usec / 1e6;
        double sys0 = ru_start->ru_stime.tv_sec + ru_start->ru_stime.tv_usec / 1e6;
        double usr1 = ru_end->ru_utime.tv_sec + ru_end->ru_utime.tv_usec / 1e6;
        double sys1 = ru_end->ru_stime.tv_sec + ru_end->ru_stime.tv_usec / 1e6;
        usr_sec = usr1 - usr0;
        sys_sec = sys1 - sys0;
    }

    printf("{\n");
    printf("  \"total_time_s\": %.6f,\n", total_sec);
    printf("  \"total_ops\": %" PRIu64 ",\n", (uint64_t)total_ops);
    printf("  \"throughput_ops_per_s\": %.2f,\n", throughput);
    printf("  \"avg_latency_ns\": %.2f,\n", avg_ns);
    printf("  \"median_latency_ns\": %" PRIu64 ",\n", median_ns);
    printf("  \"p95_latency_ns\": %" PRIu64 ",\n", p95_ns);
    printf("  \"p99_latency_ns\": %" PRIu64 ",\n", p99_ns);
    printf("  \"max_latency_ns\": %" PRIu64 ",\n", maxv);
    printf("  \"cpu_user_s\": %.6f,\n", usr_sec);
    printf("  \"cpu_sys_s\": %.6f,\n", sys_sec);
    if (vmrss_before_kb >= 0) printf("  \"vmrss_before_kb\": %ld,\n", vmrss_before_kb);
    if (vmrss_after_kb >= 0) printf("  \"vmrss_after_kb\": %ld,\n", vmrss_after_kb);
    printf("  \"latencies_count\": %zu\n", n);
    printf("}\n");

    /* optionally write to out_path if specified */
    if (out_path) {
        FILE *f = fopen(out_path, "w");
        if (f) {
            fprintf(f, "{\n");
            fprintf(f, "  \"total_time_s\": %.6f,\n", total_sec);
            fprintf(f, "  \"total_ops\": %" PRIu64 ",\n", (uint64_t)total_ops);
            fprintf(f, "  \"throughput_ops_per_s\": %.2f,\n", throughput);
            fprintf(f, "  \"avg_latency_ns\": %.2f,\n", avg_ns);
            fprintf(f, "  \"median_latency_ns\": %" PRIu64 ",\n", median_ns);
            fprintf(f, "  \"p95_latency_ns\": %" PRIu64 ",\n", p95_ns);
            fprintf(f, "  \"p99_latency_ns\": %" PRIu64 ",\n", p99_ns);
            fprintf(f, "  \"max_latency_ns\": %" PRIu64 ",\n", maxv);
            fprintf(f, "  \"cpu_user_s\": %.6f,\n", usr_sec);
            fprintf(f, "  \"cpu_sys_s\": %.6f,\n", sys_sec);
            if (vmrss_before_kb >= 0) fprintf(f, "  \"vmrss_before_kb\": %ld,\n", vmrss_before_kb);
            if (vmrss_after_kb >= 0) fprintf(f, "  \"vmrss_after_kb\": %ld,\n", vmrss_after_kb);
            fprintf(f, "  \"latencies_count\": %zu\n", n);
            fprintf(f, "}\n");
            fclose(f);
        }
    }
}
#else
static void compute_and_print_stats_json(uint64_t *arr, size_t n, uint64_t total_time_ns, size_t total_ops, double usr_s, double sys_s, long vmrss_before_kb, long vmrss_after_kb, const char *out_path) {
    double total_sec = (double)total_time_ns / 1e9;
    uint64_t sum = 0;
    uint64_t maxv = 0;
    for (size_t i = 0; i < n; ++i) { sum += arr[i]; if (arr[i] > maxv) maxv = arr[i]; }
    double avg_ns = n ? ((double)sum / n) : 0.0;
    uint64_t median_ns = n ? percentile(arr, n, 0.5) : 0;
    uint64_t p95_ns = n ? percentile(arr, n, 0.95) : 0;
    uint64_t p99_ns = n ? percentile(arr, n, 0.99) : 0;
    double throughput = total_sec > 0.0 ? ((double)total_ops / total_sec) : 0.0;

    printf("{\n");
    printf("  \"total_time_s\": %.6f,\n", total_sec);
    printf("  \"total_ops\": %" PRIu64 ",\n", (uint64_t)total_ops);
    printf("  \"throughput_ops_per_s\": %.2f,\n", throughput);
    printf("  \"avg_latency_ns\": %.2f,\n", avg_ns);
    printf("  \"median_latency_ns\": %" PRIu64 ",\n", median_ns);
    printf("  \"p95_latency_ns\": %" PRIu64 ",\n", p95_ns);
    printf("  \"p99_latency_ns\": %" PRIu64 ",\n", p99_ns);
    printf("  \"max_latency_ns\": %" PRIu64 ",\n", maxv);
    printf("  \"cpu_user_s\": %.6f,\n", usr_s);
    printf("  \"cpu_sys_s\": %.6f,\n", sys_s);
    if (vmrss_before_kb >= 0) printf("  \"vmrss_before_kb\": %ld,\n", vmrss_before_kb);
    if (vmrss_after_kb >= 0) printf("  \"vmrss_after_kb\": %ld,\n", vmrss_after_kb);
    printf("  \"latencies_count\": %zu\n", n);
    printf("}\n");

    if (out_path) {
        FILE *f = fopen(out_path, "w");
        if (f) {
            fprintf(f, "{\n");
            fprintf(f, "  \"total_time_s\": %.6f,\n", total_sec);
            fprintf(f, "  \"total_ops\": %" PRIu64 ",\n", (uint64_t)total_ops);
            fprintf(f, "  \"throughput_ops_per_s\": %.2f,\n", throughput);
            fprintf(f, "  \"avg_latency_ns\": %.2f,\n", avg_ns);
            fprintf(f, "  \"median_latency_ns\": %" PRIu64 ",\n", median_ns);
            fprintf(f, "  \"p95_latency_ns\": %" PRIu64 ",\n", p95_ns);
            fprintf(f, "  \"p99_latency_ns\": %" PRIu64 ",\n", p99_ns);
            fprintf(f, "  \"max_latency_ns\": %" PRIu64 ",\n", maxv);
            fprintf(f, "  \"cpu_user_s\": %.6f,\n", usr_s);
            fprintf(f, "  \"cpu_sys_s\": %.6f,\n", sys_s);
            if (vmrss_before_kb >= 0) fprintf(f, "  \"vmrss_before_kb\": %ld,\n", vmrss_before_kb);
            if (vmrss_after_kb >= 0) fprintf(f, "  \"vmrss_after_kb\": %ld,\n", vmrss_after_kb);
            fprintf(f, "  \"latencies_count\": %zu\n", n);
            fprintf(f, "}\n");
            fclose(f);
        }
    }
}
#endif

static scenario_t parse_scenario(const char *s) {
    if (!s) return SCENARIO_ALLOC_ONLY;
    if (strcmp(s, "alloc_only") == 0) return SCENARIO_ALLOC_ONLY;
    if (strcmp(s, "alloc_free") == 0) return SCENARIO_ALLOC_FREE;
    if (strcmp(s, "repeat_same") == 0) return SCENARIO_REPEAT_SAME;
    if (strcmp(s, "repeat_diff") == 0) return SCENARIO_REPEAT_DIFF;
    return SCENARIO_ALLOC_ONLY;
}

static name_strategy_t parse_name_strategy(const char *s) {
    if (!s) return NAME_STRATEGY_NUMERIC;
    if (strcmp(s, "numeric") == 0) return NAME_STRATEGY_NUMERIC;
    if (strcmp(s, "fixed") == 0) return NAME_STRATEGY_FIXED;
    return NAME_STRATEGY_NUMERIC;
}

static void print_usage(const char *argv0) {
    fprintf(stderr,
        "Usage: %s [options]\n"
        "Options:\n"
        "  --shm-name NAME         shared memory name (default: bench_shm)\n"
        "  --shm-size BYTES        shared memory size (default: 256MB)\n"
        "  --total N               total allocations (default: %d)\n"
        "  --threads T             number of threads (default: 1)\n"
        "  --size BYTES            object size (default: 64)\n"
        "  --scenario NAME         alloc_only|alloc_free|repeat_same|repeat_diff (default alloc_only)\n"
        "  --name-strategy S       numeric|fixed (default numeric)\n"
        "  --name-prefix P         name prefix (default bench_obj)\n"
        "  --repeat R              repeat whole test R times (default 1)\n"
        "  --out FILE              write JSON output to FILE (also prints to stdout)\n"
        "  --csv                   also output a compact CSV line to stdout\n"
        "  --help\n",
        argv0, DEFAULT_TOTAL_ALLOCS);
}

int main(int argc, char **argv) {
    const char *shm_name = "bench_spm_ip_shm";
    size_t shm_size = 256 * 1024 * 1024;
    size_t total_allocs = DEFAULT_TOTAL_ALLOCS;
    int threads = 1;
    size_t obj_size = 64;
    const char *scenario_s = "alloc_only";
    const char *name_strategy_s = "numeric";
    const char *name_prefix = "bench_obj";
    int repeat = 1;
    const char *out_file = NULL;
    bool want_csv = false;

    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--shm-name") == 0 && i+1 < argc) shm_name = argv[++i];
        else if (strcmp(argv[i], "--shm-size") == 0 && i+1 < argc) shm_size = (size_t)atoll(argv[++i]);
        else if (strcmp(argv[i], "--total") == 0 && i+1 < argc) total_allocs = (size_t)atoll(argv[++i]);
        else if (strcmp(argv[i], "--threads") == 0 && i+1 < argc) threads = atoi(argv[++i]);
        else if (strcmp(argv[i], "--size") == 0 && i+1 < argc) obj_size = (size_t)atoll(argv[++i]);
        else if (strcmp(argv[i], "--scenario") == 0 && i+1 < argc) scenario_s = argv[++i];
        else if (strcmp(argv[i], "--name-strategy") == 0 && i+1 < argc) name_strategy_s = argv[++i];
        else if (strcmp(argv[i], "--name-prefix") == 0 && i+1 < argc) name_prefix = argv[++i];
        else if (strcmp(argv[i], "--repeat") == 0 && i+1 < argc) repeat = atoi(argv[++i]);
        else if (strcmp(argv[i], "--out") == 0 && i+1 < argc) out_file = argv[++i];
        else if (strcmp(argv[i], "--csv") == 0) want_csv = true;
        else if (strcmp(argv[i], "--help") == 0) { print_usage(argv[0]); return 0; }
        else { print_usage(argv[0]); return 1; }
    }

    scenario_t scenario = parse_scenario(scenario_s);
    name_strategy_t name_strategy = parse_name_strategy(name_strategy_s);

    spm_ip_shm_mgr_t *mgr = NULL;
    if (spm_ip_create_shm(&mgr, shm_name, shm_size) != SPM_IP_SUCCESS) {
        if (spm_ip_open_shm(&mgr, shm_name) != SPM_IP_SUCCESS) {
            fprintf(stderr, "Failed to create/open shm '%s' size=%zu\n", shm_name, shm_size);
            return 2;
        }
    }

#if PLATFORM_POSIX
    pthread_t *tids = calloc(threads, sizeof(pthread_t));
#else
    HANDLE *threads_h = calloc(threads, sizeof(HANDLE));
#endif
    thread_arg_t *targs = calloc(threads, sizeof(thread_arg_t));
    thread_stats_t **tstats = calloc(threads, sizeof(thread_stats_t*));

    for (int r = 0; r < repeat; ++r) {
        long vmrss_before_kb = -1, vmpeak_before_kb = -1;
#if PLATFORM_POSIX
        read_mem_kb(&vmrss_before_kb, &vmpeak_before_kb);
        struct rusage ru_start, ru_end;
        getrusage(RUSAGE_SELF, &ru_start);
#else
        read_mem_kb(&vmrss_before_kb, &vmpeak_before_kb);
        double usr_before = 0.0, sys_before = 0.0;
        read_cpu_times(&usr_before, &sys_before, NULL);
#endif

        for (int i = 0; i < threads; ++i) {
            tstats[i] = malloc(sizeof(thread_stats_t));
            stats_init(tstats[i]);
        }

        size_t base_ops = total_allocs / (size_t)threads;
        size_t rem = total_allocs % (size_t)threads;

        uint64_t t_start = now_ns();

#if PLATFORM_POSIX
        for (int i = 0; i < threads; ++i) {
            size_t myops = base_ops + (i < (int)rem ? 1 : 0);
            targs[i].thread_id = i;
            targs[i].ops = myops;
            targs[i].size = obj_size;
            targs[i].scenario = scenario;
            targs[i].name_strategy = name_strategy;
            targs[i].shm_name = shm_name;
            targs[i].mgr = mgr;
            targs[i].stats = tstats[i];
            targs[i].name_prefix = name_prefix;
            int rc = pthread_create(&tids[i], NULL, worker_thread, &targs[i]);
            if (rc != 0) {
                fprintf(stderr, "pthread_create failed: %s\n", strerror(rc));
            }
        }
        for (int i = 0; i < threads; ++i) pthread_join(tids[i], NULL);
#else
        for (int i = 0; i < threads; ++i) {
            size_t myops = base_ops + (i < (int)rem ? 1 : 0);
            targs[i].thread_id = i;
            targs[i].ops = myops;
            targs[i].size = obj_size;
            targs[i].scenario = scenario;
            targs[i].name_strategy = name_strategy;
            targs[i].shm_name = shm_name;
            targs[i].mgr = mgr;
            targs[i].stats = tstats[i];
            targs[i].name_prefix = name_prefix;
            threads_h[i] = CreateThread(NULL, 0, worker_thread_win, &targs[i], 0, NULL);
            if (!threads_h[i]) {
                fprintf(stderr, "CreateThread failed: %lu\n", GetLastError());
            }
        }
        WaitForMultipleObjects((DWORD)threads, threads_h, TRUE, INFINITE);
#endif

        uint64_t t_end = now_ns();
        uint64_t elapsed_ns = t_end - t_start;

#if PLATFORM_POSIX
        getrusage(RUSAGE_SELF, &ru_end);
        double usr_sec = 0.0, sys_sec = 0.0;
        read_cpu_times(&usr_sec, &sys_sec, &ru_start); /* compute deltas below */
        /* compute deltas from ru_start/ru_end */
        double usr0 = ru_start.ru_utime.tv_sec + ru_start.ru_utime.tv_usec / 1e6;
        double sys0 = ru_start.ru_stime.tv_sec + ru_start.ru_stime.tv_usec / 1e6;
        double usr1 = ru_end.ru_utime.tv_sec + ru_end.ru_utime.tv_usec / 1e6;
        double sys1 = ru_end.ru_stime.tv_sec + ru_end.ru_stime.tv_usec / 1e6;
        double usr_delta = usr1 - usr0;
        double sys_delta = sys1 - sys0;
#else
        double usr_after = 0.0, sys_after = 0.0;
        read_cpu_times(&usr_after, &sys_after, NULL);
        double usr_delta = usr_after - usr_before;
        double sys_delta = sys_after - sys_before;
#endif

        long vmrss_after_kb = -1, vmpeak_after_kb = -1;
        read_mem_kb(&vmrss_after_kb, &vmpeak_after_kb);

        size_t combined_n = 0;
        uint64_t *combined = combine_and_sort(tstats, threads, &combined_n);

        size_t total_success = 0;
        size_t total_fail = 0;
        for (int i = 0; i < threads; ++i) {
            total_success += tstats[i]->success_count;
            total_fail += tstats[i]->fail_count;
        }

#if PLATFORM_POSIX
        compute_and_print_stats_json(combined, combined_n, elapsed_ns, total_success, &ru_start, NULL, vmrss_before_kb, vmrss_after_kb, out_file);
#else
        compute_and_print_stats_json(combined, combined_n, elapsed_ns, total_success, usr_delta, sys_delta, vmrss_before_kb, vmrss_after_kb, out_file);
#endif

        if (want_csv) {
            double total_sec = (double)elapsed_ns / 1e9;
            double throughput = total_sec > 0.0 ? ((double)total_success / total_sec) : 0.0;
            printf("csv,%s,%zu,%d,%zu,%.6f,%.2f,%zu,%zu\n", scenario_s, total_allocs, threads, obj_size, total_sec, throughput, total_success, total_fail);
        }

        free(combined);

        for (int i = 0; i < threads; ++i) {
            stats_free(tstats[i]);
            free(tstats[i]);
            tstats[i] = NULL;
        }
    }

#if PLATFORM_POSIX
    free(tids);
#else
    free(threads_h);
#endif
    free(targs);
    free(tstats);

    spm_ip_delete_shm_mgr(&mgr);

    return 0;
}