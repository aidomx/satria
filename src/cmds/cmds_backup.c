/*
 * cmds_backup — `satria backup` / `satria restore` (todos/30_11_2026.md).
 *
 * Backup mem-porting scripts/backup.sh: arsip tar.gz proyek dengan
 * pengecualian artefak build (`bin/`, `build/`, `lib/`, `modules/`,
 * `dist/`, `compile_commands.json`, `.satria`, `.cache`), termasuk artefak
 * yang sama di dalam folder tes. `-s/--selective` membatasi ke path tertentu;
 * nama arsip boleh posisional (kompatibel dengan skrip lama) atau `--out`.
 *
 * Restore memverifikasi checksum `<arsip>.sha256` (bila ada), menolak entri
 * absolut / `..` / non-reguler, lalu mengekstrak ke staging di `.satria`.
 * Berkas yang isinya berbeda di tujuan tidak ditimpa tanpa `--force`; seluruh
 * pohon tidak tersentuh bila pemeriksaan gagal.
 *
 * Kode & komentar berbahasa Inggris; pesan CLI mengikuti gaya command lain.
 */
#include "../commands.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../pack/pack.h"
#include "../portability.h"
#include "../util.h"

#define BACKUP_DEFAULT_ARCHIVE "satria.backup.tar.gz"
#define BACKUP_STAGE ".satria/restore.tmp"

/* Folder/file yang tidak ikut backup — padanan daftar di scripts/backup.sh. */
static const char *const kExcludes[] = {
    "./bin",
    "./build",
    "./dist",
    "./lib",
    "./modules",
    "./.cache",
    "./.satria",
    "./compile_commands.json",
    "./tests/*/bin",
    "./tests/*/build",
    "./tests/*/dist",
    "./tests/*/lib",
    "./tests/*/modules",
    "./tests/*/.cache",
    "./tests/*/.satria",
    "./tests/*/compile_commands.json",
    "*.tar.gz",
    "*.tar",
    /* keluaran runner tes (bukan data proyek) */
    "./.out.*.txt",
};

static bool copyFileBytes(const char *from, const char *to) {
  FILE *in = fopen(from, "rb");
  if (!in) return false;
  FILE *out = fopen(to, "wb");
  if (!out) {
    fclose(in);
    return false;
  }
  char buf[65536];
  size_t got;
  bool ok = true;
  while ((got = fread(buf, 1, sizeof(buf), in)) > 0)
    if (fwrite(buf, 1, got, out) != got) {
      ok = false;
      break;
    }
  if (ferror(in)) ok = false;
  if (fclose(out) != 0) ok = false;
  fclose(in);
  return ok;
}

static bool sameContent(const char *a, const char *b) {
  if (fsFileSize(a) != fsFileSize(b)) return false;
  FILE *fa = fopen(a, "rb");
  FILE *fb = fopen(b, "rb");
  if (!fa || !fb) {
    if (fa) fclose(fa);
    if (fb) fclose(fb);
    return false;
  }
  char ba[16384], bb[16384];
  bool same = true;
  while (same) {
    size_t na = fread(ba, 1, sizeof(ba), fa);
    size_t nb = fread(bb, 1, sizeof(bb), fb);
    if (na != nb || (na && memcmp(ba, bb, na) != 0)) same = false;
    if (na == 0) break;
  }
  fclose(fa);
  fclose(fb);
  return same;
}

/* Path anggota arsip aman: relatif, tanpa komponen "..", tanpa drive letter. */
static bool safeMember(const char *name) {
  if (!name || !*name) return false;
  if (name[0] == '/' || name[0] == '\\') return false;
  if (isalpha((unsigned char)name[0]) && name[1] == ':') return false;
  const char *p = name;
  while (*p) {
    while (*p == '/' || *p == '\\')
      p++;
    const char *start = p;
    while (*p && *p != '/' && *p != '\\')
      p++;
    size_t n = (size_t)(p - start);
    if (n == 2 && start[0] == '.' && start[1] == '.') return false;
  }
  return true;
}

