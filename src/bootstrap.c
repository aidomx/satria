/*
 * bootstrap.c — fase 1 (Parse) & fase 2 (Apply) dari design/bootstrap.md.
 *
 *   bootstrapParse  : argv -> Bootstrap. MURNI parsing: tidak ada chdir,
 *                     fopen, mmap, atau mutasi apapun (design aturan fase 1).
 *   bootstrapApply  : mutasi environment yang sudah diputuskan parser:
 *                     `-f` chdir ke direktorinya, `-xf/-xcf` konversi
 *                     build.ninja -> Buildfile, evaluasi state build.
 *   bootstrapCleanup: free strdup milik Bootstrap.
 *
 * Aturan kepemilikan memori (design aturan 1): string opsional menunjuk ke
 * argv milik caller — kecuali ws_resolve_sel hasil penggabungan token `--`
 * (strdup) dan conv_abs (buffer statis apply). argv hidup sepanjang main(),
 * jadi cleanup hanya perlu membebaskan strdup yang jelas.
 */

#include "bootstrap.h"
#include "uses/workspace.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "commands.h"
#include "config.h"
#include "makeconv.h"
#include "ninjaconv.h"
#include "portability.h"
#include "uses/workspace.h"

/* -xf TIDAK pernah menulis Buildfile: konversi masuk file sementara ini
   (dihapus setelah command selesai), sehingga Buildfile project tak mungkin
   tertimpa oleh hasil konversi. */
#define XF_TMP "Satriafile.xf.tmp"

/* Kapasitas gabungan pasangan selektor release setelah `--`. */
#define WS_SEL_MAX 1024

/* ---------- Opsi CLI: -jN / -j / --jobs=N ---------- */

static bool parseJobsArg(const char *inlineVal, bool hasInline, int *outJobs, const char **err) {
  const char *v = NULL;

  if (hasInline) { /* -j4 / --jobs=4 */
    v = inlineVal;
  } else { /* -j / --jobs (tanpa nilai) -> default jumlah core CPU */
    *outJobs = cpuCount();
    return true;
  }

  if (!v || !*v) { /* -j'' : nilai kosong -> default core */
    *outJobs = cpuCount();
    return true;
  }

  char *end = NULL;
  long n = strtol(v, &end, 10);
  if (end == v || *end != '\0' || n < 1) {
    *err = v;
    return false;
  }
  *outJobs = (int)n;
  return true;
}

/* ---------- Fase 1: Parse ---------- */

/* Kata yang berarti command (bukan nama proyek) setelah `-w`. */
static bool bootstrapIsCommandWord(const char *s) {
  static const char *const kCommands[] = {
      "build", "clean", "init",  "help", "version", "--version", "release",
      "watch", "log",   "trace", "test", "backup",  "restore",
  };
  for (size_t k = 0; k < sizeof(kCommands) / sizeof(kCommands[0]); k++)
    if (strcmp(s, kCommands[k]) == 0) return true;
  return false;
}

/* Token sumber ad-hoc (design/compile.md §2): berakhiran ekstensi sumber
   C/C++. MURNI sintaks argv — fase Parse tidak menyentuh filesystem
   (aturan fase 1 design/bootstrap.md), jadi keberadaan file tidak dites
   di sini; file hilang diteruskan ke compiler dan gagal di sana (cermin
   perilaku gcc). */
static bool bootstrapIsSourceToken(const char *s) {
  size_t n = strlen(s);
  static const char *const kExts[] = {".c", ".cpp", ".cc", ".cxx", ".c++"};
  for (size_t k = 0; k < sizeof(kExts) / sizeof(kExts[0]); k++) {
    size_t el = strlen(kExts[k]);
    if (n > el && strcmp(s + n - el, kExts[k]) == 0) return true;
  }
  return false;
}

/* Kumpulkan token sumber (array pointer kecil, dibebaskan cleanup). */
static bool bootstrapAddSource(Bootstrap *bs, const char *tok) {
  int n = bs->source_count;
  const char **grown = realloc(bs->sources, (size_t)(n + 2) * sizeof(*grown));
  if (!grown) {
    fprintf(stderr, "satria: out of memory\n");
    return false;
  }
  bs->sources = grown;
  bs->sources[n] = tok;
  bs->sources[n + 1] = NULL;
  bs->source_count = n + 1;
  return true;
}

