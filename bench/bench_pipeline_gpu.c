#include "c01/gpu.h"
#include "cpu_pipeline.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
static double now_seconds(void)
{
    LARGE_INTEGER f, c;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&c);
    return (double)c.QuadPart / (double)f.QuadPart;
}
static int64_t file_size(const char *path)
{
    FILE *f = fopen(path, "rb");
    int64_t n = -1;
    if (f && _fseeki64(f, 0, SEEK_END) == 0) n = _ftelli64(f);
    if (f) fclose(f);
    return n;
}
#else
#include <time.h>
static double now_seconds(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec + (double)t.tv_nsec * 1e-9;
}
static int64_t file_size(const char *path)
{
    FILE *f = fopen(path, "rb");
    int64_t n = -1;
    if (f && fseeko(f, 0, SEEK_END) == 0) n = (int64_t)ftello(f);
    if (f) fclose(f);
    return n;
}
#endif

#define MAX_RUNS 100
#define MAX_BUFFERS 32

typedef struct { c01_gpu *gpu; const uint8_t *key; c01_gpu_mem mem; } gpu_chunk_ctx;

static c01_ctr_status gpu_chunk(void *p, const uint8_t counter[16],
                                const uint8_t *in, uint8_t *out, size_t n)
{
    const gpu_chunk_ctx *c = (const gpu_chunk_ctx *)p;
    return c01_gpu_aes128_ctr_mem(c->gpu, c->key, counter, 0, in, out, n, 0, c->mem, NULL);
}

static int run_pipeline(const char *path, size_t buffer_bytes, gpu_chunk_ctx *c,
                        const uint8_t counter[16], double *elapsed)
{
    double start = now_seconds();
    FILE *input = fopen(path, "rb"), *output = tmpfile();
    int ok = input && output &&
             c01_file_pipeline(input, output, counter, buffer_bytes, gpu_chunk, c) == 0;
    if (input) fclose(input);
    if (output && fclose(output) != 0) ok = 0;
    *elapsed = now_seconds() - start;
    return ok;
}

static int cmp_double(const void *a, const void *b)
{
    double x = *(const double *)a, y = *(const double *)b;
    return (x > y) - (x < y);
}

static void stats(const double *v, int n, double *median, double *mean, double *stddev)
{
    double s[MAX_RUNS], sum = 0.0, sq = 0.0;
    int i;
    memcpy(s, v, (size_t)n * sizeof(double));
    qsort(s, (size_t)n, sizeof(double), cmp_double);
    *median = n % 2 ? s[n / 2] : 0.5 * (s[n / 2 - 1] + s[n / 2]);
    for (i = 0; i < n; ++i) sum += v[i];
    *mean = sum / n;
    for (i = 0; i < n; ++i) sq += (v[i] - *mean) * (v[i] - *mean);
    *stddev = n > 1 ? sqrt(sq / (n - 1)) : 0.0;
}

static void write_series(FILE *raw, FILE *summary, int64_t bytes, const char *mode, size_t buffer,
                         const double *v, int n)
{
    double med, mean, sd;
    int r;
    for (r = 0; r < n; ++r) {
        fprintf(raw, "%lld,%s,1,%zu,%d,%.9f,%.6f\n", (long long)bytes, mode, buffer, r + 1, v[r],
                bytes > 0 ? (double)bytes / v[r] / 1e9 : 0.0);
    }
    stats(v, n, &med, &mean, &sd);
    fprintf(summary, "%lld,%s,1,%zu,%d,%.9f,%.9f,%.9f,%.6f\n", (long long)bytes, mode, buffer, n,
            med, mean, sd, bytes > 0 ? (double)bytes / med / 1e9 : 0.0);
    printf("%10lld B | %-13s | bufor %8zu B | mediana %9.4f s | %6.3f GB/s\n", (long long)bytes, mode,
           buffer, med, bytes > 0 ? (double)bytes / med / 1e9 : 0.0);
}

static void usage(void)
{
    fprintf(stderr, "Usage: bench_pipeline_gpu <raw.csv> <summary.csv> <runs> <buffers,...> <file> [file ...]\n");
}

int main(int argc, char **argv)
{
    static const uint8_t key[16] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15};
    static const uint8_t counter[16] = {0};
    static const c01_gpu_mem mems[] = {C01_GPU_COPY, C01_GPU_ZEROCOPY};
    static const char *mem_names[] = {"gpu-copy", "gpu-zerocopy"};
    size_t buffers[MAX_BUFFERS], buffer_count = 0, b;
    double samples[MAX_RUNS], warmup;
    FILE *raw, *summary;
    c01_gpu *gpu = NULL;
    char *list, *token;
    int runs, r, f, m;

    if (argc < 6) { usage(); return 2; }
    runs = atoi(argv[3]);
    if (runs < 1 || runs > MAX_RUNS) { usage(); return 2; }
    list = argv[4];
    for (token = strtok(list, ","); token && buffer_count < MAX_BUFFERS; token = strtok(NULL, ",")) {
        buffers[buffer_count] = (size_t)strtoull(token, NULL, 10);
        if (buffers[buffer_count] < 16 || buffers[buffer_count] % 16) { usage(); return 2; }
        ++buffer_count;
    }

    raw = fopen(argv[1], "w");
    summary = fopen(argv[2], "w");
    if (!raw || !summary) { perror("CSV"); return 2; }
    fprintf(raw, "FileSizeBytes,Mode,Threads,BufferBytes,Run,Seconds,ThroughputGBps\n");
    fprintf(summary, "FileSizeBytes,Mode,Threads,BufferBytes,Samples,MedianSeconds,MeanSeconds,StdDevSeconds,MedianThroughputGBps\n");

    for (r = 0; r <= runs; ++r) {
        double t0 = now_seconds();
        c01_gpu *g = c01_gpu_create();
        double dt = now_seconds() - t0;
        if (!g) { fprintf(stderr, "no OpenCL GPU\n"); return 5; }
        if (r) samples[r - 1] = dt;
        else warmup = dt;
        if (gpu) c01_gpu_destroy(gpu);
        gpu = g;
    }
    printf("GPU: %s\n", c01_gpu_device_name(gpu));
    write_series(raw, summary, 0, "opencl-start-cold", 0, &warmup, 1);
    write_series(raw, summary, 0, "opencl-start-warm", 0, samples, runs);

    for (f = 5; f < argc; ++f) {
        int64_t bytes = file_size(argv[f]);
        if (bytes < 0) { fprintf(stderr, "cannot read %s\n", argv[f]); return 1; }
        for (b = 0; b < buffer_count; ++b) {
            for (m = 0; m < 2; ++m) {
                gpu_chunk_ctx c;
                c.gpu = gpu;
                c.key = key;
                c.mem = mems[m];
                if (!run_pipeline(argv[f], buffers[b], &c, counter, &warmup)) {
                    fprintf(stderr, "pipeline failed: %s\n", argv[f]);
                    return 1;
                }
                for (r = 0; r < runs; ++r) {
                    if (!run_pipeline(argv[f], buffers[b], &c, counter, &samples[r])) {
                        fprintf(stderr, "pipeline failed: %s\n", argv[f]);
                        return 1;
                    }
                }
                write_series(raw, summary, bytes, mem_names[m], buffers[b], samples, runs);
            }
        }
    }

    c01_gpu_destroy(gpu);
    if (fclose(raw) != 0 || fclose(summary) != 0) { perror("CSV"); return 1; }
    return 0;
}
