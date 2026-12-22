#ifndef SATRIA_V0_1_0_UTIL_H
#define SATRIA_V0_1_0_UTIL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>

/* ==================== Batas ukuran umum ==================== */

/* Kapasitas buffer path milik satria: 1024 byte di semua platform.
   JANGAN memakai MAX_PATH: di Windows nama itu milik windows.h (260) dan
   mendefinisikannya lebih dulu memicu C4005 'macro redefinition' pada tiap
   modul yang meng-include windows.h setelah header ini. */
#ifndef SATRIA_MAX_PATH
#define SATRIA_MAX_PATH 1024
#endif

/* Daftar string dinamis sederhana (dipakai untuk sources, flags, dst). */
typedef struct {
  char **items;
  int count;
  int capacity;
} List;

bool listAdd(List *l, const char *s);
void listFree(List *l);
/* Pesan kapasitas SEKALI di awal agar listAdd tidak realloc bolak-balik
   saat jumlah item sudah diketahui kira-kira (mis. 1024 source). Gagal
   alokasi dibiarkan diam-diam: listAdd tetap tumbuh doubling seperti biasa. */
void listReserve(List *l, int want);
/* Urutkan isi List leksikografis (strcmp). TIDAK dipanggil walkDir lagi —
   sortir sekali pada data lengkap di pemanggil lebih murah daripada qsort
   per level rekursi. Wajib dipanggil pemakai walkDir yang urutannya
   menentukan output (daftar link, listfile tar, staging pack) agar hasil
   tidak bergantung urutan readdir filesystem. */
void listSort(List *l);
void copyStr(char *dst, size_t n, const char *src);

char *trim(char *s);
bool parseBool(const char *s, bool *out);

/* popen(cmd, "r")/pclose portabel — MSVC tidak punya keduanya (POSIX);
   di Windows diimplementasikan via _popen/_pclose (cmd.exe). */
FILE *popenRB(const char *cmd);

/* Flag tar deterministik untuk GNU tar (urutan, mtime, owner tetap), supaya arsip
   identik antar mesin dan antar run. Kosong bila tar bukan GNU (bsdtar tidak
   punya opsi ini). Dideteksi sekali per proses. Hasil diakhiri spasi. */
const char *tarDetFlags(void);
/* mtime untuk header ar/deb: SOURCE_DATE_EPOCH bila di-set, selain itu 0. */
long long reproEpoch(void);
void pcloseRB(FILE *fp);

/* ==================== Filesystem ==================== */

void mkdirs(const char *path);
void mkparent(const char *path);
/* Rekursif kumpulkan path di bawah `dir` berakhiran `ext` (ext == "": semua
   file; ext == "/": hanya direktori). Hasil TIDAK DIURUTKAN — sortir sekali
   pada data lengkap di pemanggil lebih murah daripada qsort per level.
   Pemanggil yang urutannya menentukan output (link, listfile tar, staging
   pack) memanggil listSort(out) SETELAH walkDir selesai. */
void walkDir(const char *dir, const char *ext, List *out);
/* Sama dengan walkDir; di mode workspace hasilnya di-cache (.satria/sources.cache).
   Implementasi di cmds/cmds_wsstate.c. */
void stateWalkDirCached(const char *dir, const char *ext, List *out);
/* Muat .satria/sources.cache sekali di awal (no-op bila mode tanpa cache atau
   sudah dimuat). Dipakai pemanggil yang men-trace walk agar biaya muat tidak
   dibebankan ke direktori pertama. */
void stateSourcesCacheLoad(void);
bool newerThan(const char *a, const char *b);
bool safeRelative(const char *path);
/* Expand placeholder `{user}` di path. `/home/{user}` menjadi direktori home
   pengguna ($HOME di POSIX, %USERPROFILE% di Windows); `{user}` lain menjadi
   nama pengguna. false bila placeholder butuh home/user yang tidak tersedia. */
bool expandUserPath(const char *in, char *out, size_t n);

/* ==================== Proses & waktu ==================== */

bool runCmd(const char *cmd);
double nowSeconds(void);

/* ==================== Laporan build (design/build_report.md) ==================== */

/* Prefix baris laporan build: selalu "*" (sama untuk single dan workspace).
   Tidak lagi bergantung pada locale atau codepage konsol. */
const char *repPrefix(void);

#endif /* SATRIA_V0_1_0_UTIL_H */
