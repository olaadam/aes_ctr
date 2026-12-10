#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#endif

#include "c01/ctr.h"
#include "cpu_pipeline.h"

#include <errno.h>
#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <omp.h>
#include <math.h>

#ifdef _WIN32
#include <windows.h>
static double now_seconds(void)
{
    LARGE_INTEGER frequency, value;
    QueryPerformanceFrequency(&frequency);
    QueryPerformanceCounter(&value);
    return (double)value.QuadPart / (double)frequency.QuadPart;
}
static int seek_end(FILE *f) { return _fseeki64(f, 0, SEEK_END); }
static int64_t tell_file(FILE *f) { return _ftelli64(f); }
#else
#include <time.h>
static double now_seconds(void)
{
    struct timespec value;
    clock_gettime(CLOCK_MONOTONIC, &value);
    return (double)value.tv_sec + (double)value.tv_nsec * 1e-9;
}
static int seek_end(FILE *f) { return fseeko(f, 0, SEEK_END); }
static int64_t tell_file(FILE *f) { return (int64_t)ftello(f); }
#endif

#define MAX_INPUTS 64
#define MAX_SETTINGS 32

static int parse_hex(const char *text, unsigned char *out, size_t bytes)
{
    size_t i;
    if (!text || strlen(text) != bytes * 2) return 0;
    for (i = 0; i < bytes; ++i) {
        unsigned int hi, lo;
        char a = text[2 * i], b = text[2 * i + 1];
        if (a >= '0' && a <= '9') hi = (unsigned int)(a - '0');
        else if (a >= 'a' && a <= 'f') hi = (unsigned int)(a - 'a' + 10);
        else if (a >= 'A' && a <= 'F') hi = (unsigned int)(a - 'A' + 10);
        else return 0;
        if (b >= '0' && b <= '9') lo = (unsigned int)(b - '0');
        else if (b >= 'a' && b <= 'f') lo = (unsigned int)(b - 'a' + 10);
        else if (b >= 'A' && b <= 'F') lo = (unsigned int)(b - 'A' + 10);
        else return 0;
        out[i] = (unsigned char)((hi << 4) | lo);
    }
    return 1;
}

static int parse_list(const char *text, size_t *values, size_t *count, size_t max_count)
{
    char *copy, *token, *context = NULL;
    size_t used = 0;
    if (!text || !*text) return 0;
    copy = (char *)malloc(strlen(text) + 1);
    if (!copy) return 0;
    strcpy(copy, text);
#ifdef _WIN32
    token = strtok_s(copy, ",", &context);
#else
    token = strtok_r(copy, ",", &context);
#endif
    while (token) {
        char *end = NULL;
        unsigned long long parsed;
        errno = 0;
        parsed = strtoull(token, &end, 10);
        if (errno || end == token || *end || parsed == 0 || used == max_count) {
            free(copy);
            return 0;
        }
        values[used++] = (size_t)parsed;
#ifdef _WIN32
        token = strtok_s(NULL, ",", &context);
#else
        token = strtok_r(NULL, ",", &context);
#endif
    }
    free(copy);
    *count = used;
    return used != 0;
}

static int compare_double(const void *a, const void *b)
{
    double x = *(const double *)a, y = *(const double *)b;
    return (x > y) - (x < y);
}

static double median_copy(const double *samples, size_t count)
{
    double *copy = (double *)malloc(count * sizeof(*copy));
    double result;
    if (!copy) return 0.0;
    memcpy(copy, samples, count * sizeof(*copy));
    qsort(copy, count, sizeof(*copy), compare_double);
    result = count % 2 ? copy[count / 2] : (copy[count / 2 - 1] + copy[count / 2]) / 2.0;
    free(copy);
    return result;
}

