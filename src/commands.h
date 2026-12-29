#ifndef SATRIA_V0_1_0_COMMANDS_H
#define SATRIA_V0_1_0_COMMANDS_H

#include <stdbool.h>

void showHelp(void);

/*
 * buildfilePath: file konfigurasi yang dipakai (default "Satriafile";
 * dirujuk `satria -f <file>`; NULL diterima dan diperlakukan sebagai
 * "Satriafile"). cmdInit menolak menulis jika file itu sudah ada.
 */
int cmdInit(const char *buildfilePath);

/*
 * `satria init -w` — tulis template workspace (default "Satriafile";
 * bila -f diberikan, path itulah yang dipakai). Menolak menulis jika
 * file sudah ada, sama seperti cmdInit.
 */
int cmdInitWorkspace(const char *buildfilePath);

/*
 * `satria init -p` — scaffold interaktif (implementasi di commands.c):
 *   | Project name? [Enter for random name]
 *   | language? [c, cpp] [Enter = c; cpp => src/main.cpp + std = c++17]
 *   | std? / compiler? / flags? [Enter = default konvensi]
 *   | Create include/? [y/N]
 *   | Uses workspace? [y/N]
 *     | Workspace projects? [Enter = app,tool]
 *     | depends_on? (format: <proyek> depends <proyek>) [Enter = none]
 *
 * Simbol `|` pada prompt berwarna cyan bila stdout terminal; otomatis
 * polos di pipe/CI atau saat NO_COLOR/SATRIA_NO_COLOR/TERM=dumb.
 * Nama menjadi folder scaffold <nama>/: single-project berisi Satriafile +
 * src/ (+ include/ bila diminta); proyek workspace tidak punya Satriafile
 * sendiri (satria mensintesisnya dari Satriafile workspace).
 * here = true menaruh single-project langsung di direktori kerja (tanpa
 * folder <nama>/); workspace tetap memakai folder proyek di dalam root ini.
 * noRun = true melewati build+run otomatis setelah scaffold. Tanpa noRun,
 * build+run hanya otomatis bila stdin dan stdout terminal.
 * Jawaban non-default ditulis eksplisit ke Satriafile; sisanya konvensi.
 * Pra-cek overwrite: satu saja file target sudah ada => init dibatalkan
 * tanpa menimpa apa pun. Ringkasan + konfirmasi ditanyakan sebelum menulis.
 * EOF di stdin => dibatalkan.
 */
int cmdInteractiveInit(bool here, bool noRun, int jobs);

/* jobs <= 0 berarti serial (1); >= 2 memicu kompilasi paralel -jN. */
int cmdBuild(int jobs, const char *buildfilePath);

/*
 * cmdBuildEx — build dengan mode fase:
 *   libOnly = false : build penuh (compile + link binary + library).
 *   libOnly = true  : fase library workspace — compile + buildEmbedded +
 *                     kemas lib<name>.a/.so TANPA link binary. Binary proyek
 *                     yang saling memakai library lintas-proyek (mis. rupa
 *                     <-> ruka di workspace) baru bisa link setelah SEMUA
 *                     proyek menyelesaikan fase library, jadi fase ini
 *                     juga tidak menyertakan library ber-path proyek lain
 *                     pada link .so dan tidak merekam fast state (state
 *                     menyangkut target binary — milik fase normal).
 */
int cmdBuildEx(int jobs, const char *buildfilePath, bool libOnly);
int cmdClean(const char *buildfilePath);

/*
 * Target `clean --skip=` (bitmask): bagian yang DIPERTAHANKAN saat clean.
 * Tanpa --skip perilaku clean tidak berubah (mask 0).
 */
enum {
  CLEAN_SKIP_BUILD = 1u << 0,   /* folder build/ (outBuildDir) */
  CLEAN_SKIP_BIN = 1u << 1,     /* folder bin/ (outBinaryDir) */
  CLEAN_SKIP_LIB = 1u << 2,     /* folder lib/ (outLibDir) */
  CLEAN_SKIP_MODULES = 1u << 3, /* folder modules/ (arsip embed) */
  CLEAN_SKIP_COMPDB = 1u << 4,  /* compile_commands.json */
  CLEAN_SKIP_SATRIA = 1u << 5,  /* .satria/ (cache, state, staging pack) */
};

/*
 * Parse daftar dipisah koma (mis. "build,.satria") menjadi mask.
 * false = ada nama tak dikenal; *bad menunjuk token itu di `spec`.
 * Spasi di sekitar token diabaikan; daftar kosong valid (mask 0).
 */
bool cleanSkipParse(const char *spec, unsigned *outMask, const char **bad);

/* Nama target yang sah, untuk pesan galat. */
const char *cleanSkipNames(void);

/* Bersihkan dengan mask skip; cmdClean = cmdCleanEx(path, 0). */
int cmdCleanEx(const char *buildfilePath, unsigned skipMask);

/* Mask aktif untuk jalur workspace (wsCleanRootOutputs/cmdsCleanRunEx). */
void cmdCleanSkipSet(unsigned skipMask);
unsigned cmdCleanSkipGet(void);

/*
 * `satria backup [--out <file>] [-s <path>...] [<file>]` — arsip tar.gz
 * proyek (sumber + Buildfile), mengecualikan artefak build dan `.satria`.
 * `satria restore <file> [--force]` — pulihkan arsip; menolak menimpa
 * berkas yang berbeda tanpa --force. Keduanya bekerja pada direktori kerja.
 */
int cmdBackup(int argc, const char *const *argv);
int cmdRestore(int argc, const char *const *argv);

/*
 * Verdict byte-object antar fase workspace (library pass -> binary pass):
 * true bila object proyek yang ditulis ulang BERUBAH byte-nya, false bila
 * identik (edit komentar dsb — pass binary tidak boleh relink hanya karena
 * mtime). Tabel in-memory per proses; jalur fork fase library
 * (src/workspace/ws_batch.c) menstaging verdict lewat file agar tetap
 * sampai ke pass binary di induk. project = nama proyek workspace (NULL /
 * mode single-project = abaikan).
 */
bool cmdsWsPhaseVerdictGet(const char *project, bool *changed);
void cmdsWsPhaseVerdictSet(const char *project, bool changed);

/* "Ada kompilasi" per proyek (audit todos/4_11_2026_optimizer.md item 1):
   save-walk memakainya untuk memutuskan memo stat gerbang no-op masih valid
   untuk .o/.d (proyek tanpa kompilasi) atau harus di-stat segar. Semantik
   OR antar fase (set false tidak menurunkan true); absent = tak tercatat. */
bool cmdsWsPhaseCompiledGet(const char *project, bool *compiled);
void cmdsWsPhaseCompiledSet(const char *project, bool compiled);

/*
 * cmdCompdbGenerate — `satria -g compdb`: hasilkan/
 * refresh compile_commands.json TANPA membangun apa pun. Jalur query-only:
 * loadConfig -> gather source -> fingerprint compdb -> cache hit / restore
 * blob / render. Tidak ada decide, kompilasi, link, fast-state — aman
 * dipanggil kapan pun (mis. sebelum build pertama, untuk editor/clangd).
 */
int cmdCompdbGenerate(const char *buildfilePath);

#endif /* SATRIA_V0_1_0_COMMANDS_H */
