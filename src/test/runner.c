/* runner.c — runner unit test native (M4c, design/unit_test_dsl.md).
   Padanan C jalur foreground scripts/lib/unit_runner.sh:

     staging tests/unit (common/, lib/, classes.conf + test.state)
       → klasifikasi classes.conf (cold/snap) + validasi discovery
       → fixture target tests/<nama> (tanpa artefak build)
       → snapshot cold sekali untuk tes [snap]
       → discovery compdb (satria -w -g compdb → sources.tsv)   → tes .test/.t lewat eksekutor DSL C (`satria test <file>`), tes .sh lewat sh
   → log per tes, timing.tsv, plan.tsv, run.env, ringkasan, pause/stop/resume.

   CLI: `satria test --run <target> [-j N] [-s tes[,tes...]] [-o log] [--clean]`.
   Termasuk `-b` (proses detached lintas platform), `-w/--watch`, dan kendali run native
   `stop`/`pause`/`resume` (flag pause.flag, kill run tree, plan−timing). */

#include "runner.h"

#include <errno.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "dsl.h"
#include "watch.h"

#include <ctype.h>
#include <sys/stat.h>
#ifdef _WIN32
#include <windows.h>
#include <io.h>
#include <process.h>
#include <direct.h>
#define pid_t int
#define strdup _strdup
#define unlink _unlink
#define getpid _getpid
#define access _access
#define X_OK 0
#define setenv(k,v,o) ((void)(o), _putenv_s((k),(v)))
#define SIGTERM 15
#define SIGINT 2
#define SIGHUP 1
#define SIGKILL 9
static HANDLE g_testJob;
#else
#include <dirent.h>
#include <fcntl.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

#define XBUF (SATRIA_MAX_PATH * 2 + 512)

/* run.pid yang harus dihapus bila run background dihentikan. */
static char g_runPidPath[XBUF];
/* Thread-safe UTC conversion on both MSVC and POSIX. */
static struct tm *testGmtime(const time_t *value, struct tm *out) {
#ifdef _WIN32
  return gmtime_s(out, value) == 0 ? out : NULL;
#else
  return gmtime_r(value, out);
#endif
}


#ifndef _WIN32
static void onBgSignal(int sig) {
  if (g_runPidPath[0]) unlink(g_runPidPath);
  signal(sig, SIG_DFL);
  kill(0, sig);
}
#endif

typedef struct {
  char root[SATRIA_MAX_PATH];
  char tests[SATRIA_MAX_PATH];
  char tname[256];
  char target[SATRIA_MAX_PATH];
  char stage[SATRIA_MAX_PATH];
  char t[SATRIA_MAX_PATH];
  char logdir[SATRIA_MAX_PATH];
  char log[XBUF];
  char fix[SATRIA_MAX_PATH];
  char snapd[SATRIA_MAX_PATH];
  char work[SATRIA_MAX_PATH];
  char tmpd[SATRIA_MAX_PATH];
  char disc[SATRIA_MAX_PATH];
  char pin[XBUF];
  char wrap[XBUF];
  char binId[17];
  char jobsArg[32];
  char sleepLog[SATRIA_MAX_PATH];
  int jobs;
  int bg;
  List cold, snap; /* urutan classes.conf */
  int pass, fail, pre, total;
  List results;
  int paused;
} Ctx;

static Ctx g;
static FILE *g_log;
#ifdef _WIN32
static void runnerShellPath(const char *path, char *out, size_t cap);
#endif

/* ==================== util ==================== */

static void die(const char *fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  fprintf(stderr, "Error: ");
  vfprintf(stderr, fmt, ap);
  fputc('\n', stderr);
  va_end(ap);
  exit(1);
}

static void sayf(const char *fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  vprintf(fmt, ap);
  va_end(ap);
  if (g_log) {
    va_start(ap, fmt);
    vfprintf(g_log, fmt, ap);
    va_end(ap);
    fflush(g_log);
  }
  fflush(stdout);
}

static const char *baseName(const char *p) {
  const char *b = strrchr(p, '/');
  return b ? b + 1 : p;
}

static void joinPath(char *out, size_t n, const char *a, const char *b) {
  if ((size_t)snprintf(out, n, "%s/%s", a, b) >= n)
    die("path terlalu panjang: %s/%s", a, b);
}

static void copyRaw(const char *src, const char *dst) {
  FILE *in = fopen(src, "rb");
  if (!in) die("gagal membaca %s", src);
  mkparent(dst);
  FILE *out = fopen(dst, "wb");
  if (!out) {
    fclose(in);
    die("gagal menulis %s", dst);
  }
  char buf[65536];
  size_t got;
  while ((got = fread(buf, 1, sizeof(buf), in)) > 0)
    if (fwrite(buf, 1, got, out) != got) die("gagal menulis %s", dst);
  if (ferror(in)) die("gagal membaca %s", src);
  fclose(in);
  fclose(out);
  unsigned mode = fsGetMode(src);
  if (mode) fsSetMode(dst, mode);
}

static void copyTree(const char *src, const char *dst) {
  mkdirs(dst);
  List dirs = {0}, files = {0};
  fsListDir(src, &dirs, &files);
  for (int i = 0; i < files.count; i++) {
    char out[XBUF];
    joinPath(out, sizeof(out), dst, baseName(files.items[i]));
    copyRaw(files.items[i], out);
  }
  for (int i = 0; i < dirs.count; i++) {
    char out[XBUF];
    joinPath(out, sizeof(out), dst, baseName(dirs.items[i]));
    copyTree(dirs.items[i], out);
  }
  listFree(&dirs);
  listFree(&files);
}

static bool listHas(const List *l, const char *s) {
  for (int i = 0; i < l->count; i++)
    if (strcmp(l->items[i], s) == 0) return true;
  return false;
}

static void listAddUnique(List *l, const char *s) {
  if (!listHas(l, s)) listAdd(l, s);
}

/* -s/--select menerima daftar dipisah koma: "cache_noop,version_alias". */
static void listAddCsv(List *l, const char *csv) {
  char buf[512];
  copyStr(buf, sizeof(buf), csv);
  char *p = buf;
  while (p) {
    char *c = strchr(p, ',');
    if (c) *c = '\0';
    while (*p == ' ' || *p == '\t') p++;
    size_t n = strlen(p);
    while (n && (p[n - 1] == ' ' || p[n - 1] == '\t')) p[--n] = '\0';
    if (*p) listAdd(l, p);
    p = c ? c + 1 : NULL;
  }
}

static void writeText(const char *path, const char *text) {
  mkparent(path);
  FILE *fp = fopen(path, "wb");
  if (!fp) die("gagal menulis %s", path);
  size_t n = strlen(text);
  if (fwrite(text, 1, n, fp) != n) die("gagal menulis %s", path);
  fclose(fp);
}

static void trimLine(char *s) {
  char *p = s;
  while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
  if (p != s) memmove(s, p, strlen(p) + 1);
  size_t n = strlen(s);
  while (n && (s[n - 1] == ' ' || s[n - 1] == '\t' || s[n - 1] == '\r' || s[n - 1] == '\n'))
    s[--n] = '\0';
}

static uint64_t fnvBytes(uint64_t h, const void *p, size_t n) {
  const unsigned char *b = p;
  for (size_t i = 0; i < n; i++) {
    h ^= b[i];
    h *= 1099511628211ULL;
  }
  return h;
}

static uint64_t fnvStr(uint64_t h, const char *s) { return fnvBytes(h, s, strlen(s)); }

/* Sidik jari pohon: path relatif + ukuran + mtime. Cukup untuk test.state
   dan identitas snapshot; bukan checksum isi. */
static uint64_t treeStamp(const char *dir) {
  uint64_t h = 1469598103934665603ULL;
  List files = {0};
  walkDir(dir, "", &files);
  listSort(&files);
  size_t rootLen = strlen(dir);
  for (int i = 0; i < files.count; i++) {
    const char *rel = files.items[i] + rootLen;
    if (*rel == '/') rel++;
    h = fnvStr(h, rel);
    h = fnvBytes(h, &(long long){fsFileSize(files.items[i])}, sizeof(long long));
    h = fnvBytes(h, &(int64_t){fsMTimeNs(files.items[i])}, sizeof(int64_t));
  }
  listFree(&files);
  return h;
}

/* Sidik jari isi pohon (path relatif + byte berkas) — identitas snapshot harus
   stabil antar run; mtime fixture berubah setiap kali disalin. */
