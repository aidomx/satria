#include "commands.h"
#include "cache/artifact.h"
#include "log/build_log.h"
#include "log/report_blob.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef _WIN32
#include <unistd.h>
#endif
#ifdef _WIN32
#include <io.h>
#include <stdio.h>
#endif

#include "cmdhelp.h"
#include "background.h"
#include "startup.h"
#include "cmds/cmds_internal.h"
#include "compdb.h"
#include "compile.h"
#include "config.h"
#include "deps.h"
#include "embed.h"
#include "pack/pack.h"
#include "portability.h"
#include "prof/prof.h"
#include "uses/workspace.h"
#include "util.h"

/*
 * commands — command publik satria (build/init/help; clean ada di
 * cmds/cmds_state.c). Fase build yang berdiri sendiri dipisah modular:
 *   - cmds/cmds_lib.c   : fase library, kompilasi paralel, header versi.
 *   - cmds/cmds_state.c : fingerprint build, fast no-op snapshot, clean.
 */

/* Workspace menjalankan library pass lalu binary pass dalam satu proses.
   Simpan verdict byte-object dari pass pertama agar pass binary tidak memakai
   mtime object yang baru disentuh sebagai alasan relink bila byte object sama. */
#define WS_PHASE_OBJECT_MAX 128
#define WS_PHASE_PROJECT_LEN 128
typedef struct {
  char project[WS_PHASE_PROJECT_LEN];
  bool used;
  bool changed;
  bool compiled; /* ada kompilasi run ini (audit 4/11 item 1): .d/.o bisa
                    ditulis ulang anak — memo stat induk tidak boleh dipakai */
} WsPhaseObjectChange;
static WsPhaseObjectChange wsPhaseObjectChanges[WS_PHASE_OBJECT_MAX];

/* Varian bernama (commands.h): dipakai juga oleh jalur fork fase library
   (ws_batch.c) yang menstaging verdict anak ke tabel induk — nama proyek
   tidak bisa diambil dari cmdsStateWsProject() di induk (sudah direset). */
void cmdsWsPhaseVerdictSet(const char *project, bool changed) {
  if (!wsModeActive() || !project || !*project) return;
  int freeSlot = -1;
  for (int i = 0; i < WS_PHASE_OBJECT_MAX; i++) {
    if (wsPhaseObjectChanges[i].used && strcmp(wsPhaseObjectChanges[i].project, project) == 0) {
      wsPhaseObjectChanges[i].changed = changed;
      return;
    }
    if (!wsPhaseObjectChanges[i].used && freeSlot < 0) freeSlot = i;
  }
  if (freeSlot >= 0) {
    snprintf(wsPhaseObjectChanges[freeSlot].project,
             sizeof(wsPhaseObjectChanges[freeSlot].project), "%s", project);
    wsPhaseObjectChanges[freeSlot].used = true;
    wsPhaseObjectChanges[freeSlot].changed = changed;
  }
}

bool cmdsWsPhaseVerdictGet(const char *project, bool *changed) {
  if (!wsModeActive() || !project || !*project) return false;
  for (int i = 0; i < WS_PHASE_OBJECT_MAX; i++) {
    if (wsPhaseObjectChanges[i].used && strcmp(wsPhaseObjectChanges[i].project, project) == 0) {
      if (changed) *changed = wsPhaseObjectChanges[i].changed;
      return true;
    }
  }
  return false;
}

/* "Ada kompilasi" (audit todos/4_11_2026_optimizer.md item 1): dipakai
   save-walk untuk tahu apakah memo stat gerbang no-op masih valid untuk
   .o/.d proyek. Semantik OR: fase binary melaporkan 0 (biasanya tak
   mengompilasi) dan tidak boleh menurunkan fase library. */
void cmdsWsPhaseCompiledSet(const char *project, bool compiled) {
  if (!wsModeActive() || !project || !*project) return;
  for (int i = 0; i < WS_PHASE_OBJECT_MAX; i++) {
    if (wsPhaseObjectChanges[i].used && strcmp(wsPhaseObjectChanges[i].project, project) == 0) {
      if (compiled) wsPhaseObjectChanges[i].compiled = true;
      return;
    }
  }
  int freeSlot = -1;
  for (int i = 0; i < WS_PHASE_OBJECT_MAX; i++) {
    if (!wsPhaseObjectChanges[i].used) {
      freeSlot = i;
      break;
    }
  }
  if (freeSlot >= 0) {
    snprintf(wsPhaseObjectChanges[freeSlot].project,
             sizeof(wsPhaseObjectChanges[freeSlot].project), "%s", project);
    wsPhaseObjectChanges[freeSlot].used = true;
    wsPhaseObjectChanges[freeSlot].changed = false;
    wsPhaseObjectChanges[freeSlot].compiled = compiled;
  }
}

