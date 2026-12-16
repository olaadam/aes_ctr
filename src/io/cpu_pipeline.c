#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#endif

#include "cpu_pipeline.h"
#include "c01/ctr.h"

#include <errno.h>
#include <string.h>

#ifdef _WIN32
#include <malloc.h>
#include <windows.h>
static void *pipeline_alloc(size_t n) { return _aligned_malloc(n, 4096); }
static void pipeline_free(void *p) { _aligned_free(p); }
typedef CRITICAL_SECTION pipeline_mutex;
typedef CONDITION_VARIABLE pipeline_condition;
typedef HANDLE pipeline_thread;
#define mutex_init(m) (InitializeCriticalSection(m), 0)
#define mutex_destroy(m) DeleteCriticalSection(m)
#define mutex_lock(m) EnterCriticalSection(m)
#define mutex_unlock(m) LeaveCriticalSection(m)
#define cond_init(c) (InitializeConditionVariable(c), 0)
#define cond_destroy(c) ((void)(c))
#define cond_wait(c, m) SleepConditionVariableCS((c), (m), INFINITE)
#define cond_signal(c) WakeConditionVariable(c)
#define cond_broadcast(c) WakeAllConditionVariable(c)
static DWORD WINAPI reader_entry(LPVOID arg);
#else
#include <pthread.h>
#include <stdlib.h>
static void *pipeline_alloc(size_t n) { return aligned_alloc(4096, (n + 4095) / 4096 * 4096); }
static void pipeline_free(void *p) { free(p); }
typedef pthread_mutex_t pipeline_mutex;
typedef pthread_cond_t pipeline_condition;
typedef pthread_t pipeline_thread;
#define mutex_init(m) pthread_mutex_init((m), NULL)
#define mutex_destroy(m) pthread_mutex_destroy(m)
#define mutex_lock(m) pthread_mutex_lock(m)
#define mutex_unlock(m) pthread_mutex_unlock(m)
#define cond_init(c) pthread_cond_init((c), NULL)
#define cond_destroy(c) pthread_cond_destroy(c)
#define cond_wait(c, m) pthread_cond_wait((c), (m))
#define cond_signal(c) pthread_cond_signal(c)
#define cond_broadcast(c) pthread_cond_broadcast(c)
static void *reader_entry(void *arg);
#endif

enum { SLOT_FREE, SLOT_READY, SLOT_END, SLOT_ERROR };

typedef struct {
    FILE *input;
    uint8_t *buffers[2];
    size_t lengths[2];
    size_t capacity;
    int states[2];
    int cancelled;
    pipeline_mutex mutex;
    pipeline_condition changed;
} reader_context;

static void *reader_run(reader_context *ctx)
{
    unsigned int sequence = 0;
    for (;;) {
        unsigned int slot = sequence & 1u;
        size_t used = 0;
        int state;
        mutex_lock(&ctx->mutex);
        while (ctx->states[slot] != SLOT_FREE && !ctx->cancelled)
            cond_wait(&ctx->changed, &ctx->mutex);
        if (ctx->cancelled) { mutex_unlock(&ctx->mutex); break; }
        mutex_unlock(&ctx->mutex);

        /* Fill the slot completely unless EOF/error; this keeps every
           non-final chunk on a 16-byte counter boundary. */
        while (used < ctx->capacity) {
            size_t got = fread(ctx->buffers[slot] + used, 1, ctx->capacity - used, ctx->input);
            used += got;
            if (got == 0) break;
        }
        state = used ? SLOT_READY : (ferror(ctx->input) ? SLOT_ERROR : SLOT_END);

        mutex_lock(&ctx->mutex);
        ctx->lengths[slot] = used;
        ctx->states[slot] = state;
        cond_broadcast(&ctx->changed);
        mutex_unlock(&ctx->mutex);
        if (state != SLOT_READY) break;
        ++sequence;
    }
    return NULL;
}

#ifdef _WIN32
static DWORD WINAPI reader_entry(LPVOID arg)
{
    (void)reader_run((reader_context *)arg);
    return 0;
}
#else
static void *reader_entry(void *arg) { return reader_run((reader_context *)arg); }
#endif

static int counter_add(uint8_t counter[16], size_t blocks)
{
    size_t carry = blocks;
    int i;
    for (i = 15; i >= 0 && carry; --i) {
        size_t sum = (size_t)counter[i] + (carry & 0xffu);
        counter[i] = (uint8_t)sum;
        carry = (carry >> 8) + (sum >> 8);
    }
    return carry == 0;
}

static int start_reader(reader_context *ctx, pipeline_thread *thread)
{
#ifdef _WIN32
    *thread = CreateThread(NULL, 0, reader_entry, ctx, 0, NULL);
    return *thread != NULL;
#else
    return pthread_create(thread, NULL, reader_entry, ctx) == 0;
#endif
}