static uint64_t treeContentStamp(const char *dir) {
  uint64_t h = 1469598103934665603ULL;
  List files = {0};
  walkDir(dir, "", &files);
  listSort(&files);
  size_t rootLen = strlen(dir);
  for (int i = 0; i < files.count; i++) {
    const char *rel = files.items[i] + rootLen;
    if (*rel == '/') rel++;
    h = fnvStr(h, rel);
    size_t n = 0;
    char *data = dslReadFile(files.items[i], &n);
    if (!data) continue;
    h = fnvBytes(h, &(uint64_t){n}, sizeof(uint64_t));
    h = fnvBytes(h, data, n);
    free(data);
  }
  listFree(&files);
  return h;
}

static uint64_t fileStamp(const char *path) {
  uint64_t h = 1469598103934665603ULL;
  h = fnvStr(h, path);
  h = fnvBytes(h, &(long long){fsFileSize(path)}, sizeof(long long));
  h = fnvBytes(h, &(int64_t){fsMTimeNs(path)}, sizeof(int64_t));
  return h;
}

static bool readPidFile(const char *path, pid_t *pid) {
  FILE *fp = fopen(path, "r");
  if (!fp) return false;
  long v = 0;
  bool ok = fscanf(fp, "%ld", &v) == 1;
  fclose(fp);
  if (ok) *pid = (pid_t)v;
  return ok;
}

/* ==================== pause/resume: plan − timing ==================== */

/* Nilai kolom ke-`col` (1-based) pada baris TSV. */
static bool tsvCol(const char *line, int col, char *out, size_t n) {
  const char *p = line;
  for (int c = 1; c < col; c++) {
    p = strchr(p, '\t');
    if (!p) return false;
    p++;
  }
  const char *e = strchr(p, '\t');
  size_t len = e ? (size_t)(e - p) : strlen(p);
  while (len && (p[len - 1] == '\n' || p[len - 1] == '\r')) len--;
  if (!len || len + 1 > n) return false;
  memcpy(out, p, len);
  out[len] = '\0';
  return true;
}

/* Nama tes di plan.tsv yang belum muncul di timing.tsv (kecuali snap-build). */
static void remainingList(const char *logdir, List *out) {
  char timing[XBUF], plan[XBUF];
  joinPath(timing, sizeof(timing), logdir, "timing.tsv");
  joinPath(plan, sizeof(plan), logdir, "plan.tsv");
  List done = {0};
  char line[1024];
  FILE *fp = fopen(timing, "r");
  if (fp) {
    int ln = 0;
    while (fgets(line, sizeof(line), fp)) {
      char name[256];
      if (++ln == 1) continue; /* header */
      if (!tsvCol(line, 1, name, sizeof(name))) continue;
      if (strcmp(name, "snap-build") != 0) listAddUnique(&done, name);
    }
    fclose(fp);
  }
  fp = fopen(plan, "r");
  if (fp) {
    while (fgets(line, sizeof(line), fp)) {
      char name[256];
      if (!tsvCol(line, 2, name, sizeof(name))) continue;
      if (!listHas(&done, name)) listAdd(out, name);
    }
    fclose(fp);
  }
  listFree(&done);
}

/* ==================== staging ==================== */

static void staging(void) {
  char commonSrc[XBUF], libSrc[XBUF], classesSrc[XBUF];
  joinPath(commonSrc, sizeof(commonSrc), g.tests, "common");
  joinPath(libSrc, sizeof(libSrc), g.tests, "lib");
  joinPath(classesSrc, sizeof(classesSrc), g.tests, "classes.conf");
  if (!fsDirExists(commonSrc)) die("tests/unit/common tidak ada: %s", commonSrc);
  if (!fsFileExists(classesSrc)) die("classes.conf tidak ada: %s", classesSrc);

  mkdirs(g.stage);
  char bindir[XBUF];
  joinPath(bindir, sizeof(bindir), g.stage, "bin");
  mkdirs(bindir);

  uint64_t fp = 1469598103934665603ULL;
  fp = fnvBytes(fp, &(uint64_t){treeStamp(commonSrc)}, sizeof(uint64_t));
  fp = fnvBytes(fp, &(uint64_t){treeStamp(libSrc)}, sizeof(uint64_t));
  fp = fnvBytes(fp, &(uint64_t){fileStamp(classesSrc)}, sizeof(uint64_t));

  char state[XBUF], stateTxt[XBUF] = "";
  joinPath(state, sizeof(state), g.stage, "test.state");
  size_t sl = 0;
  char *old = dslReadFile(state, &sl);
  if (old) {
    copyStr(stateTxt, sizeof(stateTxt), old);
    free(old);
  }
  char want[64];
  snprintf(want, sizeof(want), "SRC_FINGERPRINT=%016llx", (unsigned long long)fp);
  char commonDst[XBUF], libDst[XBUF], classesDst[XBUF];
  joinPath(commonDst, sizeof(commonDst), g.stage, "common");
  joinPath(libDst, sizeof(libDst), g.stage, "lib");
  joinPath(classesDst, sizeof(classesDst), g.stage, "classes.conf");

  if (strstr(stateTxt, want) && fsDirExists(commonDst) && fsDirExists(libDst)) {
    sayf("> Staging : sama dengan test.state (tidak disalin ulang)\n");
  } else {
    sayf("> Staging : sinkronkan common/, lib/, classes.conf\n");
    fsRemoveTree(commonDst);
    fsRemoveTree(libDst);
    copyTree(commonSrc, commonDst);
    copyTree(libSrc, libDst);
    copyRaw(classesSrc, classesDst);
    char buf[XBUF];
    snprintf(buf, sizeof(buf),
             "TEST_STATE_VERSION=1\nSRC_FINGERPRINT=%016llx\nFILES:\n",
             (unsigned long long)fp);
    writeText(state, buf);
  }

  /* Binary yang di-pin: identitas dari path+ukuran+mtime. */
  uint64_t bh = fileStamp(g.pin[0] ? g.pin : "");
  (void)bh;
  char binAbs[XBUF];
  copyStr(binAbs, sizeof(binAbs), g.pin);
  uint64_t id = 1469598103934665603ULL;
  id = fnvStr(id, binAbs);
  id = fnvBytes(id, &(long long){fsFileSize(binAbs)}, sizeof(long long));
  id = fnvBytes(id, &(int64_t){fsMTimeNs(binAbs)}, sizeof(int64_t));
  snprintf(g.binId, sizeof(g.binId), "%016llx", (unsigned long long)id);
  char pin[XBUF + 64];
  snprintf(pin, sizeof(pin), "%s/satria-%.8s", bindir, g.binId);
  if (!fsFileExists(pin)) {
    char tmp[XBUF + 80];
    snprintf(tmp, sizeof(tmp), "%s.tmp", pin);
    copyRaw(binAbs, tmp);
    fsRemoveFile(pin);
    if (rename(tmp, pin) != 0) die("gagal memindahkan binary ke %s", pin);
  }
  fsSetMode(pin, 0755);
  copyStr(g.pin, sizeof(g.pin), pin);

  /* Wrapper -j untuk tes .sh lama (path binary + jobs). */
  joinPath(g.wrap, sizeof(g.wrap), g.t, "bin/satria-j");
  char wtext[XBUF + 128];
#ifdef _WIN32
  char shellPin[SATRIA_MAX_PATH * 2];
  runnerShellPath(g.pin, shellPin, sizeof(shellPin));
  snprintf(wtext, sizeof(wtext), "#!/bin/sh\nexec \"%s\" %s \"$@\"\n", shellPin, g.jobsArg);
#else
  snprintf(wtext, sizeof(wtext), "#!/bin/sh\nexec \"%s\" %s \"$@\"\n", g.pin, g.jobsArg);
#endif
  writeText(g.wrap, wtext);
  fsSetMode(g.wrap, 0755);

#ifndef _WIN32
  /* Shim sleep: mencatat durasi tunggu per tes (work_ms = total - tunggu). */
  char shim[XBUF];
  joinPath(shim, sizeof(shim), g.stage, "shim");
  mkdirs(shim);
  const char *realSleep = fsFileExists("/bin/sleep") ? "/bin/sleep" : "/usr/bin/sleep";
  if (!fsFileExists(realSleep)) die("sleep tidak ditemukan");
  char stext[XBUF];
  snprintf(stext, sizeof(stext),
           "#!/bin/sh\n[ -n \"$UNIT_SLEEP_LOG\" ] && echo \"${UNIT_TEST_NAME:-?} $1\" >> "
           "\"$UNIT_SLEEP_LOG\"\nexec \"%s\" \"$@\"\n",
           realSleep);
  char shimPath[XBUF];
  joinPath(shimPath, sizeof(shimPath), shim, "sleep");
  writeText(shimPath, stext);
  fsSetMode(shimPath, 0755);
  const char *oldPath = getenv("PATH");
  char newPath[8192];
  snprintf(newPath, sizeof(newPath), "%s:%s", shim, oldPath ? oldPath : "/usr/bin:/bin");
  setenv("PATH", newPath, 1);
  setenv("UNIT_REAL_SLEEP", realSleep, 1);
#endif
  joinPath(g.sleepLog, sizeof(g.sleepLog), g.logdir, "sleep.log");
#ifdef _WIN32
  FILE *sleepFile = fopen(g.sleepLog, "w");
  if (sleepFile) fclose(sleepFile);
#endif
  setenv("UNIT_SLEEP_LOG", g.sleepLog, 1);
  setenv("UNIT_JOBS", g.jobsArg + 2, 1);
}