bool cmdsWsPhaseCompiledGet(const char *project, bool *compiled) {
  /* TANPA guard wsModeActive: save-walk membacanya SETELAH wsModeSet(false)
     (workspace.c menyimpan cache di akhir run). Penulisnya (Set) tetap
     dijaga ws mode, dan tiap build adalah proses baru — tidak ada data basi
     lintas run di satu proses. */
  if (!project || !*project) return false;
  for (int i = 0; i < WS_PHASE_OBJECT_MAX; i++) {
    if (wsPhaseObjectChanges[i].used && strcmp(wsPhaseObjectChanges[i].project, project) == 0) {
      if (compiled) *compiled = wsPhaseObjectChanges[i].compiled;
      return true;
    }
  }
  return false;
}

/* Jejak basi gerbang no-op (audit 30/10, kandidat 3+5 — lihat cmds_internal.h).
   Tabel kecil di memori induk: terisi saat gerbang menemukan hash isi berbeda,
   diwarisi anak fase build lewat fork, lalu dipakai validator fast-state untuk
   menilai entri yang sudah pasti basi lebih dulu. Tanpa I/O, tanpa state. */
#define WS_GATE_STALE_MAX 8
static char wsGateStale[WS_GATE_STALE_MAX][WS_PATH_LEN];
static int wsGateStaleN = 0;

void wsGateStaleMark(const char *path) {
  if (!path || !*path) return;
  for (int i = 0; i < wsGateStaleN; i++)
    if (strcmp(wsGateStale[i], path) == 0) return;
  if (wsGateStaleN >= WS_GATE_STALE_MAX) return;
  snprintf(wsGateStale[wsGateStaleN], WS_PATH_LEN, "%s", path);
  wsGateStaleN++;
}

int wsGateStaleCount(void) { return wsGateStaleN; }

const char *wsGateStalePath(int i) {
  return (i >= 0 && i < wsGateStaleN) ? wsGateStale[i] : NULL;
}

void wsPhaseObjectChangeSet(bool changed) {
  cmdsWsPhaseVerdictSet(cmdsStateWsProject(), changed);
}

bool wsPhaseObjectChangeGet(bool *changed) {
  return cmdsWsPhaseVerdictGet(cmdsStateWsProject(), changed);
}

void wsPhaseCompiledSet(bool compiled) {
  cmdsWsPhaseCompiledSet(cmdsStateWsProject(), compiled);
}

/* ==================== help (dari src/cmd.txt — sumber tunggal) ==================== */

void showHelp(void) {
  cmdHelpMain();
}

/* ==================== init ==================== */

int cmdInit(const char *buildfilePath) {
  const char *path = buildfilePath && *buildfilePath ? buildfilePath : SATRIA_FILENAME;
  if (fsFileExists(path)) {
    printf("> %s already exists, nothing to do\n", path);
    return 0;
  }
  /* Nama lama tidak boleh tertimpa diam-diam: pengguna akan punya dua file
     konfigurasi. Minta rename dulu. */
  if (strcmp(path, SATRIA_FILENAME) == 0 && fsFileExists(PROJECT_FILENAME_LEGACY)) {
    fprintf(stderr, "satria: %s already exists — rename it to %s, then run init again\n",
            PROJECT_FILENAME_LEGACY, path);
    return 1;
  }

  FILE *fp = fopen(path, "w");
  if (!fp) {
    fprintf(stderr, "satria: cannot create %s\n", path);
    return 1;
  }

  /* Template minimal: proyek standar (src/ + include/ opsional) cukup
     `use project` — sisanya konvensi satria (sources=src, headers=include
     bila ada, binary = nama folder). Proyek non-standar bebas menambah
     field eksplisit; lihat docs/guide/buildfile.md. */
  fputs("use project\n", fp);
  fclose(fp);

  printf("> Created   : %s\n", path);
  return 0;
}

/* ==================== init -w (template workspace) ==================== */

