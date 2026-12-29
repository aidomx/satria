/*
 * cmds_fast — mesin fast-state: scan snapshot, stamp input,\n * hash, dan penulisan state (entri build.state di fingerprint.cache).
 * Dipisah dari cmds_state.c (audit refactor: berkas kandidat >600 baris).
 * Definisi & semantik lihat cmds_internal.h.
 */
#include "cmds_internal.h"
#include "../log/report_blob.h"
#include "../cache/artifact.h"
#include "../cache/state_blob.h"
#include "../cache/router.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef _WIN32
#include <errno.h>
#include <unistd.h>
#include <sys/wait.h>
#endif

#include "../background.h"
#include "../cache/cache_store.h"
#include "../commands.h"
#include "../uses/workspace.h"
#include "../compdb.h"
#include "../deps.h"
#include "../compile.h"
#include "../embed_ld_cache.h"
#include "../portability.h"
#include "../util.h"

/* ==================== Fast no-op snapshot ==================== */
/* Dua snapshot per fase build (kini keduanya entri cache, bukan file sendiri):
   - `build.state`  : fase binary (satria / -w fase 2), entri di
                      .satria/caches/fingerprint.cache — target = binary.
   - `build.lib.state` (nama entri di lib.cache): fase library workspace
                      (cmdBuildEx libOnly), .satria/caches/lib.cache —
     target = library proyek (atau tanpa target bila proyek tak meminta
     library; state-nya murni "semua input & object masih sama").
   Dengan state fase library, no-op `satria -w` tidak membayar loadConfig +
   scan fingerprint + decide penuh per proyek (miniws: jalur ringan). */
/* Tipe FastState/FastStamp dan BUILD_STATE_MAGIC ada di cmds_internal.h. */

void fastStateFree(FastState *s) {
  free(s->stamps);
  memset(s, 0, sizeof(*s));
}

typedef struct {
  List list;
  int *slots; /* index path + 1; 0 = kosong */
  size_t cap;
  bool failed;
} FastPathSet;

static uint64_t fastPathHash(const char *s) {
  uint64_t h = 14695981039346656037ULL;
  for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
    h ^= *p;
    h *= 1099511628211ULL;
  }
  return h;
}

static bool fastPathSetGrow(FastPathSet *paths) {
  size_t cap = paths->cap ? paths->cap * 2 : 256;
  int *slots = calloc(cap, sizeof(*slots));
  if (!slots) return false;
  for (int i = 0; i < paths->list.count; i++) {
    size_t at = (size_t)fastPathHash(paths->list.items[i]) & (cap - 1);
    while (slots[at]) at = (at + 1) & (cap - 1);
    slots[at] = i + 1;
  }
  free(paths->slots);
  paths->slots = slots;
  paths->cap = cap;
  return true;
}

static bool fastStampAdd(FastPathSet *paths, const char *path) {
  if (paths->failed) return false;
  if (!paths->cap || ((size_t)paths->list.count + 1) * 10 >= paths->cap * 7) {
    if (!fastPathSetGrow(paths)) {
      paths->failed = true;
      return false;
    }
  }
  size_t at = (size_t)fastPathHash(path) & (paths->cap - 1);
  while (paths->slots[at]) {
    int idx = paths->slots[at] - 1;
    if (strcmp(paths->list.items[idx], path) == 0) return true;
    at = (at + 1) & (paths->cap - 1);
  }
  if (!listAdd(&paths->list, path)) {
    paths->failed = true;
    return false;
  }
  paths->slots[at] = paths->list.count;
  return true;
}

static void fastPathSetFree(FastPathSet *paths) {
  listFree(&paths->list);
  free(paths->slots);
  memset(paths, 0, sizeof(*paths));
}

static void fastCollectTree(const char *dir, FastPathSet *paths) {
  if (!fsDirExists(dir)) return;
  fastStampAdd(paths, dir);
  List dirs = {0}, files = {0};
  listReserve(&dirs, 1024);
  listReserve(&files, 1024);
  fsListDir(dir, &dirs, &files);
  for (int i = 0; i < files.count; i++)
    fastStampAdd(paths, files.items[i]);
  for (int i = 0; i < dirs.count; i++)
    fastCollectTree(dirs.items[i], paths);
  listFree(&dirs);
  listFree(&files);
}

/* Header yang benar-benar dikonsumsi source harus ikut fast-state walaupun
   berada di luar sources/includeDirs/headerInternal. Pakai graph dependensi
   yang sama dengan keputusan incremental (depfile .d bila tersedia, scanner
   sebagai fallback), bukan menelusuri semua direktori header secara global. */
static void fastCollectDepPath(const char *path, void *ctx) {
  FastPathSet *paths = (FastPathSet *)ctx;
  if (path && *path) fastStampAdd(paths, path);
}