/* ==================== klasifikasi & discovery ==================== */

static char *readAll(const char *path) {
  size_t n = 0;
  return dslReadFile(path, &n);
}

static void validateClasses(void) {
  char path[XBUF];
  joinPath(path, sizeof(path), g.stage, "classes.conf");
  char *txt = readAll(path);
  if (!txt) die("classes.conf tidak ada: %s", path);

  int sec = 0; /* 0 = luar bagian, 1 = cold, 2 = snap */
  for (char *line = txt; line && *line;) {
    char *nl = strchr(line, '\n');
    if (nl) *nl = '\0';
    char *hash = strchr(line, '#');
    if (hash) *hash = '\0';
    trimLine(line);
    if (*line) {
      if (strcmp(line, "[cold]") == 0) {
        sec = 1;
      } else if (strcmp(line, "[snap]") == 0) {
        sec = 2;
      } else if (line[0] == '[') {
        die("classes.conf: bagian tidak dikenal: %s", line);
      } else if (!sec) {
        die("classes.conf: entri '%s' di luar bagian", line);
      } else {
        char f[XBUF];
        snprintf(f, sizeof(f), "%s/common/%s.sh", g.stage, line);
        bool have = fsFileExists(f);
        if (!have) {
          snprintf(f, sizeof(f), "%s/common/%s.test", g.stage, line);
          have = fsFileExists(f);
        }
        if (!have) {
          snprintf(f, sizeof(f), "%s/common/%s.t", g.stage, line);
          have = fsFileExists(f);
        }
        if (!have) die("classes.conf: '%s' tidak punya berkas common/%s.sh|test|t", line, line);
        listAdd(sec == 1 ? &g.cold : &g.snap, line);
      }
    }
    line = nl ? nl + 1 : NULL;
  }
  free(txt);

  /* Discovery: .test/.t lebih dulu (nama sama menang), lalu .sh yang belum
     punya padanan DSL; urutan nama seperti glob bash. */
  List dsl = {0}, sh = {0}, all = {0};
  char common[XBUF];
  joinPath(common, sizeof(common), g.stage, "common");
  List dirs = {0}, files = {0};
  fsListDir(common, &dirs, &files);
  for (int i = 0; i < files.count; i++) {
    const char *b = baseName(files.items[i]);
    size_t n = strlen(b);
    char name[256];
    if (n > 5 && strcmp(b + n - 5, ".test") == 0) {
      snprintf(name, sizeof(name), "%.*s", (int)(n - 5), b);
      listAddUnique(&dsl, name);
    } else if (n > 2 && strcmp(b + n - 2, ".t") == 0) {
      snprintf(name, sizeof(name), "%.*s", (int)(n - 2), b);
      listAddUnique(&dsl, name);
    } else if (n > 3 && strcmp(b + n - 3, ".sh") == 0) {
      snprintf(name, sizeof(name), "%.*s", (int)(n - 3), b);
      listAddUnique(&sh, name);
    }
  }
  listFree(&dirs);
  listFree(&files);
  listSort(&dsl);
  listSort(&sh);
  for (int i = 0; i < dsl.count; i++) listAdd(&all, dsl.items[i]);
  for (int i = 0; i < sh.count; i++)
    if (!listHas(&dsl, sh.items[i])) listAdd(&all, sh.items[i]);

  for (int i = 0; i < all.count; i++) {
    int n = 0;
    for (int j = 0; j < g.cold.count; j++)
      if (strcmp(g.cold.items[j], all.items[i]) == 0) n++;
    for (int j = 0; j < g.snap.count; j++)
      if (strcmp(g.snap.items[j], all.items[i]) == 0) n++;
    if (n != 1)
      die("tes '%s' belum diklasifikasikan (atau terdaftar ganda) di classes.conf",
          all.items[i]);
  }

  /* Guard [snap] untuk tes .sh: tidak boleh menghapus state build. */
  for (int i = 0; i < g.snap.count; i++) {
    char f[XBUF];
    snprintf(f, sizeof(f), "%s/common/%s.sh", g.stage, g.snap.items[i]);
    if (!fsFileExists(f)) continue;
    char *s = readAll(f);
    if (!s) continue;
    bool hit = false;
    for (char *line = s; line && *line;) {
      char *nl = strchr(line, '\n');
      if (nl) *nl = '\0';
      if (strstr(line, "rm -rf") &&
          (strstr(line, ".satria") || strstr(line, "/build") || strstr(line, "/bin") ||
           strstr(line, "/lib")))
        hit = true;
      line = nl ? nl + 1 : NULL;
    }
    free(s);
    if (hit)
      die("tes [snap] '%s' menghapus state build. Pindahkan ke [cold] atau tulis ulang.",
          g.snap.items[i]);
  }

  listFree(&dsl);
  listFree(&sh);
  listFree(&all);
  sayf("> Klasifikasi : %d cold, %d snap\n", g.cold.count, g.snap.count);
}

static void selectTests(const List *sel) {
  if (!sel->count) return;
  List nc = {0}, ns = {0};
  for (int i = 0; i < sel->count; i++) {
    const char *s = sel->items[i];
    bool ok = listHas(&g.cold, s) || listHas(&g.snap, s);
    if (!ok)
      die("tes '-t %s' tidak ada di tests/unit/common atau tidak terdaftar di classes.conf", s);
    if (listHas(&g.cold, s)) listAddUnique(&nc, s);
    else listAddUnique(&ns, s);
  }
  listFree(&g.cold);
  listFree(&g.snap);
  g.cold = nc;
  g.snap = ns;
  char list[1024] = "";
  for (int i = 0; i < sel->count; i++) {
    if (i) copyStr(list + strlen(list), sizeof(list) - strlen(list), " ");
    copyStr(list + strlen(list), sizeof(list) - strlen(list), sel->items[i]);
  }
  sayf("> Seleksi : %d tes (-t: %s), cold %d, snap %d\n", sel->count, list, g.cold.count,
       g.snap.count);
}

/* ==================== fixture & snapshot ==================== */

static void prepareFixture(void) {
  fsRemoveTree(g.fix);
  testCopyFixtureTree(g.target, g.fix);
  if (!fsDirExists(g.fix)) die("gagal menyalin fixture %s", g.target);
}