int cmdInitWorkspace(const char *buildfilePath) {
  const char *path = buildfilePath && *buildfilePath ? buildfilePath : WORKSPACE_FILENAME;
  if (fsFileExists(path)) {
    printf("> %s already exists, nothing to do\n", path);
    return 0;
  }
  /* Nama lama tidak boleh tertimpa diam-diam oleh file baru: pengguna akan
     punya dua workspace file dan yang lama berhenti terbaca. Minta rename. */
  if (strcmp(path, SATRIA_FILENAME) == 0) { /* jalur default, bukan -f */
    static const char *legacy[] = {WORKSPACE_FILENAME_LEGACY_WS, WORKSPACE_FILENAME_LEGACY_OLD,
                                   WORKSPACE_FILENAME_LEGACY_OLDER};
    for (size_t i = 0; i < sizeof(legacy) / sizeof(legacy[0]); i++) {
      if (!fsFileExists(legacy[i])) continue;
      fprintf(stderr, "satria: %s already exists — rename it to %s, then run init again\n",
              legacy[i], path);
      return 1;
    }
  }

  FILE *fp = fopen(path, "w");
  if (!fp) {
    fprintf(stderr, "satria: cannot create %s\n", path);
    return 1;
  }

  /* Template minimal workspace: cukup daftar proyek. Konvensi per proyek
     sama dengan proyek standar (folder <nama>/ berisi src/). */
  fputs("use workspace\n"
        "\n"
        "# Proyek standar: folder <nama>/ berisi src/ (include/ opsional).\n"
        "projects = app\n",
        fp);
  fclose(fp);

  printf("> Created   : %s\n", path);
  return 0;
}

/* ==================== init -p (interaktif) ==================== */

/* Satu baris jawaban; false bila stdin berakhir (EOF -> pembatalan).
   Prompt lengkap (termasuk simbol `|`) disiapkan askPrompt. */
static bool askLine(const char *prompt, char *buf, size_t n) {
  printf("%s", prompt);
  fflush(stdout);
  if (!fgets(buf, (int)n, stdin)) return false;
  size_t l = strlen(buf);
  while (l > 0 && (buf[l - 1] == '\n' || buf[l - 1] == '\r'))
    buf[--l] = '\0';
  return true;
}

/* Nama proyek/folder: huruf, angka, '_' '-' (nama binary juga aman). */
static bool projectNameValid(const char *s) {
  size_t n = strlen(s);
  if (n == 0 || n > 63) return false;
  for (size_t i = 0; i < n; i++) {
    char c = s[i];
    bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
              c == '_' || c == '-';
    if (!ok) return false;
  }
  return true;
}

/* Nama acak satria-xxxxxx: /dev/urandom (POSIX) atau rand() (Windows/fallback). */
static void randomProjectName(char *out, size_t n) {
  unsigned char rnd[4] = {0};
  FILE *f = fopen("/dev/urandom", "rb");
  if (f) {
    if (fread(rnd, 1, sizeof(rnd), f) != sizeof(rnd)) rnd[0] = 0;
    fclose(f);
  } else {
    static bool seeded = false;
    if (!seeded) {
      srand((unsigned)time(NULL));
      seeded = true;
    }
    for (size_t i = 0; i < sizeof(rnd); i++)
      rnd[i] = (unsigned char)(rand() & 0xFF);
  }
  unsigned v = ((unsigned)rnd[0] << 24) | ((unsigned)rnd[1] << 16) | ((unsigned)rnd[2] << 8) |
               (unsigned)rnd[3];
  snprintf(out, n, "satria-%06x", v & 0xFFFFFFu);
}

/* Warna prompt hanya saat stdout terminal; NO_COLOR (standar no-color.org),
   SATRIA_NO_COLOR, dan TERM=dumb mematikan. Di pipe/CI otomatis polos. */
static bool termColorWanted(void) {
  if (!termIsTTY()) return false;
  const char *no = getenv("NO_COLOR");
  if (no && *no) return false;
  no = getenv("SATRIA_NO_COLOR");
  if (no && *no) return false;
  const char *term = getenv("TERM");
  if (term && strcmp(term, "dumb") == 0) return false;
  return true;
}

/* Warna warning compiler mengikuti STDERR (tempat diagnostik dicetak). Stdout
   bisa dialihkan tee laporan (report.blob) sehingga tidak lagi TTY di tengah
   build; stderr tetap terminal. Aturan env sama dengan termColorWanted. */