int bootstrapParse(int argc, const char *argv[], Bootstrap *bs) {
  memset(bs, 0, sizeof(*bs));
  bs->cmd = CMD_NONE;
  bs->buildfile = SATRIA_FILENAME;
  bs->jobs = 0; /* 0 = otomatis: jumlah core CPU (ditetapkan di bawah) */
  bs->conv_keep = false;
  bs->ws_sel_argv = NULL; /* diisi saat `--` ditemukan */

  bool haveF = false;     /* true bila -f diberikan secara eksplisit */
  bool convSet = false;   /* terlihat -xf / -xcf */
  bool haveO = false;     /* -o: path objek eksplisit */
  bool haveB = false;     /* -b: path binary eksplisit */
  bool haveFcfg = false;  /* -F: file konfigurasi ad-hoc */
  const char *cmd = NULL; /* token command asli, NULL bila tidak ada */
  bool brokeAtProfile = false;

  for (int i = 1; i < argc; i++) {
    const char *a = argv[i];
    const char *err = NULL;

    /* -w: mode workspace (WsBuildfile). `satria -w` = semua proyek;
       `satria -w <nama>` = hanya proyek itu. OPSI, bukan command — argumen
       setelahnya TIDAK diperlakukan sebagai command (kecuali command yang
       dikenal, lihat di bawah). */
    if (strcmp(a, "-w") == 0) {
      bs->want_workspace = true;
      /* Kata berikutnya = nama proyek KECUALI command yang dikenal
         (satria -w clean harus tetap berarti clean, bukan proyek "clean"). */
      if (i + 1 < argc && argv[i + 1][0] && argv[i + 1][0] != '-' &&
          !bootstrapIsCommandWord(argv[i + 1]))
        bs->ws_only = argv[++i];
      continue;
    }

    if (strcmp(a, "-p") == 0) { /* satria init -p: mode interaktif */
      bs->interactive = true;
      continue;
    }

    /* Opsi init -p. Divalidasi di satria.c agar tidak menjadi no-op diam-diam
       pada command lain. */
    if (strcmp(a, "--here") == 0) {
      bs->init_here = true;
      continue;
    }
    if (strcmp(a, "--no-run") == 0) {
      bs->init_no_run = true;
      continue;
    }

    /* -g compdb: hasilkan compile_commands.json tanpa build (query-only). */
    if (strcmp(a, "-g") == 0) {
      if (i + 1 >= argc || !argv[i + 1][0] || argv[i + 1][0] == '-') {
        fprintf(stderr, "satria: -g requires a target (mis. 'satria -g compdb')\n");
        return 2;
      }
      const char *gt = argv[++i];
      if (strcmp(gt, "compdb") != 0) {
        fprintf(stderr, "satria: unknown -g target '%s' (yang tersedia: compdb)\n", gt);
        return 2;
      }
      bs->generate_compdb = true;
      continue;
    }

    if (strcmp(a, "-xf") == 0 || strcmp(a, "-xcf") == 0) {
      bs->conv_keep = (a[2] == 'c');
      if (i + 1 >= argc || !argv[i + 1][0]) {
        fprintf(stderr, "satria: %s requires a build.ninja or 'make' argument\n", a);
        return 2;
      }
      bs->conv_file = argv[++i];
      /* Kata kunci "make": konversi Makefile (design/convert.md) —
         Makefile/makefile/GNUmakefile dicari di direktori kerja saat
         Apply (setelah chdir -f bila ada). */
      bs->conv_make = (strcmp(bs->conv_file, "make") == 0);
      convSet = true;
      continue;
    }

    if (strcmp(a, "-f") == 0) {
      if (i + 1 >= argc || !argv[i + 1][0]) {
        fprintf(stderr, "satria: -f requires a file argument\n");
        return 2;
      }
      bs->buildfile = argv[++i];
      haveF = true;
      continue;
    }
    if (strncmp(a, "-f", 2) == 0 && a[2]) { /* -fBuildfile.aliased */
      bs->buildfile = a + 2;
      haveF = true;
      continue;
    }

    /* design/compile.md — mode ad-hoc: -o (objek), -b (binary), -F
       (konfigurasi ringan). Bentuk lepas juga diterima (-oout.o). */
    if (strcmp(a, "-o") == 0 || strcmp(a, "-b") == 0 || strcmp(a, "-F") == 0) {
      if (i + 1 >= argc || !argv[i + 1][0]) {
        fprintf(stderr, "satria: %s requires an argument\n", a);
        return 2;
      }
      const char *val = argv[++i];
      if (a[1] == 'o') {
        bs->objOut = val;
        haveO = true;
      } else if (a[1] == 'b') {
        bs->binOut = val;
        haveB = true;
      } else {
        bs->fconfig = val;
        haveFcfg = true;
      }
      continue;
    }
    if (a[0] == '-' && a[1] && strchr("obF", a[1]) && a[2]) { /* -oout.o / -Fconf */
      const char *val = a + 2;
      if (a[1] == 'o') {
        bs->objOut = val;
        haveO = true;
      } else if (a[1] == 'b') {
        bs->binOut = val;
        haveB = true;
      } else {
        bs->fconfig = val;
        haveFcfg = true;
      }
      continue;
    }

    /* Token sumber ad-hoc: dikumpulkan, bukan command. */
    if (bootstrapIsSourceToken(a)) {
      if (!bootstrapAddSource(bs, a)) return 2;
      continue;
    }

    if (strcmp(a, "-j") == 0 || strcmp(a, "--jobs") == 0) {
      if (!parseJobsArg(NULL, false, &bs->jobs, &err)) {
        fprintf(stderr, "satria: invalid job count '%s'\n", err ? err : a);
        return 2;
      }
      continue;
    }
    if (strncmp(a, "-j", 2) == 0 && a[2] != '\0') { /* -j4 */
      if (!parseJobsArg(a + 2, true, &bs->jobs, &err)) {
        fprintf(stderr, "satria: invalid job count '%s'\n", err ? err : a + 2);
        return 2;
      }
      continue;
    }
    if (strncmp(a, "--jobs=", 7) == 0) { /* --jobs=4 */
      if (!parseJobsArg(a + 7, true, &bs->jobs, &err)) {
        fprintf(stderr, "satria: invalid job count '%s'\n", err ? err : a + 7);
        return 2;
      }
      continue;
    }

    /* `-- key=value ...`: release via CLI. SEMUA token setelah `--`
       DISIMPAN sebagai array pointer (strv) + flag; penggabungan dan
       validasi dilakukan fase Apply (delegasi ke commands), agar fase
       Parse tetap bebas alokasi berat. Diterima sebelum/sesudah command. */
    if (strcmp(a, "--") == 0) {
      if (i + 1 >= argc || !argv[i + 1][0]) {
        fprintf(stderr, "satria: -- requires key=value (mis. name=rupa)\n");
        return 2;
      }
      int n = 0;
      while (i + 1 < argc && argv[i + 1][0]) {
        i++;
        n++;
      }
      /* salin daftar pointer agar ditutup NULL:
         argv[0..n-1] milik caller; array kecil malloc -> di-clean. */
      const char **sel = malloc((size_t)(n + 1) * sizeof(*sel));
      if (!sel) {
        fprintf(stderr, "satria: out of memory\n");
        return 2;
      }
      for (int k = 0; k < n; k++)
        sel[k] = argv[i - n + 1 + k];
      sel[n] = NULL;
      bs->ws_sel_argv = sel;
      continue;
    }

    /* `satria watch --full`: stream background.log alih-alih baris progress
       (design/background.md §3C). Opsi milik command watch; token lain yang
       tidak dikenal tetap diabaikan setelah command seperti sebelumnya. */
    if (strcmp(a, "--full") == 0) {
      bs->watch_full = true;
      continue;
    }

    /* `--with-cdeps` (opt-in, hanya -w): build selektif ikut menarik
       provider cdeps — `-w bade` bisa membangun `core` bila bade menautkan
       library core. Default TIDAK berubah: tanpa flag, cdeps tetap bukan
       instruksi build (lihat catatan di wsTopoSort). Divalidasi setelah
       loop agar urutan token bebas. */
    if (strcmp(a, "--with-cdeps") == 0) {
      bs->ws_with_cdeps = true;
      continue;
    }

    /* `--dev`: mode pengembangan — section release (WsBuildfile) dan pack.*
       (Buildfile) diabaikan run ini: build = compile + link saja, tanpa
       tarball/deb/checksum. Berguna mengukur biaya compile+link tanpa
       release (design/release.md §--dev). Penerapan & konfliknya dengan
       command release / selektor `--` divalidasi di satriaRun. */
    if (strcmp(a, "--dev") == 0) {
      bs->dev = true;
      continue;
    }

    /* `clean --skip=<target,...>`: pertahankan bagian tertentu saat clean
       (todos/30_11_2026.md). Daftar divalidasi di fase Parse — murni teks,
       tanpa filesystem — supaya nama salah gagal sebelum apa pun dihapus. */
    if (strcmp(a, "--skip") == 0 || strncmp(a, "--skip=", 7) == 0) {
      const char *spec = a[6] == '=' ? a + 7 : (i + 1 < argc ? argv[++i] : NULL);
      if (!spec) {
        fprintf(stderr, "satria: --skip requires a comma-separated list (%s)\n", cleanSkipNames());
        return 2;
      }
      if (!spec[0]) {
        fprintf(stderr, "satria: --skip requires a non-empty list (%s)\n", cleanSkipNames());
        return 2;
      }
      const char *bad = NULL;
      if (!cleanSkipParse(spec, &bs->clean_skip, &bad)) {
        fprintf(stderr, "satria: --skip: unknown target '%.*s' (valid: %s)\n",
                (int)(strcspn(bad, ",")), bad, cleanSkipNames());
        return 2;
      }
      continue;
    }

    if (!cmd) {
      cmd = a;
      /* `profile` diagnostik berdiri sendiri (design/profile.md): SEMUA
         argumen setelahnya adalah context/opsi milik profile — berhenti
         parse opsi global agar tidak salah makna (mis. with=tar bukan
         opsi -f/-w satria). */
      if (strcmp(a, "profile") == 0) {
        bs->cmd = CMD_PROFILE;
        bs->profile_argv = argv + i + 1;
        bs->profile_argc = argc - i - 1;
        brokeAtProfile = true;
        break;
      }
      /* `trace` juga berdiri sendiri: sisa argumen (opsi trace lalu args satria)
         diteruskan utuh ke cmdTrace, tidak diparse sebagai opsi global. */
      if (strcmp(a, "trace") == 0) {
        bs->cmd = CMD_TRACE;
        bs->trace_argv = argv + i + 1;
        bs->trace_argc = argc - i - 1;
        brokeAtProfile = true;
        break;
      }
      /* `test` berdiri sendiri: SEMUA argumen setelahnya milik unit.sh
         (mis. `satria test bin/satria miniws -b -t cache_noop`) — tidak
         diparse sebagai opsi global satria. Delegasi, tanpa porting. */
      if (strcmp(a, "test") == 0) {
        bs->cmd = CMD_TEST;
        bs->test_argv = argv + i + 1;
        bs->test_argc = argc - i - 1;
        brokeAtProfile = true;
        break;
      }
      /* `bench` berdiri sendiri: seluruh opsi -f/--compare milik benchmark,
         bukan opsi global satria (-f di sini bukan Buildfile). */
      if (strcmp(a, "bench") == 0) {
        bs->cmd = CMD_BENCH;
        bs->bench_argv = argv + i + 1;
        bs->bench_argc = argc - i - 1;
        brokeAtProfile = true;
        break;
      }
      /* `backup`/`restore` berdiri sendiri: sisa argumen (-s/--out/--force)
         milik command, bukan opsi global (todos/30_11_2026.md). */
      if (strcmp(a, "backup") == 0) {
        bs->cmd = CMD_BACKUP;
        bs->backup_argv = argv + i + 1;
        bs->backup_argc = argc - i - 1;
        brokeAtProfile = true;
        break;
      }
      if (strcmp(a, "restore") == 0) {
        bs->cmd = CMD_RESTORE;
        bs->restore_argv = argv + i + 1;
        bs->restore_argc = argc - i - 1;
        brokeAtProfile = true;
        break;
      }
    }
  }

  /* Peta command ke enum. Existing: version ditangani main.c lebih awal
     (tanpa chdir); release di workspace adalah "command" workspace, bukan
     enum terpisah — hanya berlaku dengan -w. */
  if (!brokeAtProfile) {
    if (!cmd || !*cmd) {
      bs->cmd = CMD_BUILD; /* `satria` polos = build */
    } else if (strcmp(cmd, "build") == 0) {
      bs->cmd = CMD_BUILD;
    } else if (strcmp(cmd, "init") == 0) {
      bs->cmd = CMD_INIT;
    } else if (strcmp(cmd, "clean") == 0) {
      bs->cmd = CMD_CLEAN;
    } else if (strcmp(cmd, "help") == 0 || strcmp(cmd, "--help") == 0 || strcmp(cmd, "-h") == 0) {
      bs->cmd = CMD_HELP;
    } else if (strcmp(cmd, "release") == 0) {
      /* release di workspace = build + release; di mode satu-proyek, ini
         dianggap command asing — ditolak di satria.c agar jelas. */
      bs->cmd = CMD_RELEASE;
    } else if (strcmp(cmd, "log") == 0 || strcmp(cmd, "--log") == 0) {
      bs->cmd = CMD_LOG;
    } else if (strcmp(cmd, "watch") == 0) {
      bs->cmd = CMD_WATCH;
    } else if (strcmp(cmd, "version") == 0 || strcmp(cmd, "--version") == 0) {
      bs->cmd = CMD_VERSION;
    } else {
      fprintf(stderr, "satria: unknown command %s\n\n", cmd);
      showHelp();
      return 1;
    }
  }

  /* design/compile.md — validasi niat (intent validation) mode ad-hoc.
     Truth table: source TANPA -o/-b/-F = ERROR; -b TANPA -o = ERROR
     (keputusan 15/11); ad-hoc tidak boleh bercampur -f/-w/-xf/command. */
  if (bs->source_count > 0 || haveO || haveB || haveFcfg) {
    if (haveF) {
      fprintf(stderr,
              "satria: source file tidak berlaku di mode -f (full build) — "
              "pakai -o/-b atau -F untuk ad-hoc, atau buang source dari argv\n");
      return 2;
    }
    if (bs->want_workspace) {
      fprintf(stderr, "satria: mode ad-hoc (-o/-b/-F) tidak berlaku di mode workspace (-w)\n");
      return 2;
    }
    if (convSet) {
      fprintf(stderr, "satria: mode ad-hoc tidak berlaku bersama -xf/-xcf (konversi)\n");
      return 2;
    }
    if (cmd && *cmd) {
      fprintf(stderr, "satria: command '%s' tidak menerima source file — "
                      "mode ad-hoc tanpa command (mis. satria src/x.c -o x.o)\n",
              cmd);
      return 2;
    }
    if ((haveO || haveB || haveFcfg) && bs->source_count == 0) {
      fprintf(stderr, "satria: -o/-b/-F butuh source file di argv (mis. satria src/x.c -o x.o)\n");
      return 2;
    }
    if (haveFcfg && (haveO || haveB)) {
      fprintf(stderr,
              "satria: -F menentukan sendiri path output — jangan dicampur -o/-b "
              "(pakai salah satu mode ad-hoc)\n");
      return 2;
    }
    if (haveB && !haveO) {
      fprintf(stderr,
              "satria: -b memerlukan -o (path objek eksplisit) — "
              "contoh: satria src/x.c -o build/x.o -b bin/app\n");
      return 2;
    }
    if (!haveO && !haveB && !haveFcfg) {
      fprintf(stderr,
              "satria: Error: Output destination not specified. "
              "Use -o/-b for explicit paths, or -F to use a build configuration.\n");
      return 2;
    }
    if (!brokeAtProfile) bs->cmd = CMD_ADHOC;
  }

  if (bs->ws_with_cdeps && !bs->want_workspace) {
    fprintf(stderr, "satria: --with-cdeps requires -w (workspace mode)\n");
    return 2;
  }
  /* --skip hanya bermakna untuk clean; menolak lebih awal mencegah kesan
     flag diterima padahal diabaikan. */
  if (bs->clean_skip && bs->cmd != CMD_CLEAN) {
    fprintf(stderr, "satria: --skip hanya berlaku untuk 'satria clean'\n");
    return 2;
  }
  /* backup/restore bekerja pada direktori kerja; -f (chdir) kontradiktif. */
  if (haveF && (bs->cmd == CMD_BACKUP || bs->cmd == CMD_RESTORE)) {
    fprintf(stderr, "satria: %s bekerja pada direktori kerja (tidak memakai -f)\n",
            bs->cmd == CMD_BACKUP ? "backup" : "restore");
    return 2;
  }
  if (bs->jobs < 1) {
    /* Tanpa -j: default dari env SATRIA_JOBS bila di-set (penyemat untuk
       perangkat lambat — solo/threaded tanpa batas nproc meledak), selain
       itu paralel sebanyak core (nproc). Nilai tidak valid -> fallback. */
    const char *ej = getenv("SATRIA_JOBS");
    if (ej && *ej) {
      char *e = NULL;
      long n = strtol(ej, &e, 10);
      if (e != ej && *e == '\0' && n >= 1)
        bs->jobs = (int)n;
      else
        fprintf(stderr, "satria: SATRIA_JOBS tidak valid ('%s'), pakai jumlah core\n", ej);
    }
    if (bs->jobs < 1) bs->jobs = cpuCount();
  }
  bs->have_f = haveF;
  bs->cmd_token = cmd;
  (void)convSet;
  return 0;
}