#ifdef _WIN32
static char *runnerQuoteArg(const char *arg) {
  size_t cap = strlen(arg) * 4 + 3;
  char *out = malloc(cap), *d;
  if (!out) return NULL;
  d = out; *d++ = '"';
  size_t bs = 0;
  for (const char *p = arg;; p++) {
    if (*p == '\\') { bs++; continue; }
    if (*p == '"') {
      for (size_t k = 0; k < bs * 2 + 1; k++) *d++ = '\\';
      *d++ = '"'; bs = 0; continue;
    }
    if (!*p) { for (size_t k = 0; k < bs * 2; k++) *d++ = '\\'; break; }
    for (size_t k = 0; k < bs; k++) *d++ = '\\';
    bs = 0; *d++ = *p;
  }
  *d++ = '"'; *d = 0;
  return out;
}
static void runnerShellPath(const char *path, char *out, size_t cap) {
  if (isalpha((unsigned char)path[0]) && path[1] == ':' &&
      (path[2] == '\\' || path[2] == '/')) {
    size_t n = 0;
    if (cap < 4) { if (cap) out[0] = 0; return; }
    out[n++] = '/'; out[n++] = (char)tolower((unsigned char)path[0]); out[n++] = '/';
    for (const char *p = path + 3; *p && n + 1 < cap; p++)
      out[n++] = (*p == '\\') ? '/' : *p;
    out[n] = 0;
  } else copyStr(out, cap, path);
}
static char *runnerCommandLine(char *const argv[], bool shellPaths) {
  size_t cap = 1;
  for (int i = 0; argv[i]; i++) cap += strlen(argv[i]) * 4 + 4;
  char *line = malloc(cap);
  if (!line) return NULL;
  line[0] = 0;
  for (int i = 0; argv[i]; i++) {
    char path[SATRIA_MAX_PATH * 2];
    const char *arg = argv[i];
    if (shellPaths && i > 0 && isalpha((unsigned char)arg[0]) && arg[1] == ':') {
      runnerShellPath(arg, path, sizeof(path));
      arg = path;
    }
    char *q = runnerQuoteArg(arg);
    if (!q) { free(line); return NULL; }
    if (i) strcat(line, " ");
    strcat(line, q); free(q);
  }
  return line;
}
static bool runnerSpawnDetached(char *const argv[], const char *logPath, int *outPid) {
  SECURITY_ATTRIBUTES sa;
  sa.nLength = sizeof(sa); sa.lpSecurityDescriptor = NULL; sa.bInheritHandle = TRUE;
  HANDLE log = CreateFileA(logPath, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                           &sa, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
  HANDLE nul = CreateFileA("NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                           &sa, OPEN_EXISTING, 0, NULL);
  if (log == INVALID_HANDLE_VALUE) { if (nul != INVALID_HANDLE_VALUE) CloseHandle(nul); return false; }
  char *cmd = runnerCommandLine(argv, strcmp(argv[0], "sh") == 0 || strcmp(argv[0], "bash") == 0);
  if (!cmd) { CloseHandle(log); if (nul != INVALID_HANDLE_VALUE) CloseHandle(nul); return false; }
  STARTUPINFOA si; PROCESS_INFORMATION pi;
  memset(&si, 0, sizeof(si)); memset(&pi, 0, sizeof(pi)); si.cb = sizeof(si);
  si.dwFlags = STARTF_USESTDHANDLES;
  si.hStdInput = nul == INVALID_HANDLE_VALUE ? GetStdHandle(STD_INPUT_HANDLE) : nul;
  si.hStdOutput = log; si.hStdError = log;
  BOOL ok = CreateProcessA(NULL, cmd, NULL, NULL, TRUE,
                           DETACHED_PROCESS | CREATE_NEW_PROCESS_GROUP,
                           NULL, NULL, &si, &pi);
  free(cmd); CloseHandle(log); if (nul != INVALID_HANDLE_VALUE) CloseHandle(nul);
  if (!ok) return false;
  if (outPid) *outPid = (int)pi.dwProcessId;
  CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
  return true;
}
#endif

static int spawnCaptured(char *const argv[], const char *cwd, const char *logPath) {
#ifdef _WIN32
  STARTUPINFOA si; PROCESS_INFORMATION pi;
  memset(&si, 0, sizeof(si)); memset(&pi, 0, sizeof(pi)); si.cb = sizeof(si);
  SECURITY_ATTRIBUTES sa;
  sa.nLength = sizeof(sa); sa.lpSecurityDescriptor = NULL; sa.bInheritHandle = TRUE;
  HANDLE out = CreateFileA(logPath, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                           &sa, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
  if (out == INVALID_HANDLE_VALUE) die("gagal membuka log tes %s", logPath);
  si.dwFlags = STARTF_USESTDHANDLES;
  si.hStdOutput = out; si.hStdError = out; si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
  char *cmd = runnerCommandLine(argv, false);
  if (!cmd) { CloseHandle(out); die("kehabisan memori saat menyusun command line"); }
  BOOL ok = CreateProcessA(NULL, cmd, NULL, NULL, TRUE, CREATE_NEW_PROCESS_GROUP,
                           NULL, cwd, &si, &pi);
  free(cmd); CloseHandle(out);
  if (!ok) die("CreateProcess gagal untuk %s (Windows error %lu)", argv[0], GetLastError());
  if (g_testJob && !AssignProcessToJobObject(g_testJob, pi.hProcess)) {
    DWORD err = GetLastError();
    TerminateProcess(pi.hProcess, 2);
    CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
    die("gagal memasukkan proses tes ke Job Object (Windows error %lu)", err);
  }
  CloseHandle(pi.hThread);
  WaitForSingleObject(pi.hProcess, INFINITE);
  DWORD code = 2; GetExitCodeProcess(pi.hProcess, &code); CloseHandle(pi.hProcess);
  return (int)code;
#else
  pid_t pid = fork();
  if (pid < 0) die("fork gagal: %s", strerror(errno));
  if (pid == 0) {
    if (cwd && chdir(cwd) != 0) _exit(126);
    int fd = open(logPath, O_CREAT | O_WRONLY | O_TRUNC, 0644);
    if (fd < 0) _exit(125);
    dup2(fd, STDOUT_FILENO); dup2(fd, STDERR_FILENO); close(fd);
    if (strchr(argv[0], '/')) execv(argv[0], argv); else execvp(argv[0], argv);
    _exit(127);
  }
  int st = 0;
  while (waitpid(pid, &st, 0) < 0) if (errno != EINTR) die("waitpid gagal: %s", strerror(errno));
  if (WIFEXITED(st)) return WEXITSTATUS(st);
  if (WIFSIGNALED(st)) return 128 + WTERMSIG(st);
  return 2;
#endif
}

static void teeLog(const char *path) {
  FILE *fp = fopen(path, "rb");
  if (!fp) return;
  char buf[8192];
  size_t got;
  while ((got = fread(buf, 1, sizeof(buf), fp)) > 0) {
    fwrite(buf, 1, got, stdout);
    if (g_log) fwrite(buf, 1, got, g_log);
  }
  fclose(fp);
  fflush(stdout);
  if (g_log) fflush(g_log);
}

/* Total byte artefak build (pembilang persen prepare di watcher). */
static long long artifactBytes(const char *dir) {
  static const char *art[] = {"build", "bin", "lib", "dist", "modules", ".satria"};
  long long total = 0;
  for (size_t i = 0; i < sizeof(art) / sizeof(art[0]); i++) {
    char p[XBUF];
    joinPath(p, sizeof(p), dir, art[i]);
    if (!fsDirExists(p)) continue;
    List files = {0};
    walkDir(p, "", &files);
    for (int k = 0; k < files.count; k++) total += fsFileSize(files.items[k]);
    listFree(&files);
  }
  return total;
}

static void buildSnap(uint64_t fixHash) {
  if (!g.snap.count) return;
  char envp[XBUF];
  joinPath(envp, sizeof(envp), g.snapd, "snap.env");
  uint64_t id = 1469598103934665603ULL;
  id = fnvStr(id, g.tname);
  id = fnvStr(id, g.binId);
  id = fnvBytes(id, &fixHash, sizeof(fixHash));
  char idTxt[64];
  snprintf(idTxt, sizeof(idTxt), "SNAP_ID=%016llx", (unsigned long long)id);

  char *old = readAll(envp);
  bool match = old && strstr(old, idTxt);
  free(old);
  if (match) {
    sayf("> Snap : identitas cocok, tidak dibangun ulang\n");
    return;
  }

  sayf("> Snap : build cold sekali\n");
  long long prevBytes = artifactBytes(g.snapd);
  char snapDir[XBUF], snapReg[XBUF + 64];
  joinPath(snapDir, sizeof(snapDir), g.stage, "snap");
  mkdirs(snapDir);
  snprintf(snapReg, sizeof(snapReg), "%s/%d.pid", snapDir, (int)getpid());
  char regTxt[320];
  snprintf(regTxt, sizeof(regTxt), "%s cold %lld\n", g.tname, prevBytes);
  writeText(snapReg, regTxt);
  fsRemoveTree(g.snapd);
  copyTree(g.fix, g.snapd);
  char logp[XBUF];
  joinPath(logp, sizeof(logp), g.logdir, "snap-build.log");
  char *argv[] = {g.pin, g.jobsArg, "-w", NULL};
  long long t0 = (long long)portMonoMs();
  int rc = spawnCaptured(argv, g.snapd, logp);
  long long secs = ((long long)portMonoMs() - t0) / 1000;
  fsRemoveFile(snapReg);
  if (rc != 0) die("build snap gagal (rc=%d), lihat %s", rc, logp);
  char buf[256];
  snprintf(buf, sizeof(buf), "%s\nSNAP_BUILT_S=%lld\n", idTxt, secs);
  writeText(envp, buf);
  sayf("> Snap : selesai dalam %lld s\n", secs);
}

static void discovery(void) {
  mkdirs(g.disc);
  char tsv[XBUF];
  joinPath(tsv, sizeof(tsv), g.disc, "sources.tsv");
  char discw[XBUF];
  joinPath(discw, sizeof(discw), g.t, "discw");
  fsRemoveTree(discw);
  copyTree(g.fix, discw);
  char logp[XBUF];
  joinPath(logp, sizeof(logp), g.logdir, "discovery.log");
  char *argv[] = {g.pin, g.jobsArg, "-w", "-g", "compdb", NULL};
  int rc = spawnCaptured(argv, discw, logp);
  if (rc != 0) die("discovery compdb gagal, lihat %s", logp);
  char json[XBUF];
  joinPath(json, sizeof(json), discw, "compile_commands.json");
  if (!testCompdbToTsv(json, tsv)) die("discovery: compdb tanpa entri (lihat %s)", logp);

  FILE *fp = fopen(tsv, "r");
  if (!fp) die("discovery: gagal membaca %s", tsv);
  List projs = {0};
  int lines = 0;
  char line[4096];
  while (fgets(line, sizeof(line), fp)) {
    char *tab = strchr(line, '\t');
    if (!tab) continue;
    *tab = '\0';
    listAddUnique(&projs, line);
    lines++;
  }
  fclose(fp);
  if (!lines) die("discovery: compdb tanpa entri (lihat %s)", logp);
  sayf("> Discovery : %d proyek, %d unit kompilasi (-w -g compdb)\n", projs.count, lines);
  listFree(&projs);
  fsRemoveTree(discw);
  setenv("UNIT_DISCOVERY", g.disc, 1);
}

/* ==================== plan, timing, run.env ==================== */

/* timing.prev.tsv = gabungan prev lama + timing run terakhir (run terakhir
   menang). Denominator persen watcher; run -s yang memilih subset tidak
   menyempitkan cakupan. */
static void mergeTimingPrev(const char *tim, const char *prev) {
  List keys = {0}, lines = {0};
  const char *src[2] = {prev, tim};
  for (int s = 0; s < 2; s++) {
    FILE *fp = fopen(src[s], "r");
    if (!fp) continue;
    char line[4096];
    while (fgets(line, sizeof(line), fp)) {
      char *tab = strchr(line, '\t');
      if (!tab) continue;
      size_t kl = (size_t)(tab - line);
      if (kl >= 500) continue;
      char key[512];
      memcpy(key, line, kl);
      key[kl] = '\0';
      if (!key[0] || strcmp(key, "operasi") == 0) continue;
      size_t ll = strlen(line);
      char *dup = malloc(ll + 1);
      if (!dup) continue;
      memcpy(dup, line, ll + 1);
      int idx = -1;
      for (int i = 0; i < keys.count; i++)
        if (strcmp(keys.items[i], key) == 0) {
          idx = i;
          break;
        }
      if (idx >= 0) {
        free(lines.items[idx]);
        lines.items[idx] = dup;
      } else {
        listAdd(&keys, key);
        listAdd(&lines, dup);
        free(dup);
      }
    }
    fclose(fp);
  }
  if (lines.count) {
    FILE *out = fopen(prev, "w");
    if (out) {
      fputs("operasi\tfase\tms\tpass\tfail\tpre\tsleep_ms\twork_ms\n", out);
      for (int i = 0; i < lines.count; i++) fputs(lines.items[i], out);
      fclose(out);
    }
  }
  listFree(&keys);
  listFree(&lines);
}

static void writePlan(void) {
  char plan[XBUF];
  joinPath(plan, sizeof(plan), g.logdir, "plan.tsv");
  FILE *fp = fopen(plan, "w");
  if (!fp) die("gagal menulis %s", plan);
  int n = 0;
  for (int i = 0; i < g.cold.count; i++) fprintf(fp, "%d\t%s\tcold\n", ++n, g.cold.items[i]);
  for (int i = 0; i < g.snap.count; i++) fprintf(fp, "%d\t%s\tsnap\n", ++n, g.snap.items[i]);
  fclose(fp);

  char timing[XBUF];
  joinPath(timing, sizeof(timing), g.logdir, "timing.tsv");
  char prevTim[XBUF];
  joinPath(prevTim, sizeof(prevTim), g.logdir, "timing.prev.tsv");
  mergeTimingPrev(timing, prevTim);
  fp = fopen(timing, "w");
  if (!fp) die("gagal menulis %s", timing);
  fprintf(fp, "operasi\tfase\tms\tpass\tfail\tpre\tsleep_ms\twork_ms\n");
  char envp[XBUF];
  joinPath(envp, sizeof(envp), g.snapd, "snap.env");
  char *env = readAll(envp);
  if (env) {
    char *p = strstr(env, "SNAP_BUILT_S=");
    if (p) {
      long secs = strtol(p + strlen("SNAP_BUILT_S="), NULL, 10);
      fprintf(fp, "snap-build\tsnap\t%ld\t-\t-\t-\t-\t-\n", secs * 1000);
    }
    free(env);
  }
  fclose(fp);

  char runenv[XBUF];
  joinPath(runenv, sizeof(runenv), g.logdir, "run.env");
  time_t now = time(NULL);
  struct tm tmv;
  testGmtime(&now, &tmv);
  char stamp[64];
  strftime(stamp, sizeof(stamp), "%Y-%m-%dT%H:%M:%SZ", &tmv);
  fp = fopen(runenv, "w");
  if (!fp) die("gagal menulis %s", runenv);
  fprintf(fp,
          "RUN_STARTED=%s\nRUN_BINARY=%s\nRUN_ORIGINAL=%s\nRUN_BINARY_SHA=%s\n"
          "RUN_PINNED=%s\nRUN_TARGET=%s\nRUN_TARGET_SRC=%s\nRUN_JOBS=%d\n"
          "RUN_BACKGROUND=%d\nRUN_SNAP_ID=\nRUN_TESTS_COLD=%d\nRUN_TESTS_SNAP=%d\n"
          "RUN_LOG=%s\n",
          stamp, g.pin, g.pin, g.binId, g.pin, g.tname, g.target, g.jobs, g.bg,
          g.cold.count, g.snap.count, g.log);
  fclose(fp);
}

/* ==================== eksekusi ==================== */

typedef struct {
  char name[256];
  char mode[16];
  long long ms, sleepMs, workMs;
  int pass, fail, pre;
} Row;

static Row rows[512];
static int nrows;

static void resetWork(const char *mode) {
  fsRemoveTree(g.work);
  copyTree(g.fix, g.work);
  if (strcmp(mode, "snap") == 0) {
    const char *art[] = {".satria", "bin", "lib", "build", "modules", "dist",
                         "compile_commands.json"};
    for (size_t i = 0; i < sizeof(art) / sizeof(art[0]); i++) {
      char src[XBUF], dst[XBUF];
      joinPath(src, sizeof(src), g.snapd, art[i]);
      if (!fsFileExists(src)) continue;
      joinPath(dst, sizeof(dst), g.work, art[i]);
      copyTree(src, dst);
    }
  }
}

static long long sleepTotal(void) {
  FILE *fp = fopen(g.sleepLog, "r");
  if (!fp) return 0;
  double total = 0;
  char name[256];
  double v;
  while (fscanf(fp, "%255s %lf", name, &v) == 2) total += v;
  fclose(fp);
  return (long long)(total * 1000.0);
}

static int countPrefix(const char *path, const char *prefix, size_t pl) {
  FILE *fp = fopen(path, "r");
  if (!fp) return 0;
  char line[8192];
  int n = 0;
  while (fgets(line, sizeof(line), fp))
    if (strncmp(line, prefix, pl) == 0) n++;
  fclose(fp);
  return n;
}

static void runTest(const char *name, const char *mode, bool dsl) {
  g.total++;
  long long epoch = (long long)(time(NULL)) * 1000;
  char ext[8] = ".sh";
  if (dsl) {
    char t[XBUF];
    snprintf(t, sizeof(t), "%s/common/%s.test", g.stage, name);
    copyStr(ext, sizeof(ext), fsFileExists(t) ? ".test" : ".t");
  }
  sayf("> Running %s%s [%s]... @%lld\n", name, ext, mode, epoch);

  long long t0 = (long long)portMonoMs();
  resetWork(mode);
  fsRemoveTree(g.tmpd);
  mkdirs(g.tmpd);
  FILE *sf = fopen(g.sleepLog, "w");
  if (sf) fclose(sf);

  char testPath[XBUF], logp[XBUF];
  joinPath(logp, sizeof(logp), g.logdir, name);
  snprintf(testPath, sizeof(testPath), "%s/common/%s%s", g.stage, name, ext);
  size_t ll = strlen(logp);
  snprintf(logp + ll, sizeof(logp) - ll, ".log");

  setenv("UNIT_TEST_NAME", name, 1);
  setenv("UNIT_CLASS", mode, 1);
  int rc;
  if (dsl) {
    char *argv[] = {g.pin, "test", testPath, NULL};
    rc = spawnCaptured(argv, g.work, logp);
  } else {
    char *argv[] = {"sh", testPath, g.wrap, g.fix, NULL};
    rc = spawnCaptured(argv, g.work, logp);
  }
  (void)rc;

  long long t1 = (long long)portMonoMs();
  teeLog(logp);
  long long ms = t1 - t0;
  long long sleepMs = sleepTotal();
  long long workMs = ms - sleepMs;
  if (workMs < 0) workMs = 0;

  int p = countPrefix(logp, "PASS", 4);
  int f = countPrefix(logp, "FAIL", 4);
  int pre = countPrefix(logp, "PRECONDITION", 12);
  g.pass += p;
  g.fail += f;
  g.pre += pre;

  char timing[XBUF];
  joinPath(timing, sizeof(timing), g.logdir, "timing.tsv");
  FILE *tf = fopen(timing, "a");
  if (tf) {
    fprintf(tf, "%s\t%s\t%lld\t%d\t%d\t%d\t%lld\t%lld\n", name, mode, ms, p, f, pre, sleepMs,
            workMs);
    fclose(tf);
  }
  if (nrows < (int)(sizeof(rows) / sizeof(rows[0]))) {
    Row *r = &rows[nrows++];
    copyStr(r->name, sizeof(r->name), name);
    copyStr(r->mode, sizeof(r->mode), mode);
    r->ms = ms;
    r->sleepMs = sleepMs;
    r->workMs = workMs;
    r->pass = p;
    r->fail = f;
    r->pre = pre;
  }
  sayf("> Selesai %s [%s] %lld.%03llds\n", name, mode, ms / 1000, ms % 1000);

  char result[300];
  if (f > 0)
    snprintf(result, sizeof(result), "FAIL %s (%d)", name, f);
  else if (pre > 0)
    snprintf(result, sizeof(result), "PRE %s (%d)", name, pre);
  else
    snprintf(result, sizeof(result), "OK   %s (%d)", name, p);
  listAdd(&g.results, result);
}

/* `satria test pause <target>` menulis pause.flag; runner berhenti tepat
   sebelum tes berikutnya (tes yang sedang berjalan dibiarkan selesai). */
static bool pauseRequested(void) {
  char p[XBUF];
  joinPath(p, sizeof(p), g.logdir, "pause.flag");
  if (!fsFileExists(p)) return false;
  unlink(p);
  return true;
}

static int cmpWork(const void *a, const void *b) {
  const Row *x = a, *y = b;
  return (x->workMs < y->workMs) - (x->workMs > y->workMs);
}

static int runAll(void) {
  long long t0 = (long long)portMonoMs();
  for (int i = 0; i < g.cold.count; i++) {
    if (pauseRequested()) {
      g.paused = 1;
      break;
    }
    char testPath[XBUF];
    snprintf(testPath, sizeof(testPath), "%s/common/%s.test", g.stage, g.cold.items[i]);
    bool dsl = fsFileExists(testPath);
    if (!dsl) {
      snprintf(testPath, sizeof(testPath), "%s/common/%s.t", g.stage, g.cold.items[i]);
      dsl = fsFileExists(testPath);
    }
    runTest(g.cold.items[i], "cold", dsl);
  }
  for (int i = 0; !g.paused && i < g.snap.count; i++) {
    if (pauseRequested()) {
      g.paused = 1;
      break;
    }
    char testPath[XBUF];
    snprintf(testPath, sizeof(testPath), "%s/common/%s.test", g.stage, g.snap.items[i]);
    bool dsl = fsFileExists(testPath);
    if (!dsl) {
      snprintf(testPath, sizeof(testPath), "%s/common/%s.t", g.stage, g.snap.items[i]);
      dsl = fsFileExists(testPath);
    }
    runTest(g.snap.items[i], "snap", dsl);
  }

  char timing[XBUF];
  joinPath(timing, sizeof(timing), g.logdir, "timing.tsv");

  /* Pause: run berhenti terkendali tanpa RUN_ENDED — watcher tahu dari
     RUN_PAUSED=1 bahwa run belum selesai. */
  if (g.paused) {
    char runenv[XBUF];
    joinPath(runenv, sizeof(runenv), g.logdir, "run.env");
    FILE *rf = fopen(runenv, "a");
    if (rf) {
      fputs("RUN_PAUSED=1\n", rf);
      fclose(rf);
    }
    List rem = {0};
    remainingList(g.logdir, &rem);
    sayf("==========================================\n");
    sayf("Paused : %d tes selesai, sisa %d — lanjutkan dengan: satria test resume %s\n",
         g.total, rem.count, g.tname);
    listFree(&rem);
    sayf("Timing : %s\n", timing);
    return 0;
  }

  long long elapsed = (long long)portMonoMs() - t0;
  /* RUN_ENDED/RUN_ELAPSED_MS: penanda selesai untuk watcher. */
  {
    char runenv[XBUF];
    joinPath(runenv, sizeof(runenv), g.logdir, "run.env");
    FILE *rf = fopen(runenv, "a");
    if (rf) {
      time_t now = time(NULL);
      struct tm tmv;
      testGmtime(&now, &tmv);
      char stamp[64];
      strftime(stamp, sizeof(stamp), "%Y-%m-%dT%H:%M:%SZ", &tmv);
      fprintf(rf, "RUN_ENDED=%s\nRUN_ELAPSED_MS=%lld\n", stamp, elapsed);
      fclose(rf);
    }
  }
  sayf("==========================================\n");
  sayf("Ringkasan: PASS=%d FAIL=%d PRE=%d tes=%d target=%s\n", g.pass, g.fail, g.pre, g.total,
       g.tname);
  for (int i = 0; i < g.results.count; i++) sayf("  %s\n", g.results.items[i]);
  sayf("Waktu total : %lld.%03lld s\n", elapsed / 1000, elapsed % 1000);
  sayf("5 tes terlama (kerja tanpa tunggu):\n");
  Row sorted[512];
  int ns = nrows;
  memcpy(sorted, rows, (size_t)ns * sizeof(Row));
  qsort(sorted, (size_t)ns, sizeof(Row), cmpWork);
  for (int i = ns - 1, k = 0; i >= 0 && k < 5; i--, k++)
    sayf("  %-30s %-5s kerja %7.3f s  tunggu %6.3f s  total %7.3f s\n", sorted[i].name,
         sorted[i].mode, sorted[i].workMs / 1000.0, sorted[i].sleepMs / 1000.0,
         sorted[i].ms / 1000.0);
  sayf("Timing : %s\n", timing);
  sayf("Log    : %s\n", g.log);
  return g.fail == 0 ? 0 : 1;
}

/* ==================== CLI ==================== */

static const char *runnerDefaultStage(char *out, size_t cap) {
#ifdef _WIN32
  const char *tmp = getenv("TEMP");
  if (!tmp || !*tmp) tmp = ".";
  snprintf(out, cap, "%s/satria-unit", tmp);
  return out;
#else
  (void)out; (void)cap;
  return "/tmp/satria-unit";
#endif
}

static void absPath(const char *in, char *out, size_t n) {
  if (in[0] == '/' || in[0] == '\\' ||
      (isalpha((unsigned char)in[0]) && in[1] == ':')) {
    copyStr(out, n, in);
    return;
  }
  char cwd[SATRIA_MAX_PATH];
  if (!fsGetCwd(cwd, sizeof(cwd))) die("tidak dapat membaca cwd");
  joinPath(out, n, cwd, in);
}

int testRunnerMain(int argc, const char *const *argv, const char *root, const char *bin) {
  const char *target = NULL, *optLog = NULL;
  List sel = {0};
  int jobs = 2;
  bool clean = false, bg = false, watch = false, verbose = false, keep = false;
  for (int i = 0; i < argc; i++) {
    const char *a = argv[i];
    if (strcmp(a, "-j") == 0) {
      if (++i >= argc) die("-j memerlukan angka");
      jobs = atoi(argv[i]);
      if (jobs <= 0) die("-j harus bilangan bulat > 0");
    } else if (strncmp(a, "-j", 2) == 0 && a[2]) {
      jobs = atoi(a + 2);
      if (jobs <= 0) die("-j harus bilangan bulat > 0");
    } else if (strcmp(a, "-s") == 0 || strcmp(a, "--select") == 0) {
      if (++i >= argc) die("-s/--select memerlukan nama tes");
      listAddCsv(&sel, argv[i]);
    } else if (strcmp(a, "-o") == 0) {
      if (++i >= argc) die("-o memerlukan path log");
      optLog = argv[i];
    } else if (strcmp(a, "--clean") == 0) {
      clean = true;
    } else if (strcmp(a, "-b") == 0) {
      bg = true;
    } else if (strcmp(a, "--verbose") == 0) {
      verbose = true;
    } else if (strcmp(a, "--keep") == 0) {
      keep = true;
    } else if (strcmp(a, "-w") == 0 || strcmp(a, "--watch") == 0) {
      watch = true;
    } else if (strcmp(a, "-h") == 0 || strcmp(a, "--help") == 0) {
      printf("pemakaian: satria test <target> [-j N] [-s tes[,tes...]] [-o log] "
             "[--clean] [-b] | -w [target] | stop|pause|resume <target>\n");
      listFree(&sel);
      return 0;
    } else if (a[0] == '-') {
      die("opsi tidak dikenal: %s", a);
    } else if (!target) {
      target = a;
    } else {
      die("argumen berlebih: %s", a);
    }
  }
  /* Watcher (M4d): read-only, target opsional. */
  if (watch) {
    if (bg) die("-w hanya menampilkan status; jangan digabung dengan -b");
    if (clean) die("-w dan --clean tidak bisa digabung");
    if (sel.count) die("-w tidak menerima -s/--select (watcher tidak memilih tes)");
    const char *stageEnv = getenv("UNIT_STAGE");
    char stagePath[SATRIA_MAX_PATH], defaultStage[SATRIA_MAX_PATH];
    copyStr(stagePath, sizeof(stagePath),
            (stageEnv && *stageEnv) ? stageEnv : runnerDefaultStage(defaultStage, sizeof(defaultStage)));
    listFree(&sel);
    return testWatchMain(target ? target : "", optLog ? optLog : "", stagePath, verbose);
  }
  if (!target) {
    listFree(&sel);
    die("perlu <target>");
  }
  if (!*target || strchr(target, '/') || target[0] == '.') die("nama target tidak valid: %s", target);
  if (!*bin || access(bin, X_OK) != 0)
    die("binary tidak ditemukan atau tidak dapat dieksekusi: %s", bin);

  memset(&g, 0, sizeof(g));
  copyStr(g.tname, sizeof(g.tname), target);
  copyStr(g.root, sizeof(g.root), root);
  joinPath(g.tests, sizeof(g.tests), g.root, "tests/unit");
  joinPath(g.target, sizeof(g.target), g.root, "tests");
  size_t tl = strlen(g.target);
  snprintf(g.target + tl, sizeof(g.target) - tl, "/%s", target);
  if (!fsDirExists(g.target)) die("target tidak ditemukan: tests/%s", target);

  const char *stageEnv = getenv("UNIT_STAGE");
  char defaultStage[SATRIA_MAX_PATH];
  copyStr(g.stage, sizeof(g.stage),
          (stageEnv && *stageEnv) ? stageEnv : runnerDefaultStage(defaultStage, sizeof(defaultStage)));
  joinPath(g.t, sizeof(g.t), g.stage, "targets");
  tl = strlen(g.t);
  snprintf(g.t + tl, sizeof(g.t) - tl, "/%s", target);
  joinPath(g.logdir, sizeof(g.logdir), g.t, "log");
  if (clean) {
    fsRemoveTree(g.t);
    printf("dihapus: %s\n", g.t);
    listFree(&sel);
    return 0;
  }
  mkdirs(g.logdir);
  /* --keep: exec.c membaca UNIT_KEEP untuk mempertahankan semua work dir. Diset di
     sini agar run latar (-b, proses anak) ikut mewarisinya. */
  if (keep) setenv("UNIT_KEEP", "1", 1);

  char self[XBUF];
  absPath(bin, self, sizeof(self));
  copyStr(g.pin, sizeof(g.pin), self);
  copyStr(g.log, sizeof(g.log), optLog ? optLog : "");
  if (!g.log[0]) joinPath(g.log, sizeof(g.log), g.logdir, "unit.log");
  mkparent(g.log);

  char pidPath[XBUF];
  joinPath(pidPath, sizeof(pidPath), g.logdir, "run.pid");
  pid_t oldPid;
  if (readPidFile(pidPath, &oldPid) && oldPid > 0 && oldPid != getpid() && procAlive(oldPid))
    die("run lain masih aktif pada target %s (PID %d). Hentikan dulu: satria test stop %s",
        target, (int)oldPid, target);

  /* -b: jalankan ulang runner sebagai proses detached lintas platform. */
  if (bg) {
    char **child = calloc((size_t)argc + 4, sizeof(char *));
    if (!child) die("kehabisan memori untuk background runner");
    int n = 0;
    child[n++] = (char *)g.pin;
    child[n++] = "test";
    child[n++] = "--run";
    /* --verbose hanya untuk watcher; --keep tetap diteruskan (juga lewat env). */
    for (int i = 0; i < argc; i++)
      if (strcmp(argv[i], "-b") != 0 && strcmp(argv[i], "--verbose") != 0) child[n++] = (char *)argv[i];
    child[n] = NULL;
    int pid = 0;
    setenv("UNIT_V1_CHILD", "1", 1);
#ifdef _WIN32
    bool spawned = runnerSpawnDetached(child, g.log, &pid);
#else
    bool spawned = procSpawnDetached(child, g.log, &pid);
#endif
    setenv("UNIT_V1_CHILD", "", 1);
    free(child);
    if (!spawned) die("gagal menjalankan runner background");
    char bgp[XBUF], txt[32];
    joinPath(bgp, sizeof(bgp), g.logdir, "bg.pid");
    snprintf(txt, sizeof(txt), "%d\n", pid);
    writeText(bgp, txt);
    printf("Berjalan di background\n  PID : %d\n  Log : %s\n  Stop: satria test stop %s\n",
           pid, g.log, target);
    listFree(&sel);
    return 0;
  }

  g_log = fopen(g.log, "w");
  if (!g_log) die("gagal membuka log %s", g.log);

  char pidTxt[32];
  snprintf(pidTxt, sizeof(pidTxt), "%d\n", (int)getpid());
  writeText(pidPath, pidTxt);
#ifdef _WIN32
  g_testJob = CreateJobObjectA(NULL, NULL);
  if (!g_testJob) die("gagal membuat Job Object (Windows error %lu)", GetLastError());
  {
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION ji;
    memset(&ji, 0, sizeof(ji));
    ji.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (!SetInformationJobObject(g_testJob, JobObjectExtendedLimitInformation, &ji, sizeof(ji)))
      die("gagal mengatur Job Object (Windows error %lu)", GetLastError());
  }
#endif
#ifndef _WIN32
  if (bg || getenv("UNIT_V1_CHILD")) {
    copyStr(g_runPidPath, sizeof(g_runPidPath), pidPath);
    signal(SIGTERM, onBgSignal); signal(SIGINT, onBgSignal); signal(SIGHUP, onBgSignal);
  }
#endif

  g.jobs = jobs;
  g.bg = (bg || getenv("UNIT_V1_CHILD")) ? 1 : 0;
  snprintf(g.jobsArg, sizeof(g.jobsArg), "-j%d", jobs);
  joinPath(g.fix, sizeof(g.fix), g.t, "fixture");
  joinPath(g.snapd, sizeof(g.snapd), g.t, "snap");
  joinPath(g.work, sizeof(g.work), g.t, "work");
  joinPath(g.tmpd, sizeof(g.tmpd), g.t, "t");
  joinPath(g.disc, sizeof(g.disc), g.t, "discovery");

  setenv("UNIT_REPO", g.root, 1);
  setenv("UNIT_TMP", g.tmpd, 1);
  setenv("UNIT_BASE", g.t, 1);
  setenv("UNIT_FIXTURE", g.fix, 1);
  setenv("UNIT_DISCOVERY", g.disc, 1);
  setenv("UNIT_SLEEP_LOG", g.sleepLog, 1);
  char cmdTxt[XBUF];
  joinPath(cmdTxt, sizeof(cmdTxt), g.root, "src/cmd.txt");
  setenv("SATRIA_CMD", cmdTxt, 1);
  setenv("SATRIA", g.pin, 1);
  setenv("NO_COLOR", "1", 1);

  staging();
  setenv("SATRIA", g.pin, 1);
  validateClasses();
  selectTests(&sel);
  listFree(&sel);
  prepareFixture();
  uint64_t fixHash = treeContentStamp(g.fix);
  buildSnap(fixHash);
  discovery();
  writePlan();

  int rc = runAll();
#ifdef _WIN32
  if (g_testJob) { CloseHandle(g_testJob); g_testJob = NULL; }
#endif
  fsRemoveFile(pidPath);
  if (g_log) fclose(g_log);
  listFree(&g.cold);
  listFree(&g.snap);
  listFree(&g.results);
  return rc;
}

/* ==================== kendali run: stop/pause/resume ==================== */

static bool pidAlive(long pid) { return pid > 0 && procAlive((int)pid); }

static long pidInFile(const char *path) {
  pid_t p = 0;
  return readPidFile(path, &p) ? (long)p : 0;
}

#if defined(__linux__)
/* Rekursif membunuh keturunan (padanan kill_children bash): baca ppid dari
   /proc/<pid>/stat — nama proses bisa memuat ')' jadi parse setelah ')' terakhir. */
static void killChildTree(pid_t parent) {
  DIR *d = opendir("/proc");
  if (!d) return;
  struct dirent *e;
  while ((e = readdir(d))) {
    if (!isdigit((unsigned char)e->d_name[0])) continue;
    char path[512], buf[512];
    snprintf(path, sizeof(path), "/proc/%s/stat", e->d_name);
    FILE *fp = fopen(path, "r");
    if (!fp) continue;
    long ppid = 0;
    if (fgets(buf, sizeof(buf), fp)) {
      char *rp = strrchr(buf, ')');
      if (!rp || sscanf(rp + 1, " %*c %ld", &ppid) != 1) ppid = 0;
    }
    fclose(fp);
    if (ppid == (long)parent) {
      pid_t kid = (pid_t)atol(e->d_name);
      killChildTree(kid);
      kill(kid, SIGKILL);
    }
  }
  closedir(d);
}
#else
static void killChildTree(pid_t parent) { (void)parent; }
#endif

static void envValue(const char *path, const char *key, char *out, size_t n) {
  out[0] = '\0';
  FILE *fp = fopen(path, "r");
  if (!fp) return;
  char line[2048];
  size_t kl = strlen(key);
  while (fgets(line, sizeof(line), fp)) {
    if (strncmp(line, key, kl) != 0 || line[kl] != '=') continue;
    char *v = line + kl + 1;
    size_t len = strlen(v);
    while (len && (v[len - 1] == '\n' || v[len - 1] == '\r')) v[--len] = '\0';
    copyStr(out, n, v);
    break;
  }
  fclose(fp);
}

int testRunnerControl(const char *mode, const char *target, const char *root) {
  if (!target || !*target) {
    fprintf(stderr, "Error: %s perlu <target>\n", mode);
    return 2;
  }
  if (strchr(target, '/') || target[0] == '.') {
    fprintf(stderr, "Error: nama target tidak valid: %s\n", target);
    return 1;
  }
  const char *st = getenv("UNIT_STAGE");
  char stage[SATRIA_MAX_PATH], defaultStage[SATRIA_MAX_PATH];
  copyStr(stage, sizeof(stage),
          (st && *st) ? st : runnerDefaultStage(defaultStage, sizeof(defaultStage)));
  char tdir[XBUF], logdir[XBUF + 512];
  char pidp[XBUF + 1024], bgp[XBUF + 1024], flag[XBUF + 1024];
  snprintf(tdir, sizeof(tdir), "%s/targets/%s", stage, target);
  if (!fsDirExists(tdir)) {
    fprintf(stderr, "Error: target belum pernah dijalankan: %s\n", tdir);
    return 1;
  }
  snprintf(logdir, sizeof(logdir), "%s/log", tdir);
  if (!fsDirExists(logdir)) {
    fprintf(stderr, "Error: tidak ada log run di %s\n", logdir);
    return 1;
  }
  snprintf(pidp, sizeof(pidp), "%s/run.pid", logdir);
  snprintf(bgp, sizeof(bgp), "%s/bg.pid", logdir);
  snprintf(flag, sizeof(flag), "%s/pause.flag", logdir);

  if (strcmp(mode, "pause") == 0) {
    long rpid = pidInFile(pidp);
    if (!pidAlive(rpid)) {
      fprintf(stderr,
              "Error: tidak ada run aktif di target %s — pause hanya untuk run yang "
              "sedang berjalan\n",
              target);
      return 1;
    }
    FILE *fp = fopen(flag, "w");
    if (fp) fclose(fp);
    printf("> Pause : ditandai (pid %ld) — berhenti setelah tes berjalan selesai\n", rpid);
    printf("> Pause : lanjutkan dengan: satria test resume %s\n", target);
    return 0;
  }

  if (strcmp(mode, "stop") == 0) {
    long rpid = pidInFile(pidp);
    if (!pidAlive(rpid)) rpid = pidInFile(bgp);
    if (!pidAlive(rpid)) {
      fprintf(stderr, "Error: tidak ada run aktif di target %s\n", target);
      return 1;
    }
    List rem = {0};
    remainingList(logdir, &rem);
    int nsisa = rem.count;
    listFree(&rem);
#ifdef _WIN32
    HANDLE ph = OpenProcess(PROCESS_TERMINATE, FALSE, (DWORD)rpid);
    if (ph) { TerminateProcess(ph, 1); CloseHandle(ph); }
    procSleepMs(200);
#else
    killChildTree((pid_t)rpid);
    kill((pid_t)rpid, SIGTERM);
    usleep(200000);
    if (pidAlive(rpid)) kill((pid_t)rpid, SIGKILL);
#endif
    unlink(pidp);
    unlink(bgp);
    char snapPid[XBUF + 64];
    snprintf(snapPid, sizeof(snapPid), "%s/snap/%ld.pid", stage, rpid);
    unlink(snapPid);
    printf("> Stop : run %s (pid %ld) dihentikan\n", target, rpid);
    if (nsisa > 0)
      printf("> Stop : sisa %d tes — lanjutkan dengan: satria test resume %s\n", nsisa,
             target);
    return 0;
  }

  /* resume */
  long rpid = pidInFile(pidp);
  if (pidAlive(rpid)) {
    fprintf(stderr,
            "Error: run masih aktif di target %s (pid %ld) — hentikan dulu: satria test "
            "stop %s\n",
            target, rpid, target);
    return 1;
  }
  char planp[XBUF + 1024], envp[XBUF + 1024];
  snprintf(planp, sizeof(planp), "%s/plan.tsv", logdir);
  snprintf(envp, sizeof(envp), "%s/run.env", logdir);
  if (!fsFileExists(planp)) {
    fprintf(stderr, "Error: belum ada plan untuk di-resume: jalankan run biasa dulu\n");
    return 1;
  }
  if (!fsFileExists(envp)) {
    fprintf(stderr, "Error: belum ada run.env untuk di-resume: jalankan run biasa dulu\n");
    return 1;
  }
  List rem = {0};
  remainingList(logdir, &rem);
  if (rem.count == 0) {
    printf("> Resume : semua tes sudah selesai di target %s — tidak ada yang dijalankan\n",
           target);
    listFree(&rem);
    return 0;
  }
  char binp[SATRIA_MAX_PATH];
  envValue(envp, "RUN_ORIGINAL", binp, sizeof(binp));
  if (!binp[0] || access(binp, X_OK) != 0) envValue(envp, "RUN_BINARY", binp, sizeof(binp));
  if (!binp[0] || access(binp, X_OK) != 0) {
    fprintf(stderr, "Error: binary run sebelumnya tidak ditemukan — jalankan run biasa\n");
    listFree(&rem);
    return 1;
  }
  printf("> Resume : sisa %d tes di %s (", rem.count, target);
  char csv[8192];
  size_t off = 0;
  csv[0] = '\0';
  for (int i = 0; i < rem.count; i++) {
    int w = snprintf(csv + off, sizeof(csv) - off, "%s%s", i ? "," : "", rem.items[i]);
    if (w < 0 || (size_t)w >= sizeof(csv) - off) break;
    off += (size_t)w;
    printf("%s%s", i ? " " : "", rem.items[i]);
  }
  printf(")\n");
  listFree(&rem);
  const char *av[3];
  av[0] = target;
  av[1] = "-s";
  av[2] = csv;
  return testRunnerMain(3, av, root, binp);
}