static bool stderrIsTTY(void) {
#ifdef _WIN32
  return _isatty(_fileno(stderr)) != 0;
#else
  return isatty(2) == 1;
#endif
}

bool diagColorWanted(void) {
  if (!stderrIsTTY()) return false;
  const char *no = getenv("NO_COLOR");
  if (no && *no) return false;
  no = getenv("SATRIA_NO_COLOR");
  if (no && *no) return false;
  const char *term = getenv("TERM");
  if (term && strcmp(term, "dumb") == 0) return false;
  return true;
}

/* Prompt dengan simbol `▌` berwarna cyan bila warna aktif; polos selainnya. */
static bool askPrompt(const char *text, char *buf, size_t n) {
  char prompt[768];
  if (termColorWanted())
    snprintf(prompt, sizeof(prompt), "\033[36m▌\033[0m %s", text);
  else
    snprintf(prompt, sizeof(prompt), "▌ %s", text);
  return askLine(prompt, buf, n);
}

/* Pisah list koma, trim tiap item, gabung ulang dengan ", "; false bila
   hasil melebihi kapasitas. Item kosong dilewati; kosong total => dst[0]. */
static bool normalizeList(char *dst, size_t n, const char *src) {
  size_t w = 0;
  bool any = false;
  dst[0] = '\0';
  char buf[512];
  copyStr(buf, sizeof(buf), src);
  for (char *save = buf;;) {
    char *comma = strchr(save, ',');
    if (comma) *comma = '\0';
    char *item = trim(save);
    if (*item) {
      size_t l = strlen(item);
      if (w + l + 3 >= n) return false;
      if (any) {
        dst[w++] = ',';
        dst[w++] = ' ';
      }
      memcpy(dst + w, item, l + 1);
      w += l;
      any = true;
    }
    if (!comma) break;
    save = comma + 1;
  }
  return true;
}

static void upperName(char *dst, size_t n, const char *src) {
  size_t i = 0;
  for (; src[i] && i + 1 < n; i++) {
    char c = src[i];
    if (c >= 'a' && c <= 'z') c = (char)(c - 32);
    if (c == '-') c = '_'; /* guard macro tidak boleh berisi '-' */
    dst[i] = c;
  }
  dst[i] = '\0';
}

static bool writeNew(const char *path, const char *content) {
  FILE *fp = fopen(path, "w");
  if (!fp) {
    fprintf(stderr, "satria: cannot create %s\n", path);
    return false;
  }
  fputs(content, fp);
  fclose(fp);
  printf("> Created   : %s\n", path);
  return true;
}

/* Gabung `dir` (boleh kosong untuk --here) dengan path relatif. */
static void initPath(char *out, size_t n, const char *dir, const char *rel) {
  if (dir && *dir)
    snprintf(out, n, "%s/%s", dir, rel);
  else
    copyStr(out, n, rel);
}

/* Build+run otomatis hanya untuk sesi interaktif sungguhan. Pipe/CI tetap
   mendapat scaffold tanpa efek build yang tak diminta. */
static bool initAutoRunTTY(void) {
#ifdef _WIN32
  return termIsTTY() && _isatty(_fileno(stdin)) != 0;
#else
  return termIsTTY() && isatty(0) == 1;
#endif
}

