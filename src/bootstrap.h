#pragma once

#include <stdbool.h>
#include <stddef.h>

/*
 * design/bootstrap.md — Bootstrap & Dispatching CLI satria.
 *
 * Alur: bootstrapParse (murni argv) -> bootstrapApply (mutasi env) ->
 *       satriaRun (dispatcher switch murni) -> bootstrapCleanup.
 *
 * Kepemilikan memori: kecuali bidang yang diberi catatan "malloc" di bawah,
 * semua const char* menunjuk argv caller atau buffer statis di bootstrap.c
 * dan tidak perlu dibebaskan.
 */

typedef enum {
  CMD_NONE = 0,
  CMD_INIT,
  CMD_BUILD,
  CMD_CLEAN,
  CMD_HELP,
  CMD_VERSION,
  CMD_RELEASE,
  CMD_PROFILE,
  CMD_TRACE,
  CMD_LOG,
  CMD_WATCH, /* pantau build background (design/background.md §3) */
  CMD_INTERACTIVE_INIT,
  CMD_TEST,
  CMD_ADHOC,   /* design/compile.md: compile/link ad-hoc (-o/-b/-F), tanpa state */
  CMD_BENCH,   /* `satria bench ...`: benchmark workspace (design/bench_c.md) */
  CMD_BACKUP,  /* `satria backup`: arsip tar.gz proyek (todos/30_11_2026.md) */
  CMD_RESTORE, /* `satria restore`: pulihkan arsip backup */
} Command;

typedef struct {
  bool cold;      // True jika ini adalah cold build (tidak ada state sebelumnya)
  bool noop;      // True jika tidak ada yang perlu di-build (fingerprint cocok)
  bool dirty;     // True jika ada perubahan pada Buildfile atau source
  bool has_state; // True jika ada state sebelumnya — gerbang .satria/startup.state
                  // (single) atau cache fingerprint workspace (lihat bootstrap.c)

  // Pointer ke memory-mapped state (jika mmap diaktifkan)
  void *state_map;
  size_t state_size;
} BootstrapStatus;

typedef struct {
  // Perintah utama
  Command cmd;

  // Opsi Global
  const char *buildfile; // Default: "Satriafile" (atau nama lama via discovery)
  bool have_f;           // -f diberikan eksplisit (cmdInitWorkspace pakai ini)
  const char *cmd_token; // token command asli (untuk pesan error); NULL bila build polos
  const char *help_topic; // satria help <topic>: nama section di src/cmd.txt
  int jobs;              // Default: cpuCount()

  // Flags
  bool want_workspace;  // -w
  bool interactive;     // init -p
  bool init_here;       // init -p --here: scaffold di direktori kerja
  bool init_no_run;     // init -p --no-run: tanpa build+run otomatis
  bool generate_compdb; // -g compdb
  bool watch_full;      // `satria watch --full`: stream background.log
  bool dev;             // `--dev`: abaikan release.* (WsBuildfile) / pack.* (Buildfile)
  unsigned clean_skip;  // `clean --skip=build,.satria`: mask CLEAN_SKIP_*

  // Workspace specific
  const char *ws_only;      // -w <nama>
  bool ws_with_cdeps;       // `--with-cdeps` (hanya -w): closure selektif ikut
                            // menarik provider cdeps (opt-in; default tidak berubah)
  const char **ws_sel_argv; // [malloc] token `-- key=value ...`, NULL-terminasi

  // Profile specific
  int profile_argc;
  const char **profile_argv;

  // Trace specific (satria trace [opsi] -- <args satria>)
  int trace_argc;
  const char **trace_argv;

  // Test specific (satria test <args unit.sh> — delegasi penuh ke
  // scripts/unit.sh, tanpa porting; argv milik caller, tanpa strdup)
  int test_argc;
  const char **test_argv;

  /* Bench specific (`satria bench ...` — sisa argumen diteruskan utuh) */
  int bench_argc;
  const char **bench_argv;

  /* Backup/restore: sisa argumen diteruskan utuh ke command masing-masing */
  int backup_argc;
  const char **backup_argv;
  int restore_argc;
  const char **restore_argv;

  // Konversi Ninja/Make (-xf / -xcf)
  const char *conv_file;
  bool conv_keep;       // true jika -xcf, false jika -xf
  bool conv_make;       // true bila argumen "make" (cari Makefile/makefile/GNUmakefile)
  const char *conv_abs; // path absolut conv_file (buffer statis apply)
  bool conv_canceled;   // -xcf dabatalkan overwrite oleh pengguna

  // Mode ad-hoc (design/compile.md): source di argv + tujuan output.
  const char **sources;     // [malloc] token sumber (.c/.cpp/...), NULL-terminasi
  int source_count;         // jumlah token sumber
  const char *objOut;       // -o : path .o penuh (1 sumber) / direktori objek (multi)
  const char *binOut;       // -b : path binary (wajib bersama -o)
  const char *fconfig;      // -F : file konfigurasi ringan ad-hoc

  // Status Evaluasi (Diisi pada Fase Apply)
  BootstrapStatus status;
} Bootstrap;

/* Fase 1 — murni parsing argv. Tidak ada chdir/fopen/mmap.
   Return 0 sukses; 1/2 = rc keluar (pesan sudah ke stderr). */
int bootstrapParse(int argc, const char *argv[], Bootstrap *bs);

/* Fase 2 — mutasi environment: chdir -f, konversi -xf/-xcf, evaluasi state.
   Return 0 lanjut ke dispatch; selain itu rc keluar. */
int bootstrapApply(Bootstrap *bs);

/* Gabungkan token `-- key=value ...` menjadi string koma-join ("a,b").
   [malloc — dibebaskan bootstrapCleanup]. NULL bila tidak ada / gagal
   (pesan ke stderr). */
char *bootstrapJoinSelector(const Bootstrap *bs);

/* Bebaskan alokasi milik Bootstrap. Wajib dipanggil sebelum main() keluar
   bila parse sukses. */
void bootstrapCleanup(Bootstrap *bs);