/* ---------- Fase 2: Apply ---------- */

int bootstrapApply(Bootstrap *bs) {
  /* build.ninja relatif dievaluasi terhadap cwd PEMANGGIL — absolut-kan
     sebelum chdir -f di bawah. */
  static char convAbs[SATRIA_MAX_PATH * 2];
  bs->conv_abs = NULL;
  /* "make" bukan path — resolusi nama file dilakukan setelah chdir -f. */
  if (bs->conv_file && !bs->conv_make) {
    if (bs->conv_file[0] == '/') {
      snprintf(convAbs, sizeof(convAbs), "%s", bs->conv_file);
    } else {
      char cwd0[SATRIA_MAX_PATH];
      if (fsGetCwd(cwd0, sizeof(cwd0)))
        snprintf(convAbs, sizeof(convAbs), "%s/%s", cwd0, bs->conv_file);
      else
        snprintf(convAbs, sizeof(convAbs), "%s", bs->conv_file);
    }
    bs->conv_abs = convAbs;
  }

  /* -f menunjuk file di luar cwd (mis. `satria -f ../proj/Buildfile.example`):
     masuk ke direktori file itu dulu — sources/headers/output di Buildfile
     relatif terhadap lokasinya, bukan cwd pemanggil (gaya make -C /
     ninja -C). File polos tanpa direktori berarti cwd sudah benar. */
  {
    /* static: buildfile menunjuk ke dalam buffer ini setelah blok berakhir */
    static char dir[SATRIA_MAX_PATH];
    copyStr(dir, sizeof(dir), bs->buildfile);
    char *slash = strrchr(dir, '/');
#ifdef _WIN32
    char *bs2 = strrchr(dir, '\\');
    if (!slash || (bs2 && bs2 > slash)) slash = bs2;
#endif
    if (slash) {
      *slash = '\0';
      if (!fsSetCwd(dir[0] ? dir : "/")) {
        fprintf(stderr, "satria: cannot enter directory '%s'\n", dir[0] ? dir : "/");
        return 2;
      }
      bs->buildfile = slash + 1; /* lanjut sebagai nama file polos */
    }
  }

  /* Konversi build.ninja -> Buildfile (di direktori kerja saat ini).
     -xf  : selalu ke file SEMENTARA — Buildfile eksisting tidak disentuh.
     -xcf : menulis Buildfile, tapi konfirmasi dulu bila sudah ada. */
  if (bs->conv_file) {
    char err[256];
    const char *dst = bs->conv_keep ? SATRIA_FILENAME : XF_TMP;
    const char *src = bs->conv_abs;
    if (bs->conv_make) {
      /* design/convert.md Resolusi Argumen: "make" -> cari Makefile,
         makefile, atau GNUmakefile di direktori kerja saat ini. */
      static char mkAbs[SATRIA_MAX_PATH * 2];
      static const char *cands[] = {"Makefile", "makefile", "GNUmakefile", NULL};
      src = NULL;
      for (int k = 0; cands[k]; k++) {
        if (fsFileExists(cands[k])) {
          char cwd0[SATRIA_MAX_PATH];
          if (fsGetCwd(cwd0, sizeof(cwd0)))
            snprintf(mkAbs, sizeof(mkAbs), "%s/%s", cwd0, cands[k]);
          else
            snprintf(mkAbs, sizeof(mkAbs), "%s", cands[k]);
          src = mkAbs;
          break;
        }
      }
      if (!src) {
        fprintf(stderr,
                "satria: tidak menemukan Makefile/makefile/GNUmakefile di direktori saat ini\n");
        return 1;
      }
      bs->conv_abs = src; /* dipakai pesan "Removed" di satria.c */
    }
    if (bs->conv_keep && fsFileExists(dst)) {
      printf("> '%s' sudah ada. Timpa dengan hasil konversi %s? [y/N] ", dst, src);
      fflush(stdout);
      char ans[16] = {0};
      if (!fgets(ans, sizeof(ans), stdin)) ans[0] = '\0';
      if (ans[0] != 'y' && ans[0] != 'Y') {
        printf("> Dibatalkan : %s tidak diubah\n", dst);
        return 0; /* dibatalkan: parser & dispatch boleh lanjut, tapi walau
                     begitu jalur ini menandai "berhenti dengan sukses". */
      }
    }
    bool ok = bs->conv_make ? makeToBuildfile(src, dst, err, sizeof(err))
                            : ninjaToBuildfile(src, dst, err, sizeof(err));
    if (!ok) {
      fprintf(stderr, "satria: %s\n", err);
      return 1;
    }
    if (!bs->conv_keep)
      printf("> Temporary  : %s (dihapus setelah command; Buildfile tak disentuh)\n", dst);
    bs->buildfile = dst;
  }

  /* Evaluasi state build (design fase 2 + design/workspace.md): cold bila
     tidak ada state sebelumnya; noop/dirty ditentukan oleh mesin build
     sendiri saat dispatch (command lain tidak butuh implicit evaluate).
     Gerbang cold: mode workspace = keberadaan cache fingerprint
     (.satria/caches/fingerprint.cache, wsStateFileExists), mode single =
     .satria/startup.state. File lama (.satria/workspace.state dan
     .satria/build.state per-proyek) sudah tidak ditulis/dibaca. */
  bool wsMode = bs->want_workspace;
  /* Mode workspace: cold kasar dari keberadaan file gate — validasi stamp
     gate kini per-closure di workspaceRun (murah untuk `-w <nama>`).
     Status di sini hanya untuk SATRIA_STATUS/evaluasi; mesin build
     menentukan noop/dirty sendiri saat dispatch. */
  bs->status.cold = wsMode ? !wsStateFileExists() : !fsFileExists(".satria/startup.state");
  bs->status.has_state = !bs->status.cold;
  if (getenv("SATRIA_STATUS") && *getenv("SATRIA_STATUS") &&
      strcmp(getenv("SATRIA_STATUS"), "0") != 0)
    fprintf(stderr, "satria status: mode=%s cold=%d\n", wsMode ? "workspace" : "project",
            bs->status.cold ? 1 : 0);
  return 0;
}