/* FNV-1a 64 atas isi file (streaming 4KB) — padanan wsStartupHash.
   Dipakai bukti sentuh: stamp beda tapi hash sama -> entri tetap valid dan
   stamp di-PATCH, tanpa rebuild (design/startup.md §4). 0 = tak terbaca. */
uint64_t fastStateHash(const char *path) {
  FILE *fp = fopen(path, "rb");
  if (!fp) return 0;
  uint64_t h = 14695981039346656037ULL;
  unsigned char buf[4096];
  size_t n;
  while ((n = fread(buf, 1, sizeof(buf), fp)) > 0)
    for (size_t i = 0; i < n; i++) {
      h ^= buf[i];
      h *= 1099511628211ULL;
    }
  fclose(fp);
  return h;
}

/* Pemapilan fastStateHash untuk validator workspace/lib (cmds_wsstate.c):
   bukti sentuh di jalur incremental lama memakai hash yang sama. */
uint64_t cmdsStateFileHash(const char *path) { return fastStateHash(path); }

/* Satu entri hasil stamp fast-state; layout tetap agar aman menyeberang pipe. */
typedef struct {
  int64_t mtime;
  long long size;
  uint64_t content;
  int isDir;
} FastStampWire;

static void fastStampOne(const char *path, FastStampWire *w) {
  w->mtime = -1;
  w->size = 0;
  w->content = 0;
  w->isDir = 0;
  int64_t mt = 0;
  long long sz = 0;
  bool isDir = false;
  if (!fsStampNsSizeKind(path, &mt, &sz, &isDir)) return;
  w->mtime = mt;
  w->size = sz;
  w->isDir = isDir ? 1 : 0;
  if (!w->isDir) w->content = fastStateHash(path);
}

/* Cari stamp state sebelumnya dalam O(1) rata-rata. Saat incremental relink,
   hash konten file yang mtime+ukurannya tidak berubah dapat dipakai ulang;
   gate dan deps snapshot memakai shortcut mtime yang sama. */
static int *fastStampIndexBuild(const FastState *s, size_t *capOut) {
  *capOut = 0;
  if (!s || s->count <= 0) return NULL;
  size_t cap = 512;
  while (cap < (size_t)s->count * 2) cap <<= 1;
  int *slots = calloc(cap, sizeof(*slots));
  if (!slots) return NULL;
  for (int i = 0; i < s->count; i++) {
    size_t at = (size_t)fastPathHash(s->stamps[i].path) & (cap - 1);
    while (slots[at]) at = (at + 1) & (cap - 1);
    slots[at] = i + 1;
  }
  *capOut = cap;
  return slots;
}

static const FastStamp *fastStampIndexFind(const FastState *s, const int *slots,
                                           size_t cap, const char *path) {
  if (!s || !slots || !cap) return NULL;
  size_t at = (size_t)fastPathHash(path) & (cap - 1);
  while (slots[at]) {
    const FastStamp *st = &s->stamps[slots[at] - 1];
    if (strcmp(st->path, path) == 0) return st;
    at = (at + 1) & (cap - 1);
  }
  return NULL;
}

static void fastStampReuseOne(const char *path, const FastState *previous,
                              const int *index, size_t indexCap,
                              FastStampWire *w) {
  w->mtime = -1;
  w->size = 0;
  w->content = 0;
  w->isDir = 0;
  int64_t mt = 0;
  long long sz = 0;
  bool isDir = false;
  if (!fsStampNsSizeKind(path, &mt, &sz, &isDir)) return;
  w->mtime = mt;
  w->size = sz;
  w->isDir = isDir ? 1 : 0;
  if (w->isDir) return;
  const FastStamp *old = fastStampIndexFind(previous, index, indexCap, path);
  if (old && old->kind == 'F' && old->mtime == mt && old->size == sz) {
    w->content = old->content;
    return;
  }
  w->content = fastStateHash(path);
}

#ifndef _WIN32
/* Stamp input dalam jumlah besar diproses paralel (maksimal 8 child).
   Pada save incremental, hash file yang stamp-nya tetap dipakai ulang;
   cold save atau file baru/berubah tetap membaca isi. Gagal fork/pipe
   -> seluruh irisan diulang serial oleh pemanggil. */