static int run_pipeline(const char *path, uint64_t file_bytes, size_t buffer_bytes,
                        int parallel, int threads, const unsigned char key[16],
                        const unsigned char initial_counter[16], double *elapsed)
{
    FILE *input = NULL, *output = NULL;
    int ok = 0;
    double start;

    if (buffer_bytes < 16) return 0;
    omp_set_num_threads(threads);
    start = now_seconds();
    input = fopen(path, "rb");
    output = tmpfile();
    if (!input || !output) goto cleanup;
    if (c01_cpu_file_pipeline(input, output, key, initial_counter,
                              buffer_bytes, parallel) != 0) goto cleanup;
    if (fclose(input) != 0) { input = NULL; goto cleanup; }
    input = NULL;
    if (fclose(output) != 0) { output = NULL; goto cleanup; }
    output = NULL;
    *elapsed = now_seconds() - start;
    ok = 1;

cleanup:
    if (input) fclose(input);
    if (output) fclose(output);
    (void)file_bytes;
    return ok;
}

static void usage(FILE *f)
{
    fprintf(f, "Usage: bench_pipeline_cpu --input <file> [--input <file> ...] "
               "--key <32-hex> --ctr <32-hex> --buffers <bytes,...> "
               "--threads <n,...> --runs <n> --raw <csv> --summary <csv>\n");
}