/* Gabungkan selektor -- key=value ... menjadi satu string koma-join.
   NULL bila tak ada. Free via cleanup. */
char *bootstrapJoinSelector(const Bootstrap *bs) {
  if (!bs->ws_sel_argv) return NULL;
  size_t cap = 1;
  for (int i = 0; bs->ws_sel_argv[i]; i++) {
    size_t tl = strlen(bs->ws_sel_argv[i]);
    if (tl >= cap) cap = tl + 1;
  }
  char *sel = malloc(cap + WS_SEL_MAX);
  if (!sel) {
    fprintf(stderr, "satria: out of memory\n");
    return NULL;
  }
  size_t off = 0;
  for (int i = 0; bs->ws_sel_argv[i]; i++) {
    const char *tok = bs->ws_sel_argv[i];
    size_t tl = strlen(tok);
    if (off + tl + 2 >= cap + WS_SEL_MAX) {
      free(sel);
      fprintf(stderr, "satria: --: terlalu banyak pasangan key=value\n");
      return NULL;
    }
    if (off) sel[off++] = ',';
    memcpy(sel + off, tok, tl + 1);
    off += tl;
  }
  return sel;
}

void bootstrapCleanup(Bootstrap *bs) {
  free(bs->ws_sel_argv);
  bs->ws_sel_argv = NULL;
  free(bs->sources); /* array pointer kecil dari bootstrapAddSource */
  bs->sources = NULL;
  bs->source_count = 0;
}