static bool fastStampFork(const List *paths, FastStampWire *out,
                          const FastState *previous, const int *previousIndex,
                          size_t previousIndexCap) {
  int workers = cpuCount();
  if (workers < 2) return false;
  if (workers > 8) workers = 8;
  if ((size_t)workers > (size_t)paths->count) workers = paths->count;
  int pfd[8][2], made = 0;
  pid_t pid[8];
  size_t start[8], count[8];
  for (int w = 0; w < workers; w++) {
    if (pipe(pfd[w]) != 0) break;
    size_t s = (size_t)paths->count * (size_t)w / (size_t)workers;
    size_t e = (size_t)paths->count * (size_t)(w + 1) / (size_t)workers;
    pid_t p = fork();
    if (p < 0) {
      close(pfd[w][0]);
      close(pfd[w][1]);
      break;
    }
    if (p == 0) {
      close(pfd[w][0]);
      size_t n = e - s, bytes = n * sizeof(*out);
      FastStampWire *local = bytes ? malloc(bytes) : NULL;
      if (local) {
        for (size_t i = 0; i < n; i++) {
          if (previousIndex)
            fastStampReuseOne(paths->items[s + i], previous, previousIndex,
                              previousIndexCap, &local[i]);
          else
            fastStampOne(paths->items[s + i], &local[i]);
        }
        size_t off = 0;
        while (off < bytes) {
          ssize_t wr = write(pfd[w][1], (char *)local + off, bytes - off);
          if (wr > 0) {
            off += (size_t)wr;
            continue;
          }
          if (wr < 0 && errno == EINTR) continue;
          break;
        }
        free(local);
      }
      _exit(0);
    }
    close(pfd[w][1]);
    pid[w] = p;
    start[w] = s;
    count[w] = e - s;
    made++;
  }
  bool ok = made == workers;
  for (int w = 0; w < made; w++) {
    size_t bytes = count[w] * sizeof(*out);
    size_t base = start[w] * sizeof(*out), off = 0;
    while (off < bytes) {
      ssize_t rd = read(pfd[w][0], (char *)out + base + off, bytes - off);
      if (rd > 0) {
        off += (size_t)rd;
        continue;
      }
      if (rd < 0 && errno == EINTR) continue;
      break;
    }
    close(pfd[w][0]);
    int st = 0;
    while (waitpid(pid[w], &st, 0) < 0 && errno == EINTR) {}
    if (off != bytes || !WIFEXITED(st) || WEXITSTATUS(st) != 0) ok = false;
  }
  return ok;
}
#endif

/*
 * Pemindai state berbasis buffer (dipakai baik oleh jalur mmap maupun
 * fallback fopen): fscanf-file -> scanf-buffer. Format persis sama dengan
 * fastStateLoad lama; hanya sumbernya yang berbeda.
 *
 * Return true bila seluruh field valid. *endOut = pointer MISALNYA ke
 * karakter setelah last token yang dikonsumsi (dipakai utk sanity check).
 */
static bool fastStateScan(const char *buf, size_t size, FastState *s) {
  memset(s, 0, sizeof(*s));
  /* scanf buffer: buat buffer NUL-terminated. State txt kecil (<~16MB). */
  char *tmp = malloc(size + 1);
  if (!tmp) return false;
  memcpy(tmp, buf, size);
  tmp[size] = '\0';

  char magic[32];
  long long bfm = 0, tm = 0;
  int libReq = 0, libSt = 0, libSh = 0, phase = 0;
  const char *cur = tmp;
  int consumed = 0;
  bool ok =
      sscanf(cur, "%31s", magic) == 1 && strcmp(magic, BUILD_STATE_MAGIC) == 0;
  consumed += magic[0] ? (int)strlen(magic) : 0;
  if (ok) {
    consumed += 1;
    cur += consumed;
    ok = sscanf(
            cur,
            "%1023s %1023s %lld %lld %2047s %lld %lld %d %d %d %d %d %d %d %2047s %2047s %lld %lld%n",
            s->cwd, s->buildfile, &bfm, &s->buildfileSize, s->target, &tm, &s->targetSize,
            &s->compiled, &s->skipped, &s->count, &phase, &libReq, &libSt, &libSh,
            s->libStaticPath, s->libSharedPath, &s->libStaticSize, &s->libSharedSize,
            &consumed) == 18 &&
        s->count >= 0 && s->count <= 200000;
  }
  if (ok) {
    cur += consumed;
    s->buildfileMtime = (int64_t)bfm;
    s->targetMtime = (int64_t)tm;
    s->phase = phase;
    s->libRequested = libReq != 0;
    s->libStaticUp = libSt != 0;
    s->libSharedUp = libSh != 0;
    /* placeholder "-" = varian library tidak aktif (path kosong tidak bisa
       dibaca %s) */
    if (strcmp(s->libStaticPath, "-") == 0) s->libStaticPath[0] = '\0';
    if (strcmp(s->libSharedPath, "-") == 0) s->libSharedPath[0] = '\0';
    s->stamps = calloc((size_t)s->count, sizeof(FastStamp));
    if (s->count && !s->stamps) ok = false;
  }
  for (int i = 0; ok && i < s->count; i++) {
    long long mt = 0, sz = 0;
    unsigned long long content = 0;
    if (sscanf(cur, " %c %lld %lld %16llx %4095s%n", &s->stamps[i].kind, &mt, &sz,
               &content, s->stamps[i].path, &consumed) != 5) {
      fastStateFree(s);
      ok = false;
      break;
    }
    cur += consumed;
    s->stamps[i].mtime = (int64_t)mt;
    s->stamps[i].size = sz;
    s->stamps[i].content = (uint64_t)content;
  }
  free(tmp);
  return ok;
}