/* ==================== backup ==================== */

int cmdBackup(int argc, const char *const *argv) {
  const char *out = BACKUP_DEFAULT_ARCHIVE;
  List sel = {0};

  for (int i = 0; i < argc; i++) {
    const char *a = argv[i];
    if (strcmp(a, "--out") == 0 || strcmp(a, "-o") == 0) {
      if (i + 1 >= argc || !argv[i + 1][0]) {
        fprintf(stderr, "satria: backup: %s requires a file\n", a);
        listFree(&sel);
        return 2;
      }
      out = argv[++i];
    } else if (strncmp(a, "--out=", 6) == 0) {
      out = a + 6;
      if (!out[0]) {
        fprintf(stderr, "satria: backup: --out requires a file\n");
        listFree(&sel);
        return 2;
      }
    } else if (strcmp(a, "-s") == 0 || strcmp(a, "--selective") == 0) {
      while (i + 1 < argc && argv[i + 1][0] != '-') {
        if (!listAdd(&sel, argv[++i])) {
          listFree(&sel);
          return 1;
        }
      }
      if (sel.count == 0) {
        fprintf(stderr, "satria: backup: %s requires at least one path\n", a);
        return 2;
      }
    } else if (a[0] == '-') {
      fprintf(stderr, "satria: backup: unknown option '%s'\n", a);
      listFree(&sel);
      return 2;
    } else {
      out = a; /* nama arsip posisional, seperti scripts/backup.sh */
    }
  }

  for (int i = 0; i < sel.count; i++) {
    if (!fsFileExists(sel.items[i]) && !fsDirExists(sel.items[i])) {
      fprintf(stderr, "satria: backup: '%s' not found\n", sel.items[i]);
      listFree(&sel);
      return 1;
    }
  }

  /* Bangun command tar. Output ditulis langsung (bukan staging) supaya
     arsip besar tidak butuh ruang ganda; output di dalam proyek dikecualikan
     eksplisit agar tar tidak membaca arsip yang sedang ditulis. */
  char outExcl[SATRIA_MAX_PATH + 8];
  bool haveOutExcl = out[0] != '/' && strncmp(out, "..", 2) != 0 && out[0] != '.';
  if (haveOutExcl) snprintf(outExcl, sizeof(outExcl), "./%s", out);

  size_t need = 64 + strlen(out);
  for (size_t i = 0; i < sizeof(kExcludes) / sizeof(kExcludes[0]); i++)
    need += strlen(kExcludes[i]) + 12;
  for (int i = 0; i < sel.count; i++)
    need += strlen(sel.items[i]) + 1;
  if (haveOutExcl) need += strlen(outExcl) + 12;

  char *cmd = malloc(need);
  if (!cmd) {
    fprintf(stderr, "satria: backup: out of memory\n");
    listFree(&sel);
    return 1;
  }
  snprintf(cmd, need, "tar -C .");
  for (size_t i = 0; i < sizeof(kExcludes) / sizeof(kExcludes[0]); i++) {
    strcat(cmd, " --exclude=");
    strcat(cmd, kExcludes[i]);
  }
  if (haveOutExcl) {
    strcat(cmd, " --exclude=");
    strcat(cmd, outExcl);
  }
  strcat(cmd, " -czhf ");
  strcat(cmd, out);
  strcat(cmd, " ");
  if (sel.count == 0) {
    strcat(cmd, ".");
  } else {
    for (int i = 0; i < sel.count; i++) {
      if (i) strcat(cmd, " ");
      strcat(cmd, sel.items[i]);
    }
  }

  mkparent(out);
  if (!runCmd(cmd)) {
    fprintf(stderr, "satria: backup: tar failed for %s\n", out);
    free(cmd);
    listFree(&sel);
    return 1;
  }
  free(cmd);

  long long size = fsFileSize(out);
  printf("> Backup     : %s (%lld bytes)\n", out, size);
  if (packWriteSha256(out))
    printf("> Checksum   : %s.sha256\n", out);
  else
    fprintf(stderr, "satria: backup: gagal menulis checksum %s.sha256\n", out);
  listFree(&sel);
  return 0;
}