int cmdInteractiveInit(bool here, bool noRun, int jobs) {
  char line[512];
  char name[64];
  char stdv[64] = {0}, compv[192] = {0}, flagsv[512] = {0};
  bool wantInclude = false, wantWs = false, langCpp = false;

  printf("> satria init interaktif - enter memakai default\n\n");

  if (!askPrompt("Project name? [enter for random name] ", line, sizeof(line))) goto eof;
  copyStr(name, sizeof(name), trim(line));
  if (!name[0]) randomProjectName(name, sizeof(name));
  if (!projectNameValid(name)) {
    fprintf(stderr,
            "satria: nama proyek '%s' tidak valid - pakai huruf, angka, '_' atau '-' (maks 63)\n",
            name);
    return 2;
  }

  /* Bahasa: default c; cpp men-scaffold src/main.cpp. Konvensi default
     cpp (std c++17, linker C++) ada di configFinalize — proyek standar
     tak perlu menulis std/compiler eksplisit. */
  if (!askPrompt("language? [c, cpp] [enter = c] ", line, sizeof(line))) goto eof;
  {
    char *v = trim(line);
    langCpp = (v[0] | 32) == 'c' && (v[1] | 32) == 'p' && (v[2] | 32) == 'p' && v[3] == '\0';
  }

  /* Pertanyaan lanjutan: jawaban selain default ditulis eksplisit ke
     Buildfile; sisanya tetap mengandalkan konvensi (lihat configFinalize). */
  if (!askPrompt(langCpp ? "std? [enter = default c++17] " : "std? [enter = default gnu11] ", line,
                 sizeof(line)))
    goto eof;
  if (!normalizeList(stdv, sizeof(stdv), line)) {
    fprintf(stderr, "satria: nilai std terlalu panjang\n");
    return 2;
  }
  if (!askPrompt("compiler? [enter = auto-detect] ", line, sizeof(line))) goto eof;
  if (!normalizeList(compv, sizeof(compv), line)) {
    fprintf(stderr, "satria: nilai compiler terlalu panjang\n");
    return 2;
  }
  if (!askPrompt("flags? [enter = default] ", line, sizeof(line))) goto eof;
  if (!normalizeList(flagsv, sizeof(flagsv), line)) {
    fprintf(stderr, "satria: nilai flags terlalu panjang\n");
    return 2;
  }
  if (!askPrompt("Create include/? [y/N] ", line, sizeof(line))) goto eof;
  {
    char *v = trim(line);
    wantInclude = (v[0] == 'y' || v[0] == 'Y');
  }
  if (!askPrompt("Uses workspace? [y/N] ", line, sizeof(line))) goto eof;
  {
    char *v = trim(line);
    wantWs = (v[0] == 'y' || v[0] == 'Y');
  }

  /* --here hanya meratakan single-project. Workspace tetap butuh folder
     proyek di dalam root ini agar model WsBuildfile tetap valid. */
  bool flat = here && !wantWs;
  const char *projDir = flat ? "" : name;
  bool autoRun = !noRun && initAutoRunTTY();

  /* Daftar proyek workspace: proyek utama + anggota tambahan. */
  char names[16][64];
  int nn = 0;
  char depA[64] = {0}, depB[64] = {0};
  copyStr(names[nn++], sizeof(names[0]), name);
  if (wantWs) {
    if (!askPrompt("Workspace projects? [enter = app,tool] ", line, sizeof(line))) goto eof;
    char memlist[512];
    if (!normalizeList(memlist, sizeof(memlist), line)) {
      fprintf(stderr, "satria: daftar proyek terlalu panjang\n");
      return 2;
    }
    if (!memlist[0]) copyStr(memlist, sizeof(memlist), "app,tool");
    char buf[512];
    copyStr(buf, sizeof(buf), memlist);
    for (char *save = buf;;) {
      char *comma = strchr(save, ',');
      if (comma) *comma = '\0';
      char *item = trim(save);
      if (*item) {
        if (!projectNameValid(item)) {
          fprintf(stderr,
                  "satria: nama proyek '%s' tidak valid - pakai huruf, angka, '_' atau '-'\n",
                  item);
          return 2;
        }
        if (nn >= 16) {
          fprintf(stderr, "satria: init -p mendukung maksimal 16 proyek workspace\n");
          return 2;
        }
        if (strcmp(item, name) != 0) /* proyek utama sudah di daftar */
          copyStr(names[nn++], sizeof(names[0]), item);
      }
      if (!comma) break;
      save = comma + 1;
    }

    if (!askPrompt("depends_on? (format: <proyek> depends <proyek>) [enter = none] ", line,
                   sizeof(line)))
      goto eof;
    {
      char *v = trim(line);
      if (v[0]) {
        if (sscanf(v, "%63s depends %63s", depA, depB) != 2) {
          fprintf(stderr,
                  "satria: format depends_on '%s' tidak dipahami - contoh: tool depends app\n", v);
          return 2;
        }
        bool aOk = false, bOk = false;
        for (int i = 0; i < nn; i++) {
          if (strcmp(names[i], depA) == 0) aOk = true;
          if (strcmp(names[i], depB) == 0) bOk = true;
        }
        if (!aOk || !bOk) {
          fprintf(stderr,
                  "satria: depends_on '%s depends %s': proyek tidak ada di daftar - "
                  "tambahkan dulu di Workspace projects\n",
                  depA, depB);
          return 2;
        }
      }
    }
  }

  /* Pra-cek SEMUA target file sebelum menulis apa pun: satu konflik pun
     membatalkan scaffold - tidak ada yang ditimpa, tidak ada parsial. */
  {
    const char *srcName = langCpp ? "main.cpp" : "main.c";
    char srcRel[64], hdrRel[96];
    char p[SATRIA_MAX_PATH * 2];
    char conflictPath[SATRIA_MAX_PATH * 2] = "";
    snprintf(srcRel, sizeof(srcRel), "src/%s", srcName);
    initPath(p, sizeof(p), projDir, srcRel);
    if (fsFileExists(p)) copyStr(conflictPath, sizeof(conflictPath), p);
    if (!conflictPath[0] && wantInclude) {
      snprintf(hdrRel, sizeof(hdrRel), "include/%s.h", name);
      initPath(p, sizeof(p), projDir, hdrRel);
      if (fsFileExists(p)) copyStr(conflictPath, sizeof(conflictPath), p);
    }
    for (int i = 1; i < nn && !conflictPath[0]; i++) {
      snprintf(p, sizeof(p), "%s/src/%s", names[i], srcName);
      if (fsFileExists(p)) copyStr(conflictPath, sizeof(conflictPath), p);
    }
    if (!conflictPath[0]) {
      if (wantWs) {
        static const char *wsCand[] = {SATRIA_FILENAME, WORKSPACE_FILENAME_LEGACY_WS,
                                       WORKSPACE_FILENAME_LEGACY_OLD,
                                       WORKSPACE_FILENAME_LEGACY_OLDER};
        for (size_t wi = 0; wi < sizeof(wsCand) / sizeof(wsCand[0]); wi++) {
          if (fsFileExists(wsCand[wi])) {
            copyStr(conflictPath, sizeof(conflictPath), wsCand[wi]);
            break;
          }
        }
      } else {
        initPath(p, sizeof(p), flat ? "" : name, PROJECT_FILENAME);
        if (fsFileExists(p))
          copyStr(conflictPath, sizeof(conflictPath), p);
        else {
          initPath(p, sizeof(p), flat ? "" : name, PROJECT_FILENAME_LEGACY);
          if (fsFileExists(p)) copyStr(conflictPath, sizeof(conflictPath), p);
        }
      }
    }
    if (conflictPath[0]) {
      fprintf(stderr, "satria: %s sudah ada - init dihentikan (tidak ada yang ditimpa)\n",
              conflictPath);
      return 1;
    }
  }

  /* Bahasa cpp: std eksplisit ke Buildfile hasil scaffold — konvensi
     deteksi .cpp di configFinalize tetap melayani proyek manual. */
  if (langCpp && !stdv[0]) copyStr(stdv, sizeof(stdv), "c++17");

  /* Isi file: Buildfile hanya berisi tambahan non-default di atas
     `use project` (sisanya konvensi); main.c siap build & jalan. */
  char body[2048], tmp[640];
  body[0] = '\0';
  /* Scaffold mendeklarasikan bahasa yang dipilih user, jadi `use project cpp`
     tetap jalur C++ walau tree belum berisi .cpp; `use project` telanjang
     (C) berarti walk mengabaikan .cpp nyasar. */
  strcat(body, langCpp ? "use project cpp\n" : "use project\n");
  /* --here: folder kerja (cwd) belum tentu bernama sama dengan nama proyek;
     patok binaryName agar `bin/<nama>` yang dijalankan benar. */
  if (flat) {
    snprintf(tmp, sizeof(tmp), "\noutput.binaryName = %s\n", name);
    strcat(body, tmp);
  }
  if (stdv[0]) {
    snprintf(tmp, sizeof(tmp), "\nstd = %s\n", stdv);
    strcat(body, tmp);
  }
  if (compv[0]) {
    snprintf(tmp, sizeof(tmp), "\ncompiler = %s\n", compv);
    strcat(body, tmp);
  }
  if (flagsv[0]) {
    snprintf(tmp, sizeof(tmp), "\nflags = %s\n", flagsv);
    strcat(body, tmp);
  }

  char mainc[1024];
  if (langCpp) {
    if (wantInclude)
      snprintf(
          mainc, sizeof(mainc),
          "#include <iostream>\n\n#include \"%s.h\"\n\nvoid hello() {\n"
          "  std::cout << \"hello from %s\\n\";\n}\n\nint main() {\n  hello();\n  return 0;\n}\n",
          name, name);
    else
      snprintf(mainc, sizeof(mainc),
               "#include <iostream>\n\nint main() {\n  std::cout << \"hello from %s\\n\";\n"
               "  return 0;\n}\n",
               name);
  } else if (wantInclude)
    snprintf(mainc, sizeof(mainc),
             "#include <stdio.h>\n\n#include \"%s.h\"\n\nvoid hello(void) {\n"
             "  printf(\"hello from %s\\n\");\n}\n\nint main(void) {\n  hello();\n  return 0;\n}\n",
             name, name);
  else
    snprintf(mainc, sizeof(mainc),
             "#include <stdio.h>\n\nint main(void) {\n  printf(\"hello from %s\\n\");\n"
             "  return 0;\n}\n",
             name);

  char hdr[512];
  if (wantInclude) {
    char guard[80];
    upperName(guard, sizeof(guard), name);
    snprintf(hdr, sizeof(hdr), "#ifndef %s_H\n#define %s_H\n\n%s\n\n#endif\n", guard, guard,
             langCpp ? "void hello();" : "void hello(void);");
  }

  char ws[4096];
  if (wantWs) {
    ws[0] = '\0';
    strcat(ws, "use workspace\n\nprojects = ");
    for (int i = 0; i < nn; i++) {
      strcat(ws, names[i]);
      if (i + 1 < nn) strcat(ws, ", ");
    }
    strcat(ws, "\n");
    if (depA[0]) {
      snprintf(tmp, sizeof(tmp), "%s.depends_on = %s\n", depA, depB);
      strcat(ws, tmp);
    }
  }

  /* Ringkasan + konfirmasi SEBELUM file apa pun ditulis. */
  printf("\n> Summary\n");
  printf("  Project   : %s\n", name);
  printf("  Location  : %s\n", wantWs ? "." : (flat ? "." : name));
  printf("  Mode      : %s\n", wantWs ? "workspace" : "single project");
  if (stdv[0])
    printf("  Language  : %s (std %s)\n", langCpp ? "c++" : "c", stdv);
  else
    printf("  Language  : %s\n", langCpp ? "c++" : "c");
  if (compv[0]) printf("  Compiler  : %s\n", compv);
  if (flagsv[0]) printf("  Flags     : %s\n", flagsv);
  printf("  Include   : %s\n", wantInclude ? "yes" : "no");
  if (wantWs) {
    printf("  Projects  : ");
    for (int i = 0; i < nn; i++) printf("%s%s", i ? ", " : "", names[i]);
    printf("\n");
    if (depA[0]) printf("  Depends   : %s -> %s\n", depA, depB);
  }
  printf("  Auto      : %s\n",
         noRun ? "off (--no-run)" : (autoRun ? "build + run" : "off (non-interactive)"));
  if (!askPrompt("Create? [Y/n] ", line, sizeof(line))) goto eof;
  {
    char *v = trim(line);
    if (v[0] == 'n' || v[0] == 'N') {
      printf("> Cancelled : tidak ada file yang ditulis\n");
      return 0;
    }
  }

  /* Scaffold. */
  printf("\n");
  {
    char psrc[SATRIA_MAX_PATH * 2], pb[SATRIA_MAX_PATH * 2], phdr[SATRIA_MAX_PATH * 2];
    char srcRel[64], hdrRel[96];
    snprintf(srcRel, sizeof(srcRel), "src/%s", langCpp ? "main.cpp" : "main.c");
    snprintf(hdrRel, sizeof(hdrRel), "include/%s.h", name);
    if (projDir[0]) mkdirs(projDir);
    initPath(psrc, sizeof(psrc), projDir, "src");
    mkdirs(psrc);
    if (wantInclude) {
      initPath(phdr, sizeof(phdr), projDir, "include");
      mkdirs(phdr);
    }

    if (!wantWs) {
      initPath(pb, sizeof(pb), flat ? "" : name, PROJECT_FILENAME);
      if (!writeNew(pb, body)) return 1;
    }
    initPath(psrc, sizeof(psrc), projDir, srcRel);
    if (!writeNew(psrc, mainc)) return 1;
    if (wantInclude) {
      initPath(phdr, sizeof(phdr), projDir, hdrRel);
      if (!writeNew(phdr, hdr)) return 1;
    }

    /* Anggota workspace: folder <nama>/ + src/main.c (tanpa Buildfile —
       proyek workspace memakai Buildfile hasil sintesis satria). */
    for (int i = 1; i < nn; i++) {
      char msrc[SATRIA_MAX_PATH * 2], mdir[SATRIA_MAX_PATH * 2], mbody[512];
      mkdirs(names[i]);
      snprintf(mdir, sizeof(mdir), "%s/src", names[i]);
      mkdirs(mdir);
      snprintf(msrc, sizeof(msrc), "%s/src/%s", names[i], langCpp ? "main.cpp" : "main.c");
      snprintf(mbody, sizeof(mbody),
               langCpp
                   ? "#include <iostream>\n\nint main() {\n  std::cout << \"hello from %s\\n\";\n"
                     "  return 0;\n}\n"
                   : "#include <stdio.h>\n\nint main(void) {\n  printf(\"hello from %s\\n\");\n"
                     "  return 0;\n}\n",
               names[i]);
      if (!writeNew(msrc, mbody)) return 1;
    }

    if (wantWs) {
      if (!writeNew(WORKSPACE_FILENAME, ws)) return 1;
    }
  }

  if (!autoRun) {
    if (wantWs)
      printf("\n> Next      : satria -w\n");
    else if (flat)
      printf("\n> Next      : satria\n");
    else
      printf("\n> Next      : cd %s && satria\n", name);
    return 0;
  }

  /* Auto build+run. Scaffold sudah selesai; kegagalan build/run dilaporkan
     dengan perintah retry dan menjadi exit code command ini. */
  int brc = 0;
  bool runFailed = false;
  char bin[SATRIA_MAX_PATH];
  if (wantWs) {
    printf("\n> Build     : workspace\n");
    fflush(stdout);
    brc = workspaceRun("build", jobs, NULL, NULL, false);
    if (brc == 0) {
      const char *runName = names[0];
      if (nn > 1) {
        printf("> Run       : pilih proyek [enter = %s", names[0]);
        for (int i = 1; i < nn; i++) printf(", %d = %s", i + 1, names[i]);
        printf(", n = skip] ");
        fflush(stdout);
        if (!fgets(line, sizeof(line), stdin))
          runName = NULL;
        else {
          char *v = trim(line);
          if (v[0] == 'n' || v[0] == 'N')
            runName = NULL;
          else if (v[0]) {
            int pick = atoi(v);
            if (pick >= 1 && pick <= nn)
              runName = names[pick - 1];
            else
              printf("> Run       : pilihan '%s' tidak dikenal, pakai %s\n", v, names[0]);
          }
        }
      }
      if (runName) {
#ifdef _WIN32
        snprintf(bin, sizeof(bin), "bin\\%s.exe", runName);
#else
        snprintf(bin, sizeof(bin), "bin/%s", runName);
#endif
        printf("> Run       : %s\n", bin);
        fflush(stdout);
        if (!procRun(bin)) {
          fprintf(stderr, "satria: run %s gagal (exit != 0)\n", bin);
          runFailed = true;
          brc = 1;
        }
      }
    }
  } else {
    char cwd[SATRIA_MAX_PATH];
    bool haveCwd = fsGetCwd(cwd, sizeof(cwd));
    bool entered = true;
    if (!flat) {
      if (!fsSetCwd(name)) {
        fprintf(stderr, "satria: cannot enter '%s'\n", name);
        entered = false;
        brc = 1;
      }
    }
    if (entered) {
      printf("\n> Build     : project\n");
      fflush(stdout);
      brc = cmdBuild(jobs, PROJECT_FILENAME);
      if (brc == 0) {
#ifdef _WIN32
        snprintf(bin, sizeof(bin), "bin\\%s.exe", name);
#else
        snprintf(bin, sizeof(bin), "bin/%s", name);
#endif
        printf("> Run       : %s\n", bin);
        fflush(stdout);
        if (!procRun(bin)) {
          fprintf(stderr, "satria: run %s gagal (exit != 0)\n", bin);
          runFailed = true;
          brc = 1;
        }
      }
    }
    if (haveCwd) fsSetCwd(cwd);
  }

  if (brc != 0) {
    if (runFailed) {
      if (wantWs || flat)
        printf("> Retry run : %s\n", bin);
      else
        printf("> Retry run : cd %s && %s\n", name, bin);
    } else if (wantWs) {
      printf("> Retry     : satria -w\n");
    } else if (flat) {
      printf("> Retry     : satria\n");
    } else {
      printf("> Retry     : cd %s && satria\n", name);
    }
  }
  return brc;

eof:
  fprintf(stderr, "\nsatria: init dibatalkan (EOF)\n");
  return 1;
}

