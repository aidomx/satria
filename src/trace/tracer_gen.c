/* tracer_gen.c — lihat tracer_gen.h. */
#include "tracer_gen.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../portability.h"

static const char kHeader[] =
    "/* GENERATED dari src/trace/tracer.src oleh satria (run.gen tracer-src,\n"
    "   src/trace/tracer_gen.c).\n"
    "   Jangan edit manual; ubah tracer.src lalu regenerasi. */\n"
    "static const char kTracerSrc[] =\n";

static void setErr(char *errBuf, size_t errCap, const char *msg, const char *path) {
  if (!errBuf || errCap == 0) return;
  snprintf(errBuf, errCap, "%s: %s", msg, path ? path : "");
}

/* Pemetaan per byte setara `sed -e 's/\\/\\\\/g' -e 's/"/\"/g'`:
   '\' -> '\\', '"' -> '\"'. Urutan di sed (backslash dulu) tidak mengubah hasil
   karena escape kutip tidak menambah backslash yang kemudian ikut digandakan. */
static void emitEscaped(FILE *out, const char *s, size_t n) {
  for (size_t i = 0; i < n; i++) {
    char c = s[i];
    if (c == '\\') {
      fputs("\\\\", out);
    } else if (c == '"') {
      fputs("\\\"", out);
    } else {
      fputc(c, out);
    }
  }
}

bool traceGenSrcHeader(const char *in, const char *out, char *errBuf, size_t errCap) {
  FILE *fi = fopen(in, "rb");
  if (!fi) {
    setErr(errBuf, errCap, "gen tracer: input tidak ada", in);
    return false;
  }
  fseek(fi, 0, SEEK_END);
  long sz = ftell(fi);
  fseek(fi, 0, SEEK_SET);
  if (sz < 0) {
    fclose(fi);
    setErr(errBuf, errCap, "gen tracer: gagal membaca input", in);
    return false;
  }
  char *buf = malloc((size_t)sz + 1);
  if (!buf) {
    fclose(fi);
    setErr(errBuf, errCap, "gen tracer: kehabisan memori", in);
    return false;
  }
  size_t got = fread(buf, 1, (size_t)sz, fi);
  fclose(fi);
  buf[got] = '\0';

  char tmp[SATRIA_MAX_PATH * 2];
  snprintf(tmp, sizeof(tmp), "%s.tmp", out);
  FILE *fo = fopen(tmp, "wb");
  if (!fo) {
    free(buf);
    setErr(errBuf, errCap, "gen tracer: tidak bisa menulis", tmp);
    return false;
  }

  fputs(kHeader, fo);
  /* Setiap baris input (dipisah '\n') menjadi  `  "<escaped>\n"`.
     Baris terakhir tanpa '\n' tetap tanpa '\n' setelah `"`, seperti sed. */
  const char *p = buf, *end = buf + got;
  while (p < end) {
    const char *nl = memchr(p, '\n', (size_t)(end - p));
    size_t len = nl ? (size_t)(nl - p) : (size_t)(end - p);
    fputs("  \"", fo);
    emitEscaped(fo, p, len);
    fputs("\\n\"", fo);
    if (nl) {
      fputc('\n', fo);
      p = nl + 1;
    } else {
      p = end;
    }
  }
  fputs("  ;\n", fo);

  bool ok = fclose(fo) == 0;
  free(buf);
  if (!ok) {
    remove(tmp);
    setErr(errBuf, errCap, "gen tracer: gagal menutup berkas sementara", tmp);
    return false;
  }
  if (!fsRenameReplace(tmp, out)) {
    remove(tmp);
    setErr(errBuf, errCap, "gen tracer: gagal mengganti", out);
    return false;
  }
  return true;
}