/* ==================== restore ==================== */

/* Baca file baris demi baris; true bila callback selalu true. */
typedef bool (*LineFn)(const char *line, void *ctx);

static bool forEachLine(const char *path, LineFn fn, void *ctx) {
  FILE *fp = fopen(path, "rb");
  if (!fp) return false;
  char buf[8192];
  bool ok = true;
  while (fgets(buf, sizeof(buf), fp)) {
    size_t n = strlen(buf);
    while (n && (buf[n - 1] == '\n' || buf[n - 1] == '\r'))
      buf[--n] = '\0';
    if (!fn(buf, ctx)) {
      ok = false;
      break;
    }
  }
  fclose(fp);
  return ok;
}

typedef struct {
  bool ok;
  const char *bad;
} ListCheck;

static bool checkName(const char *line, void *ctx) {
  ListCheck *lc = ctx;
  if (!safeMember(line)) {
    lc->ok = false;
    lc->bad = line;
    return false;
  }
  return true;
}

static bool checkType(const char *line, void *ctx) {
  ListCheck *lc = ctx;
  if (!line[0]) return true;
  if (line[0] != '-' && line[0] != 'd') {
    lc->ok = false;
    lc->bad = line;
    return false;
  }
  return true;
}

/* false bila checksum tidak cocok / tidak bisa dibaca. */
static bool verifyChecksum(const char *archive) {
  char sumPath[SATRIA_MAX_PATH * 2 + 8];
  snprintf(sumPath, sizeof(sumPath), "%s.sha256", archive);
  if (!fsFileExists(sumPath)) {
    printf("> Checksum   : skipped (no %s.sha256)\n", archive);
    return true;
  }
  FILE *fp = fopen(sumPath, "rb");
  if (!fp) return false;
  char expected[128] = "";
  bool have = fscanf(fp, "%127s", expected) == 1;
  fclose(fp);
  if (!have || strlen(expected) != 64) {
    fprintf(stderr, "satria: restore: checksum file tidak valid: %s\n", sumPath);
    return false;
  }
  char actual[65];
  if (!packSha256Hex(archive, actual)) {
    fprintf(stderr, "satria: restore: tidak bisa membaca %s\n", archive);
    return false;
  }
  for (int i = 0; i < 64; i++)
    if (tolower((unsigned char)expected[i]) != actual[i]) {
      fprintf(stderr, "satria: restore: checksum mismatch untuk %s\n", archive);
      return false;
    }
  printf("> Checksum   : ok\n");
  return true;
}