int main(int argc, char **argv)
{
    const char *inputs[MAX_INPUTS], *raw_path = NULL, *summary_path = NULL;
    const char *key_text = NULL, *ctr_text = NULL, *buffer_text = NULL, *thread_text = NULL;
    size_t input_count = 0, buffers[MAX_SETTINGS], buffer_count = 0;
    size_t threads_list[MAX_SETTINGS], thread_count = 0, runs = 5, i, b, t, mode;
    unsigned char key[16], ctr[16];
    FILE *raw = NULL, *summary = NULL;
    int arg, valid = 1;

    for (arg = 1; arg < argc; ++arg) {
        if (!strcmp(argv[arg], "--input") && arg + 1 < argc && input_count < MAX_INPUTS) inputs[input_count++] = argv[++arg];
        else if (!strcmp(argv[arg], "--key") && arg + 1 < argc) key_text = argv[++arg];
        else if (!strcmp(argv[arg], "--ctr") && arg + 1 < argc) ctr_text = argv[++arg];
        else if (!strcmp(argv[arg], "--buffers") && arg + 1 < argc) buffer_text = argv[++arg];
        else if (!strcmp(argv[arg], "--threads") && arg + 1 < argc) thread_text = argv[++arg];
        else if (!strcmp(argv[arg], "--runs") && arg + 1 < argc) runs = (size_t)strtoull(argv[++arg], NULL, 10);
        else if (!strcmp(argv[arg], "--raw") && arg + 1 < argc) raw_path = argv[++arg];
        else if (!strcmp(argv[arg], "--summary") && arg + 1 < argc) summary_path = argv[++arg];
        else { valid = 0; break; }
    }
    if (!input_count || !raw_path || !summary_path || runs == 0 || runs > 100 ||
        !parse_hex(key_text, key, sizeof(key)) || !parse_hex(ctr_text, ctr, sizeof(ctr)) ||
        !parse_list(buffer_text, buffers, &buffer_count, MAX_SETTINGS) ||
        !parse_list(thread_text, threads_list, &thread_count, MAX_SETTINGS)) valid = 0;
    for (i = 0; valid && i < buffer_count; ++i) if (buffers[i] < 16 || buffers[i] % 16) valid = 0;
    for (i = 0; valid && i < thread_count; ++i) if (threads_list[i] > 1024) valid = 0;
    if (!valid) { usage(stderr); return 2; }

    raw = fopen(raw_path, "w");
    summary = fopen(summary_path, "w");
    if (!raw || !summary) { perror("opening CSV output"); if (raw) fclose(raw); if (summary) fclose(summary); return 2; }
    fprintf(raw, "FileSizeBytes,Mode,Threads,BufferBytes,Run,Seconds,ThroughputGBps\n");
    fprintf(summary, "FileSizeBytes,Mode,Threads,BufferBytes,Samples,MedianSeconds,MeanSeconds,StdDevSeconds,MedianThroughputGBps\n");

    for (i = 0; i < input_count; ++i) {
        FILE *probe = fopen(inputs[i], "rb");
        int64_t end;
        uint64_t file_bytes;
    if (!probe) {
        fprintf(stderr, "Cannot open input file\n");
        fclose(raw); fclose(summary); return 1;
    }
    if (seek_end(probe) != 0 || (end = tell_file(probe)) < 0) {
        fclose(probe);
            fprintf(stderr, "Cannot read input file or determine its size\n");
            fclose(raw); fclose(summary); return 1;
        }
    if (fclose(probe) != 0) {
        fprintf(stderr, "Cannot close input file\n");
        fclose(raw); fclose(summary); return 1;
    }
        file_bytes = (uint64_t)end;
        for (b = 0; b < buffer_count; ++b) {
            for (mode = 0; mode < 2; ++mode) {
                size_t mode_threads = mode == 0 ? 1 : thread_count;
                for (t = 0; t < mode_threads; ++t) {
                    int thread_value = mode == 0 ? 1 : (int)threads_list[t];
                    double *samples = (double *)malloc(runs * sizeof(*samples));
                    double mean = 0.0, sum_squared = 0.0, stddev, median, throughput;
                    double warmup_seconds;
                    size_t run;
                    if (!samples) { fprintf(stderr, "Cannot allocate timing samples\n"); fclose(raw); fclose(summary); return 2; }
                    if (!run_pipeline(inputs[i], file_bytes, buffers[b], mode != 0,
                                      thread_value, key, ctr, &warmup_seconds)) {
                        fprintf(stderr, "Pipeline warm-up failed for %" PRIu64 "-byte input\n", file_bytes);
                        free(samples); fclose(raw); fclose(summary); return 1;
                    }
                    for (run = 0; run < runs; ++run) {
                        if (!run_pipeline(inputs[i], file_bytes, buffers[b], mode != 0,
                                          thread_value, key, ctr, &samples[run])) {
                            fprintf(stderr, "Pipeline failed for %" PRIu64 "-byte input\n", file_bytes);
                            free(samples); fclose(raw); fclose(summary); return 1;
                        }
                        fprintf(raw, "%" PRIu64 ",%s,%d,%zu,%zu,%.9f,%.6f\n",
                                file_bytes, mode ? "openmp" : "serial", thread_value,
                                buffers[b], run + 1, samples[run],
                                samples[run] > 0 ? (double)file_bytes / samples[run] / 1e9 : 0.0);
                    }
                    for (run = 0; run < runs; ++run) mean += samples[run];
                    mean /= (double)runs;
                    for (run = 0; run < runs; ++run) {
                        double delta = samples[run] - mean;
                        sum_squared += delta * delta;
                    }
                    stddev = runs > 1 ? sqrt(sum_squared / (double)(runs - 1)) : 0.0;
                    median = median_copy(samples, runs);
                    throughput = median > 0 ? (double)file_bytes / median / 1e9 : 0.0;
                    fprintf(summary, "%" PRIu64 ",%s,%d,%zu,%zu,%.9f,%.9f,%.9f,%.6f\n",
                            file_bytes, mode ? "openmp" : "serial", thread_value,
                            buffers[b], runs, median, mean, stddev, throughput);
                    printf("%" PRIu64 " bytes, %s, %d threads, %zu-byte buffer: median %.6f s, %.3f GB/s (%zu samples)\n",
                           file_bytes, mode ? "OpenMP" : "serial", thread_value,
                           buffers[b], median, throughput, runs);
                    free(samples);
                }
            }
        }
    }
    if (fclose(raw) != 0 || fclose(summary) != 0) { perror("closing CSV"); return 1; }
    return 0;
}
