#define CL_TARGET_OPENCL_VERSION 300

#include <CL/cl.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <malloc.h>
#include <windows.h>
static double now(void)
{
    LARGE_INTEGER f, c;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&c);
    return (double)c.QuadPart / (double)f.QuadPart;
}
static void *alloc_aligned(size_t n) { return _aligned_malloc(n, 4096); }
static void free_aligned(void *p) { _aligned_free(p); }
#else
#include <time.h>
static double now(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec + (double)t.tv_nsec * 1e-9;
}
static void *alloc_aligned(size_t n) { return aligned_alloc(4096, (n + 4095) / 4096 * 4096); }
static void free_aligned(void *p) { free(p); }
#endif

#define MiB ((size_t)1 << 20)
#define MAX_RUNS 32

typedef struct { double call, wait, event, wall; } stage;

static double event_ms(cl_event e)
{
    cl_ulong b = 0, en = 0;
    clGetEventProfilingInfo(e, CL_PROFILING_COMMAND_START, sizeof(b), &b, NULL);
    clGetEventProfilingInfo(e, CL_PROFILING_COMMAND_END, sizeof(en), &en, NULL);
    return (double)(en - b) * 1e-6;
}

static int cmp_double(const void *a, const void *b)
{
    double x = *(const double *)a, y = *(const double *)b;
    return (x > y) - (x < y);
}

static double median(double *v, int n)
{
    qsort(v, (size_t)n, sizeof(double), cmp_double);
    return n % 2 ? v[n / 2] : 0.5 * (v[n / 2 - 1] + v[n / 2]);
}

/* Jeden transfer kawałka: czas wywołania (praca sterownika na CPU), czekania i zdarzenia GPU. */
static int transfer(cl_command_queue q, cl_mem d, int to_gpu, void *host, size_t n, stage *s)
{
    cl_event e = NULL;
    cl_int err;
    double t0 = now(), t1, t2;

    err = to_gpu ? clEnqueueWriteBuffer(q, d, CL_FALSE, 0, n, host, 0, NULL, &e)
                 : clEnqueueReadBuffer(q, d, CL_FALSE, 0, n, host, 0, NULL, &e);
    t1 = now();
    err |= clFinish(q);
    t2 = now();
    if (err != CL_SUCCESS) return 0;
    s->call += (t1 - t0) * 1e3;
    s->wait += (t2 - t1) * 1e3;
    s->event += event_ms(e);
    s->wall += (t2 - t0) * 1e3;
    clReleaseEvent(e);
    return 1;
}

static int series(FILE *csv, const char *mem, cl_command_queue q, cl_mem d, unsigned char *src,
                  unsigned char *dst, size_t n, size_t piece, int runs)
{
    double w[2][MAX_RUNS], ev[2][MAX_RUNS], call[2][MAX_RUNS];
    static const char *dir_names[] = {"h2d", "d2h"};
    int r, dir;

    for (r = 0; r <= runs; ++r) {
        stage s[2];
        size_t pos;
        memset(s, 0, sizeof(s));
        for (pos = 0; pos < n; pos += piece) {
            if (!transfer(q, d, 1, src + pos, piece, &s[0]) || !transfer(q, d, 0, dst + pos, piece, &s[1])) {
                return 0;
            }
        }
        if (r == 0) continue;
        for (dir = 0; dir < 2; ++dir) {
            w[dir][r - 1] = s[dir].wall;
            ev[dir][r - 1] = s[dir].event;
            call[dir][r - 1] = s[dir].call;
            if (csv != NULL) {
                fprintf(csv, "%s,%s,%zu,%zu,%d,%.3f,%.3f,%.3f,%.3f\n", dir_names[dir], mem, n, piece, r,
                        s[dir].call, s[dir].wait, s[dir].event, s[dir].wall);
            }
        }
    }
    for (dir = 0; dir < 2; ++dir) {
        printf("%-4s %-9s | kawalek %4zu MiB | wywolanie %6.1f ms | zdarzenie GPU %6.1f ms | zegar %6.1f ms\n",
               dir_names[dir], mem, piece / MiB, median(call[dir], runs), median(ev[dir], runs),
               median(w[dir], runs));
    }
    return 1;
}