/* ---- Snapshot fast state single-project di fingerprint.cache ----
   Sama seperti build fingerprint: satu record per cwd (alamat proyek = hash
   cwd) di BUILD_FP_CACHE. Payload record tidak boleh memuat '\n', jadi isi
   snapshot di-escape: '\\' -> "\\\\", '\n' -> "\\n", '\r' -> "\\r". */
static char *fastSnapEscape(const char *s, size_t n, size_t *out) {
  char *o = malloc(n * 2 + 1);
  if (!o) return NULL;
  size_t j = 0;
  for (size_t i = 0; i < n; i++) {
    char c = s[i];
    if (c == '\\') { o[j++] = '\\'; o[j++] = '\\'; }
    else if (c == '\n') { o[j++] = '\\'; o[j++] = 'n'; }
    else if (c == '\r') { o[j++] = '\\'; o[j++] = 'r'; }
    else o[j++] = c;
  }
  o[j] = '\0';
  *out = j;
  return o;
}

static char *fastSnapUnescape(const char *s, size_t n, size_t *out) {
  char *o = malloc(n + 1);
  if (!o) return NULL;
  size_t j = 0;
  for (size_t i = 0; i < n; i++) {
    if (s[i] == '\\' && i + 1 < n) {
      char d = s[++i];
      o[j++] = d == 'n' ? '\n' : d == 'r' ? '\r' : d;
    } else {
      o[j++] = s[i];
    }
  }
  o[j] = '\0';
  *out = j;
  return o;
}

static uint64_t fastSnapFile(void) { return csHash("build.state"); }

static bool fastSnapGet(char **buf, size_t *len) {
  CsStore *st = csOpen(BUILD_FP_CACHE);
  if (!st) return false;
  CsEntry e;
  bool ok = false;
  if (csGet(st, cmdsCacheProjAddr(), fastSnapFile(), &e) && e.payload && *e.payload) {
    char *u = fastSnapUnescape(e.payload, strlen(e.payload), len);
    if (u) {
      *buf = u;
      ok = true;
    }
  }
  csClose(st);
  return ok;
}

bool fastSnapPut(const char *buf, size_t len) {
  size_t el = 0;
  char *esc = fastSnapEscape(buf, len, &el);
  if (!esc) return false;
  CsStore *st = csOpen(BUILD_FP_CACHE);
  bool ok = false;
  if (st) {
    CsEntry e = {cmdsCacheProjAddr(), fastSnapFile(), 0, 0, (long long)len, esc};
    ok = csPut(st, &e) && csCommit(st);
    csClose(st);
  }
  free(esc);
  return ok;
}

static void fastSnapDelete(void) {
  CsStore *st = csOpen(BUILD_FP_CACHE);
  if (!st) return;
  csDelete(st, cmdsCacheProjAddr(), fastSnapFile());
  csCommit(st);
  csClose(st);
}

/* Diagnostik snapshot fast-state, aktif dengan SATRIA_GATE_DEBUG=1 (lihat
   cmds_state.c): alasan save batal dan alasan snapshot tidak terbaca. */
static bool snapDbg(void) {
  static int on = -1;
  if (on < 0) on = getenv("SATRIA_GATE_DEBUG") ? 1 : 0;
  return on == 1;
}

bool fastStateLoad(FastState *s, bool libOnly) {
  /* Fase library kini dari caches/lib.cache (design/startup.md §3). */
  if (libOnly) return fastStateLoadLib(s);
  char cwd[SATRIA_MAX_PATH];
  if (!fsGetCwd(cwd, sizeof(cwd))) {
    if (snapDbg()) fprintf(stderr, "satria: snap: fsGetCwd gagal\n");
    return false;
  }
  char *buf = NULL;
  size_t len = 0;
  if (!fastSnapGet(&buf, &len)) {
    if (snapDbg()) {
      fprintf(stderr,
              "satria: snap: entri build.state tidak ada di %s (file=%d, %lld byte, cwd=%s)\n",
              BUILD_FP_CACHE, (int)fsFileExists(BUILD_FP_CACHE),
              fsFileSize(BUILD_FP_CACHE), cwd);
      CsStore *st = csOpen(BUILD_FP_CACHE);
      if (st) {
        fprintf(stderr, "satria: snap: entri proyek ini=%zu\n", csCountProj(st, cmdsCacheProjAddr()));
        csClose(st);
      }
    }
    return false;
  }
  bool ok = fastStateScan(buf, len, s);
  if (!ok && snapDbg()) {
    size_t show = len < 160 ? len : 160;
    fprintf(stderr, "satria: snap: parse gagal (len=%zu) kepala: ", len);
    fwrite(buf, 1, show, stderr);
    fprintf(stderr, "\n");
  }
  free(buf);
  return ok;
}

/* Placeholder "-" = target/varian library tidak aktif (path kosong tidak
   bisa dibaca %s). Target "-" sah untuk state fase library proyek tanpa
   library: validasi murni dari stamp input + object. */