static void join_reader(pipeline_thread thread)
{
#ifdef _WIN32
    WaitForSingleObject(thread, INFINITE);
    CloseHandle(thread);
#else
    pthread_join(thread, NULL);
#endif
}

int c01_file_pipeline(FILE *input, FILE *output, const uint8_t initial_counter[16],
                      size_t buffer_bytes, c01_chunk_fn transform, void *fn_ctx)
{
    reader_context ctx;
    pipeline_thread thread;
    uint8_t *outbuf = NULL, counter[16];
    size_t capacity = buffer_bytes - buffer_bytes % 16;
    unsigned int sequence = 0;
    int started = 0, exhausted = 0, failed = 0, sync_ready = 0;

    memset(&ctx, 0, sizeof(ctx));
    ctx.input = input;
    ctx.capacity = capacity;
    if (capacity == 0) return 0;
    ctx.buffers[0] = (uint8_t *)pipeline_alloc(capacity);
    ctx.buffers[1] = (uint8_t *)pipeline_alloc(capacity);
    outbuf = (uint8_t *)pipeline_alloc(capacity);
    if (!ctx.buffers[0] || !ctx.buffers[1] || !outbuf) { failed = 1; goto cleanup; }
    if (mutex_init(&ctx.mutex) != 0) { failed = 1; goto cleanup; }
    if (cond_init(&ctx.changed) != 0) { mutex_destroy(&ctx.mutex); failed = 1; goto cleanup; }
    sync_ready = 1;
    memcpy(counter, initial_counter, sizeof(counter));
    if (!start_reader(&ctx, &thread)) { fprintf(stderr, "Cannot start file reader thread\n"); failed = 1; goto cleanup; }
    started = 1;

    for (;;) {
        unsigned int slot = sequence & 1u;
        size_t amount;
        int state;
        mutex_lock(&ctx.mutex);
        while (ctx.states[slot] == SLOT_FREE) cond_wait(&ctx.changed, &ctx.mutex);
        state = ctx.states[slot];
        amount = ctx.lengths[slot];
        mutex_unlock(&ctx.mutex);
        if (state == SLOT_END) break;
        if (state == SLOT_ERROR) { perror("read"); failed = 1; break; }
        if (exhausted) { fprintf(stderr, "CTR counter range exhausted\n"); failed = 1; break; }

        {
            c01_ctr_status status = transform(fn_ctx, counter, ctx.buffers[slot], outbuf, amount);
            if (status != C01_CTR_OK) {
                fprintf(stderr, "CTR processing failed: %s\n", c01_ctr_status_string(status));
                failed = 1;
            } else if (fwrite(outbuf, 1, amount, output) != amount) {
                perror("write");
                failed = 1;
            }
        }
        if (!failed && amount == capacity) exhausted = !counter_add(counter, amount / 16);

        mutex_lock(&ctx.mutex);
        ctx.states[slot] = SLOT_FREE;
        cond_broadcast(&ctx.changed);
        mutex_unlock(&ctx.mutex);
        if (failed) break;
        ++sequence;
    }

    if (failed) {
        mutex_lock(&ctx.mutex);
        ctx.cancelled = 1;
        cond_broadcast(&ctx.changed);
        mutex_unlock(&ctx.mutex);
    }
    if (started) { join_reader(thread); started = 0; }
    if (!failed && fflush(output) != 0) { perror("flush"); failed = 1; }

cleanup:
    if (started) {
        mutex_lock(&ctx.mutex);
        ctx.cancelled = 1;
        cond_broadcast(&ctx.changed);
        mutex_unlock(&ctx.mutex);
        join_reader(thread);
    }
    if (sync_ready) { cond_destroy(&ctx.changed); mutex_destroy(&ctx.mutex); }
    pipeline_free(ctx.buffers[0]); pipeline_free(ctx.buffers[1]); pipeline_free(outbuf);
    return failed ? 1 : 0;
}

typedef struct { const uint8_t *key; int use_openmp; } cpu_chunk_ctx;

static c01_ctr_status cpu_chunk(void *p, const uint8_t counter[16],
                                const uint8_t *in, uint8_t *out, size_t n)
{
    const cpu_chunk_ctx *c = (const cpu_chunk_ctx *)p;
    return c->use_openmp ? c01_aes128_ctr_transform_omp(c->key, counter, in, out, n)
                         : c01_aes128_ctr_transform(c->key, counter, in, out, n);
}

int c01_cpu_file_pipeline(FILE *input, FILE *output, const uint8_t key[16],
                          const uint8_t initial_counter[16], size_t buffer_bytes,
                          int use_openmp)
{
    cpu_chunk_ctx c;
    c.key = key;
    c.use_openmp = use_openmp;
    return c01_file_pipeline(input, output, initial_counter, buffer_bytes, cpu_chunk, &c);
}
