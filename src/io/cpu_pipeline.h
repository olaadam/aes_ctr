#ifndef C01_CPU_PIPELINE_H
#define C01_CPU_PIPELINE_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include "c01/ctr.h"

typedef c01_ctr_status (*c01_chunk_fn)(void *fn_ctx, const uint8_t counter[16],
                                       const uint8_t *in, uint8_t *out, size_t n);

int c01_file_pipeline(FILE *input, FILE *output, const uint8_t initial_counter[16],
                      size_t buffer_bytes, c01_chunk_fn transform, void *fn_ctx);

int c01_cpu_file_pipeline(FILE *input, FILE *output,
                          const uint8_t key[16], const uint8_t initial_counter[16],
                          size_t buffer_bytes, int use_openmp);

#endif