bool fastTargetRecorded(const char *target) {
  return target[0] && strcmp(target, "-") != 0;
}

/* Stamp proyek single (paralel `wsProjStamp` workspace, §4): hash isi
   Buildfile + daftar sumber terurut (koleksi sudah kanonik) — dipakai
   sebagai content metadata grup P di opts.cache (optsProjMetaStamp). */
static uint64_t fastProjStamp(const char *bf, const List *srcs) {
  uint64_t h = 1469598103934665603ULL;
  h ^= fastStateHash(bf);
  h *= 1099511628211ULL;
  if (srcs)
    for (int i = 0; i < srcs->count; i++) {
      const unsigned char *p = (const unsigned char *)srcs->items[i];
      for (; *p; p++) {
        h ^= *p;
        h *= 1099511628211ULL;
      }
      h ^= 0xff;
      h *= 1099511628211ULL;
    }
  return h;
}

#define SAVE_BAIL(msg)                          \
  do {                                          \
    if (snapDbg())                              \
      fprintf(stderr, "satria: save: %s\n", (msg)); \
    return;                                     \
  } while (0)

void cmdsFastStateSave(const Config *c, const List *srcs, const char *target,
                       const char *buildfilePath, bool libOnly) {
  if (snapDbg())
    fprintf(stderr, "satria: save: masuk libOnly=%d root='%s' target='%s'\n", (int)libOnly,
            c->root, target ? target : "");
  /* Fast path hanya aman bila root build sama dengan cwd. Untuk root khusus,
     gunakan jalur normal sampai tersedia normalisasi path absolut. */
  if (strcmp(c->root, ".") != 0) {
    char key[SATRIA_MAX_PATH];
    if (fsGetCwd(key, sizeof(key))) {
      fastSnapDelete();
    }
    SAVE_BAIL("root build bukan '.'");
  }
  char cwd[SATRIA_MAX_PATH];
  if (!fsGetCwd(cwd, sizeof(cwd))) SAVE_BAIL("fsGetCwd gagal");
  const char *bf = buildfilePath && *buildfilePath ? buildfilePath : SATRIA_FILENAME;
  int64_t bfm = fsMTimeNs(bf);
  long long bfs = fsFileSize(bf);
  /* Fase library proyek tanpa library tidak punya target: simpan "-" —
     validasi murni dari stamp input + object (lihat fastTargetRecorded). */
  char targetBuf[SATRIA_MAX_PATH * 2];
  const char *tgt = target;
  if (!tgt || !tgt[0]) {
    copyStr(targetBuf, sizeof(targetBuf), "-");
    tgt = targetBuf;
  }
  int64_t tm = 0;
  long long ts = 0;
  if (fastTargetRecorded(tgt)) {
    tm = fsMTimeNs(tgt);
    ts = fsFileSize(tgt);
    if (tm < 0 || ts < 0) SAVE_BAIL("stamp target gagal");
  }
  if (bfm < 0 || bfs < 0) SAVE_BAIL("stamp Buildfile gagal");
  /* Format cache is whitespace-delimited; disable it for paths with spaces. */
  if (strpbrk(cwd, " \t\r\n") || strpbrk(bf, " \t\r\n") || strpbrk(tgt, " \t\r\n"))
    SAVE_BAIL("path mengandung spasi");

  /* Library: status up-to-date saat build sukses selesai — ditampilkan
     lagi pada no-op berikutnya (dulu informasi ini hilang di fast path). */
  char staticLib[SATRIA_MAX_PATH * 2] = {0}, sharedLib[SATRIA_MAX_PATH * 2] = {0};
  bool staticUp = true, sharedUp = true;
  long long staticSz = 0, sharedSz = 0;
  if (c->libRequested) {
    if (c->libStatic) {
      cmdsLibStaticPath(c, staticLib, sizeof(staticLib));
      staticUp = cmdsLibVariantUpToDate(c, true, srcs);
      long long s1 = fsFileSize(staticLib);
      if (s1 < 0) SAVE_BAIL("lib static belum ada"); /* lib diwajibkan tapi belum ada */
      staticSz = s1;
    }
    if (c->libShared) {
      cmdsLibSharedPath(c, sharedLib, sizeof(sharedLib));
      sharedUp = cmdsLibVariantUpToDate(c, false, srcs);
      long long s2 = fsFileSize(sharedLib);
      if (s2 < 0) SAVE_BAIL("lib shared belum ada");
      sharedSz = s2;
    }
  }

  FastPathSet paths = {0};
  for (int i = 0; i < c->sources.count; i++)
    fastCollectTree(c->sources.items[i], &paths);
  List incDirs = {0};
  includeDirs(c, &incDirs);
  for (int i = 0; i < incDirs.count; i++) {
    const char *d = incDirs.items[i];
    /* Output-dir ada di include path (configFinalize: generated `embedded.h`
       / `version.h` bisa di-#include tanpa headers.each), tapi tetap OUTPUT:
       jangan distamp sebagai input (object di dalamnya sudah sengaja tidak
       distamp — lihat catatan di bawah). Header generated yang memang jadi
       input dicegat closure .d lewat fastCollectDepPath. */
    if (d && *d && strcmp(d, ".") != 0 && strcmp(d, c->outBuildDir) != 0)
      fastCollectTree(d, &paths);
  }
  listFree(&incDirs);
  /* headers.internal: folder header dipantau sebagai input jalur cepat, tapi
     TIDAK masuk includeDirs (bukan -I), sehingga tidak membayangi header sistem. */
  for (int i = 0; i < c->headerInternal.count; i++) {
    const char *d = c->headerInternal.items[i];
    if (d && *d && d[0] != '-' && strcmp(d, ".") != 0) fastCollectTree(d, &paths);
  }
  /* Direktori di atas hanya discovery kasar. Lengkapi dengan closure header
     aktual tiap translation unit agar include relatif seperti ../shared.h,
     computed include, dan header transitif di luar root tetap membatalkan
     fast-state. depsNew menggunakan cache edges/.d dan fallback scanner. */
  if (srcs && srcs->count > 0) {
    DepCache *deps = depsNew(c);
    if (deps) {
      /* depsNew hanya menginisialisasi konteks; closure tidak menemukan root
         sampai graph source dimuat. Seed tiap source melalui resolver yang
         sama dengan incremental compile (cache .d/edge lebih dulu). */
      for (int i = 0; i < srcs->count; i++)
        (void)depsNewestHeaderMTime(deps, srcs->items[i]);
      depsClosureVisitMany(deps, (const char *const *)srcs->items, srcs->count,
                           fastCollectDepPath, &paths);
      depsFree(deps);
    } else {
      /* Gagal membentuk graph: jangan simpan fast-state yang bisa melewatkan
         header; kembali ke build normal pada run berikutnya. */
      fastPathSetFree(&paths);
      SAVE_BAIL("depsNew gagal");
    }
  }
  /* Include file inputs that are not necessarily inside source/header roots. */
  fastStampAdd(&paths, bf);
  fastStampAdd(&paths, ".satria-version");
  if (compdbEnabled(c) && fsFileExists("compile_commands.json"))
    fastStampAdd(&paths, "compile_commands.json");
  for (int i = 0; i < srcs->count; i++) {
    /* Objek tidak lagi distamp: no-op hanya memeriksa sumber, header, dan
       output akhir (binary/library). Stat per-objek membuat no-op ~2x lebih
       banyak panggilan filesystem tanpa menambah kebenaran output. */
  }
  /* Embedded: arsip tetap input proyek. File hasil codegen (embedded.c /
     embedded.h di outBuildDir) ikut distamp — source generated ini berada
     di luar root sumber (fastCollectTree tidak menemukannya); sentuh tanpa
     perubahan isi aman lewat hash konten (regenerasi content-based,
     design/embedded.md). Object embed kini object source biasa dan TIDAK
     distamp, seperti semua object. */
  if (c->embCount > 0) {
    char embPath[SATRIA_MAX_PATH + 40];
    snprintf(embPath, sizeof(embPath), "%s/embedded.c", c->outBuildDir);
    fastStampAdd(&paths, embPath);
    snprintf(embPath, sizeof(embPath), "%s/embedded.h", c->outBuildDir);
    fastStampAdd(&paths, embPath);
  }
  for (int i = 0; i < c->embCount; i++) {
    if (!c->emb[i].enable) continue;
    /* embedded.<n>.file adalah input eksternal proyek ini. Tanpa dicatat
       di fast-state, perubahan archive dapat terlewat sebelum cmdBuild()
       sempat menjalankan fase embed/link normal. Arsip yang DIHASILKAN
       (generate) juga dicatat: walkDir koleksi source proyek (jalur
       commands.c) tidak menyentuh folder archiveDir, jadi tanpa ini
       perubahan archive tidak membatalkan fast path. */
    if (c->emb[i].archivePath[0]) fastStampAdd(&paths, c->emb[i].archivePath);
  }
  /* Verdict ld TIDAK lagi dicatat: codegen adalah satu-satunya jalur embed
     (design/embedded.md) — build tidak lagi peduli ld ada/tidak. Stamp 'L'
     lama pada state lama tetap divalidasi di cmdsFastStateValid dan hilang
     secara alami pada save berikutnya. */
  /* Library masuk stamp seperti file biasa ('F'): berubah -> fast path
     batal dan jalur normal meng-rebuild varian yang perlu (per-varian). */
  if (staticLib[0]) fastStampAdd(&paths, staticLib);
  if (sharedLib[0]) fastStampAdd(&paths, sharedLib);
  /* Library path-form (mis. `library = ../x/lib/libx.a`) adalah input link:
     perubahan arsip eksternal wajib membatalkan fast state agar relink
     terdeteksi (audit ws-benchmark 2026-10-15). Hanya fase binary — kemasan
     fase library hanya dari object milik proyek sendiri. */
  if (!libOnly)
    for (int i = 0; i < c->libraries.count; i++) {
      const char *lib = c->libraries.items[i];
      if (strchr(lib, '/') || strchr(lib, '\\')) fastStampAdd(&paths, lib);
    }

  if (paths.failed) {
    fastPathSetFree(&paths);
    SAVE_BAIL("path set allocation gagal");
  }
  FastStamp *stamps = calloc((size_t)paths.list.count, sizeof(FastStamp));
  if (paths.list.count && !stamps) {
    fastPathSetFree(&paths);
    SAVE_BAIL("calloc stamps gagal");
  }
  int count = 0;
  bool safePaths = true;
  for (int i = 0; i < paths.list.count; i++) {
    const char *path = paths.list.items[i];
    if (strlen(path) >= sizeof(stamps[count].path) || strpbrk(path, " \t\r\n")) {
      safePaths = false;
      break;
    }
    count++;
  }
  FastStampWire *wire = NULL;
  bool wireParallel = false;
  FastState previous;
  memset(&previous, 0, sizeof(previous));
  bool havePrevious = fastStateLoad(&previous, false) && previous.phase == 0 &&
                      strcmp(previous.cwd, cwd) == 0;
  size_t previousIndexCap = 0;
  int *previousIndex = havePrevious ? fastStampIndexBuild(&previous, &previousIndexCap) : NULL;
  if (safePaths && paths.list.count > 0) {
    wire = calloc((size_t)paths.list.count, sizeof(*wire));
    if (wire) {
#ifndef _WIN32
      if (paths.list.count >= 256 && !envOff("SATRIA_FASTSAVE_PAR"))
        wireParallel = fastStampFork(&paths.list, wire, havePrevious ? &previous : NULL,
                                     previousIndex, previousIndexCap);
#endif
      if (!wireParallel) {
        if (previousIndex) {
          /* Incremental save: stat semua path untuk mendeteksi add/remove/touch,
             tetapi baca isi hanya untuk file baru atau stamp yang berubah. */
          for (int i = 0; i < paths.list.count; i++)
            fastStampReuseOne(paths.list.items[i], &previous, previousIndex, previousIndexCap,
                              &wire[i]);
        } else {
          for (int i = 0; i < paths.list.count; i++) fastStampOne(paths.list.items[i], &wire[i]);
        }
      }
    }
  }
  free(previousIndex);
  if (havePrevious) fastStateFree(&previous);
  if (safePaths) {
    int idx = 0;
    for (int i = 0; i < paths.list.count; i++) {
      const char *path = paths.list.items[i];
      FastStampWire w;
      if (wire)
        w = wire[i];
      else
        fastStampOne(path, &w);
      stamps[idx].kind = w.mtime < 0 ? 'M' : (w.isDir ? 'D' : 'F');
      snprintf(stamps[idx].path, sizeof(stamps[idx].path), "%s", path);
      stamps[idx].mtime = w.mtime;
      stamps[idx].size = stamps[idx].kind == 'F' ? w.size : 0;
      /* Hash isi file F: bukti sentuh pada validasi berikutnya (PATCH tanpa
         rebuild). Gagal hash -> 0 -> sentuh diperlakukan sebagai perubahan. */
      stamps[idx].content = stamps[idx].kind == 'F' ? w.content : 0;
      idx++;
    }
    count = idx;
  }
  free(wire);
  if (!safePaths) {
    free(stamps);
    fastPathSetFree(&paths);
    SAVE_BAIL("path tidak aman (spasi/terlalu panjang)");
  }
  fastPathSetFree(&paths);
  /* Fase library: simpan ke caches/lib.cache (design/startup.md §3) —
     entri meta + stamp per proyek, bukan file per fase. */
  if (libOnly) {
    LibCacheMeta m;
    memset(&m, 0, sizeof(m));
    snprintf(m.cwd, sizeof(m.cwd), "%s", cwd);
    snprintf(m.buildfile, sizeof(m.buildfile), "%s", bf);
    m.bfm = (long long)bfm;
    m.bfs = bfs;
    snprintf(m.target, sizeof(m.target), "%s", tgt); /* "-" bila tanpa target */
    m.tm = (long long)tm;
    m.ts = ts;
    m.skipped = srcs->count;
    m.compiled = 0;
    m.libRequested = c->libRequested;
    m.libStaticUp = staticUp;
    m.libSharedUp = sharedUp;
    snprintf(m.libStaticPath, sizeof(m.libStaticPath), "%s", staticLib);
    snprintf(m.libSharedPath, sizeof(m.libSharedPath), "%s", sharedLib);
    m.libStaticSize = staticSz;
    m.libSharedSize = sharedSz;
    LibStampRec *recs = calloc(count ? (size_t)count : 1, sizeof(LibStampRec));
    if (recs) {
      for (int i = 0; i < count; i++) {
        recs[i].kind = stamps[i].kind;
        snprintf(recs[i].path, sizeof(recs[i].path), "%s", stamps[i].path);
        recs[i].mtime = (long long)stamps[i].mtime;
        recs[i].size = stamps[i].size;
        recs[i].content = stamps[i].content; /* FNV-1a isi F: bukti sentuh */
      }
      libCacheSave(&m, recs, count);
      free(recs);
    }
    if (optsRouterRecord(c, libOnly)) { /* router: deps + lib (fase library) */
      /* Grup P (§4) seragam: opts + semua cache grup (deps/embed/lib/state)
         memakai content & format identik — jejak lintas-cache & lintas mode. */
      uint64_t content = fastProjStamp(bf, srcs);
      long long t = csNowNs();
      optsProjMetaStamp(cmdsCacheProjAddr(), content); /* grup P (§4) */
      csProjMetaStamp(cmdsCacheProjAddr(), content, t); /* P seragam: deps/embed/lib */
      csProjMetaStampFile(BUILD_FP_CACHE, cmdsCacheProjAddr(), content, t); /* P seragam: fingerprint.cache */
    }
    free(stamps);
    return;
  }
  /* Serialize the unchanged FAST4 payload into a hashed state.cache record. */
  size_t cap = 4096;
  for (int i = 0; i < count; i++) cap += strlen(stamps[i].path) + 96;
  char *buf = malloc(cap);
  if (!buf) { free(stamps); return; }
  int written = snprintf(buf, cap,
          "%s\n%s %s %lld %lld %s %lld %lld %d %d %d %d %d %d %d %s %s %lld %lld\n",
          BUILD_STATE_MAGIC, cwd, bf, (long long)bfm, bfs, tgt, (long long)tm, ts, 0, srcs->count,
          count, libOnly ? 1 : 0, c->libRequested ? 1 : 0, staticUp ? 1 : 0, sharedUp ? 1 : 0,
          staticLib[0] ? staticLib : "-", sharedLib[0] ? sharedLib : "-", staticSz, sharedSz);
  bool ok = written > 0 && (size_t)written < cap;
  size_t used = ok ? (size_t)written : 0;
  for (int i = 0; ok && i < count; i++) {
    written = snprintf(buf + used, cap - used, "%c %lld %lld %016llx %s\n",
                       stamps[i].kind, (long long)stamps[i].mtime, stamps[i].size,
                       (unsigned long long)stamps[i].content, stamps[i].path);
    ok = written > 0 && (size_t)written < cap - used;
    if (ok) used += (size_t)written;
  }
  free(stamps);
  if (snapDbg())
    fprintf(stderr, "satria: save: snapshot %s (%zu byte, %d entri)\n",
            ok ? "diserialisasi" : "GAGAL serialize", used, count);
  bool putOk = ok && fastSnapPut(buf, used);
  if (snapDbg()) fprintf(stderr, "satria: save: fastSnapPut=%d\n", (int)putOk);
  if (putOk && optsRouterRecord(c, libOnly)) {
    /* Grup P (§4) seragam — lihat catatan di cabang lib di atas. */
    uint64_t content = fastProjStamp(bf, srcs);
    long long t = csNowNs();
    optsProjMetaStamp(cmdsCacheProjAddr(), content);
    csProjMetaStamp(cmdsCacheProjAddr(), content, t);
    csProjMetaStampFile(BUILD_FP_CACHE, cmdsCacheProjAddr(), content, t); /* P seragam: fingerprint.cache */
  }
  free(buf);
}

