#pragma once
/* tracer_gen.h — generator src/trace/tracer_src.h dari src/trace/tracer.src.
 *
 * Port C dari scripts/gen_tracer_src.sh (yang memakai sh + sed). Port ini
 * byte-identik dengan skrip lama untuk input yang sama, tetapi tidak bergantung
 * pada shell atau sed, sehingga hasilnya sama di Linux, macOS, dan Windows.
 *
 * Dipanggil dari tes lewat `run.gen tracer-src <in> <out>` (src/test/exec.c).
 * Tulis ke berkas sementara lalu ganti atomik. Bila gagal, errBuf berisi
 * penjelasan singkat. */

#include <stdbool.h>
#include <stddef.h>

bool traceGenSrcHeader(const char *in, const char *out, char *errBuf, size_t errCap);