int cmdRestore(int argc, const char *const *argv) {
  const char *archive = NULL;
  bool force = false;
  for (int i = 0; i < argc; i++) {
    const char *a = argv[i];
    if (strcmp(a, "--force") == 0 || strcmp(a, "-f") == 0)
      force = true;
    else if (a[0] == '-') {
      fprintf(stderr, "satria: restore: unknown option '%s'\n", a);
      return 2;
    } else if (!archive)
      archive = a;
    else {
      fprintf(stderr, "satria: restore: unexpected argument '%s'\n", a);
      return 2;
    }
  }
  if (!archive) {
    fprintf(stderr, "satria: restore: butuh file arsip (satria restore <file>)\n");
    return 2;
  }
  if (!fsFileExists(archive)) {
    fprintf(stderr, "satria: restore: arsip tidak ditemukan: %s\n", archive);
    return 1;
  }
  if (!verifyChecksum(archive)) return 1;

  /* Daftar nama (validasi path) dan tipe (tolak symlink/device) dipisah:
     format verbose tar berbeda antar implementasi, jadi hanya kolom pertama
     (tipe) yang dibaca dari sana. */
  mkdirs(".satria");
  const char *namesList = ".satria/restore.names";
  const char *typesList = ".satria/restore.types";
  char cmd[SATRIA_MAX_PATH * 3];
  snprintf(cmd, sizeof(cmd), "tar -tf %s > %s 2>&1", archive, namesList);
  if (!runCmd(cmd)) {
    fprintf(stderr, "satria: restore: arsip tidak bisa dibaca: %s\n", archive);
    fsRemoveFile(namesList);
    return 1;
  }
  snprintf(cmd, sizeof(cmd), "tar -tvf %s > %s 2>&1", archive, typesList);
  if (!runCmd(cmd)) {
    fprintf(stderr, "satria: restore: arsip tidak bisa dibaca: %s\n", archive);
    fsRemoveFile(namesList);
    fsRemoveFile(typesList);
    return 1;
  }

  ListCheck lc = {true, NULL};
  if (!forEachLine(namesList, checkName, &lc) || !lc.ok) {
    fprintf(stderr, "satria: restore: entri arsip tidak aman: %s\n",
            lc.bad ? lc.bad : "(tidak terbaca)");
    fsRemoveFile(namesList);
    fsRemoveFile(typesList);
    return 1;
  }
  lc.ok = true;
  if (!forEachLine(typesList, checkType, &lc) || !lc.ok) {
    fprintf(stderr, "satria: restore: arsip memuat entri non-reguler (symlink/device)\n");
    fsRemoveFile(namesList);
    fsRemoveFile(typesList);
    return 1;
  }
  fsRemoveFile(namesList);
  fsRemoveFile(typesList);

  /* Ekstrak ke staging: pohon kerja tidak tersentuh sampai validasi selesai. */
  fsRemoveTree(BACKUP_STAGE);
  mkdirs(BACKUP_STAGE);
  snprintf(cmd, sizeof(cmd), "tar -xf %s -C %s", archive, BACKUP_STAGE);
  if (!runCmd(cmd)) {
    fprintf(stderr, "satria: restore: gagal mengekstrak %s\n", archive);
    fsRemoveTree(BACKUP_STAGE);
    return 1;
  }

  List files = {0};
  walkDir(BACKUP_STAGE, "", &files);
  listSort(&files);
  size_t prefix = strlen(BACKUP_STAGE) + 1;
  int total = 0, different = 0;
  for (int i = 0; i < files.count; i++) {
    const char *rel = files.items[i] + prefix;
    if (!safeMember(rel)) continue;
    total++;
    if (fsFileExists(rel) && !sameContent(files.items[i], rel)) different++;
  }
  if (different && !force) {
    fprintf(stderr,
            "satria: restore: %d file berbeda di direktori kerja; pakai --force "
            "untuk menimpa\n",
            different);
    listFree(&files);
    fsRemoveTree(BACKUP_STAGE);
    return 1;
  }

  int copied = 0;
  bool ok = true;
  for (int i = 0; i < files.count; i++) {
    const char *rel = files.items[i] + prefix;
    if (!safeMember(rel)) {
      ok = false;
      continue;
    }
    mkparent(rel);
    if (fsFileExists(rel) && sameContent(files.items[i], rel)) continue;
    if (fsFileExists(rel)) fsRemoveFile(rel);
    if (copyFileBytes(files.items[i], rel))
      copied++;
    else {
      fprintf(stderr, "satria: restore: gagal menulis %s\n", rel);
      ok = false;
    }
  }
  listFree(&files);
  fsRemoveTree(BACKUP_STAGE);
  fsRemoveFile(".satria/restore.names");
  fsRemoveFile(".satria/restore.types");

  /* mtime arsip bisa lebih tua dari artefak build: buang cache keputusan
     no-op agar build berikutnya benar-benar memeriksa isi sumber. */
  if (ok) {
    fsRemoveFile(".satria/caches/fingerprint.cache");
    fsRemoveFile(".satria/caches/state.cache");
    fsRemoveFile(".satria/startup.state");
  }

  printf("> Restored   : %d from %s (%d files, %d overwritten)\n", total, archive, copied,
         different);
  return ok ? 0 : 1;
}