/* Salinan report.blob di fingerprint.cache (mode single). Dipulihkan saat
   blob hilang, sehingga replay tetap sama dengan build terakhir. */
static uint64_t fastReportFile(void) { return csHash("report.blob"); }

bool fastReportPut(void) {
  char *buf = NULL;
  size_t len = 0;
  if (!reportBlobRead(&buf, &len)) return false;
  size_t el = 0;
  char *esc = fastSnapEscape(buf, len, &el);
  free(buf);
  if (!esc) return false;
  CsStore *st = csOpen(BUILD_FP_CACHE);
  bool ok = false;
  if (st) {
    CsEntry e = {cmdsCacheProjAddr(), fastReportFile(), 0, 0, (long long)len, esc};
    ok = csPut(st, &e) && csCommit(st);
    csClose(st);
  }
  free(esc);
  return ok;
}

bool fastReportRestore(void) {
  CsStore *st = csOpen(BUILD_FP_CACHE);
  if (!st) return false;
  CsEntry e;
  bool ok = false;
  if (csGet(st, cmdsCacheProjAddr(), fastReportFile(), &e) && e.payload && *e.payload) {
    size_t n = 0;
    char *u = fastSnapUnescape(e.payload, strlen(e.payload), &n);
    if (u) {
      ok = reportBlobRestore(u, n);
      free(u);
    }
  }
  csClose(st);
  return ok;
}