int main(int argc, char **argv)
{
    size_t size_mib = argc > 1 ? (size_t)atoi(argv[1]) : 256;
    int runs = argc > 2 ? atoi(argv[2]) : 5;
    const char *csv_path = argc > 3 ? argv[3] : NULL;
    size_t n = size_mib * MiB, piece = 16 * MiB, i;
    cl_platform_id platforms[8];
    cl_uint nplat = 0, k;
    cl_device_id dev = NULL;
    cl_queue_properties props[] = {CL_QUEUE_PROPERTIES, CL_QUEUE_PROFILING_ENABLE, 0};
    cl_context ctx;
    cl_command_queue q;
    cl_mem d_piece, d_all, h_src, h_dst;
    unsigned char *a, *b, *pa, *pb;
    double t[MAX_RUNS];
    cl_int err;
    FILE *csv = NULL;
    char name[256] = "";
    int r, ok;

    if (runs < 1 || runs > MAX_RUNS) runs = 5;
    if (size_mib < 16 || size_mib % 16) {
        fprintf(stderr, "Usage: bench_transfer [size_mib (wielokrotnosc 16)] [runs] [csv]\n");
        return 2;
    }
    a = alloc_aligned(n);
    b = alloc_aligned(n);
    if (a == NULL || b == NULL) { fprintf(stderr, "out of memory\n"); return 2; }
    for (i = 0; i < n; ++i) a[i] = (unsigned char)(i * 2654435761u >> 13);
    memset(b, 0, n);

    clGetPlatformIDs(8, platforms, &nplat);
    for (k = 0; k < nplat && dev == NULL; ++k) {
        if (clGetDeviceIDs(platforms[k], CL_DEVICE_TYPE_GPU, 1, &dev, NULL) != CL_SUCCESS) dev = NULL;
    }
    if (dev == NULL) { fprintf(stderr, "no OpenCL GPU\n"); return 5; }
    clGetDeviceInfo(dev, CL_DEVICE_NAME, sizeof(name), name, NULL);
    ctx = clCreateContext(NULL, 1, &dev, NULL, NULL, &err);
    q = clCreateCommandQueueWithProperties(ctx, dev, props, &err);
    d_piece = clCreateBuffer(ctx, CL_MEM_READ_WRITE, piece, NULL, &err);
    d_all = clCreateBuffer(ctx, CL_MEM_READ_WRITE, n, NULL, &err);
    if (err != CL_SUCCESS) { fprintf(stderr, "OpenCL setup failed (%d)\n", err); return 5; }

    if (csv_path != NULL) {
        csv = fopen(csv_path, "w");
        if (csv == NULL) { perror(csv_path); return 2; }
        fprintf(csv, "test,mem,bytes,piece_bytes,run,call_ms,wait_ms,event_ms,wall_ms\n");
    }
    printf("Transfer %zu MiB, GPU: %s, mediana z %d\n", size_mib, name, runs);

    for (r = 0; r <= runs; ++r) {
        double t0 = now();
        memcpy(b, a, n);
        if (r) t[r - 1] = (now() - t0) * 1e3;
        if (r && csv != NULL) fprintf(csv, "memcpy,cpu,%zu,%zu,%d,,,,%.3f\n", n, n, r, t[r - 1]);
    }
    printf("memcpy CPU: %.1f ms\n", median(t, runs));

    ok = series(csv, "zwykla", q, d_piece, a, b, n, piece, runs) &&
         series(csv, "zwykla", q, d_all, a, b, n, n, runs);

    h_src = clCreateBuffer(ctx, CL_MEM_READ_ONLY | CL_MEM_ALLOC_HOST_PTR, n, NULL, &err);
    h_dst = clCreateBuffer(ctx, CL_MEM_WRITE_ONLY | CL_MEM_ALLOC_HOST_PTR, n, NULL, &err);
    pa = clEnqueueMapBuffer(q, h_src, CL_TRUE, CL_MAP_WRITE, 0, n, 0, NULL, NULL, &err);
    pb = clEnqueueMapBuffer(q, h_dst, CL_TRUE, CL_MAP_READ, 0, n, 0, NULL, NULL, &err);
    if (err != CL_SUCCESS) { fprintf(stderr, "pinned buffers failed (%d)\n", err); return 5; }
    memcpy(pa, a, n);
    ok = ok && series(csv, "przypieta", q, d_piece, pa, pb, n, piece, runs) &&
         series(csv, "przypieta", q, d_all, pa, pb, n, n, runs);
    ok = ok && memcmp(pb, a, n) == 0;
    printf("poprawnosc: %s\n", ok ? "OK" : "BLAD");

    clEnqueueUnmapMemObject(q, h_src, pa, 0, NULL, NULL);
    clEnqueueUnmapMemObject(q, h_dst, pb, 0, NULL, NULL);
    clFinish(q);
    clReleaseMemObject(h_dst);
    clReleaseMemObject(h_src);
    clReleaseMemObject(d_all);
    clReleaseMemObject(d_piece);
    clReleaseCommandQueue(q);
    clReleaseContext(ctx);
    free_aligned(a);
    free_aligned(b);
    if (csv != NULL) fclose(csv);
    return ok ? 0 : 1;
}
