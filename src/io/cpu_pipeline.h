#ifndef C01_CPU_PIPELINE_H
#define C01_CPU_PIPELINE_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

int c01_cpu_file_pipeline(FILE *input, FILE *output,
                          const uint8_t key[16], const uint8_t initial_counter[16],
                          size_t buffer_bytes, int use_openmp);

#endif
