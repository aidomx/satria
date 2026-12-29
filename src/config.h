#ifndef SATRIA_V0_1_0_CONFIG_H
#define SATRIA_V0_1_0_CONFIG_H

#include <stdbool.h>

#include "util.h"

/*
 * satria — build tool didorong oleh Buildfile deklaratif.
 *
 * Model config sengaja meniru loader format .rupa: subset YAML-like kecil
 * dengan section, satu level nesting, properti `- key: value`, dan entri
 * list `- item`. Key yang tidak dikenal diabaikan demi kompatibilitas maju.
 */

#define MAX_EMBEDDED 8
#define EMBED_NAME_LEN 64
#define EMBED_PATH_LEN 256

/*
 * pack: proyek pengemasan artefak build (Buildfile: pack.*).
 *
 * pack.files/pack.output menandai proyek pengemasan aktif. Dua artefak:
 *   - tarball selalu dibuat di pack.output; kompresi dari pack.compress
 *     bila diset, kalau tidak dari ekstensi (.tar.gz/.tgz/.tar.xz/
 *     .tar.bz2/.tar).
 *   - pack.format = deb menambah .deb di sampingnya (nama: ekstensi tar
 *     pada pack.output diganti .deb) dengan metadata pack.deb.*; setiap
 *     entri pack.files dipasang di <install_prefix>/<entri>.
 * pack.checksum = sha256 menulis <artefak>.sha256 (format `sha256sum -c`).
 *
 * Di WsBuildfile, setting per proyek disintesis TANPA prefix
 * projects.<nama>. — sehingga key bare (name, version, files, output,
 * compress, checksum, format, deb.*) juga dirutekan ke pack di sini.
 * Proyek pack tanpa sources otomatis output.binary = false (tidak ada
 * yang dikompilasi); proyek dengan sources membangun binary dulu, baru
 * mengemas.
 */
typedef struct {
  bool requested; /* diturunkan: pack.files/pack.output disebut */
  char name[128];            /* default: output.binaryName */
  char version[64];          /* default "0.0.0" */
  List files;                /* file/folder yang masuk paket */
  char output[SATRIA_MAX_PATH * 2]; /* template: {name} {version} {os} {arch} */
  List excludes;             /* pack.exclude/release.exclude: pola/path yang
                              * diabaikan saat walk folder (pencocokan suffix
                              * & segmen, lihat packStageEntries) */
  char compress[16];         /* "" = dari ekstensi; gzip|none|xz|bz2 */
  bool optimize;             /* release.optimize=true: kompresor level ter-FASTEST
                              * (gzip -1 dll) — ukuran diserahkan ke user;
                              * default false: perilaku tar czf tetap */
  char checksum[16];         /* "" = tanpa; sha256 */
  char format[16];           /* "" = tar; deb menambah artefak .deb */
  char debMaintainer[192];
  char debDescription[512];
  char debInstallPrefix[SATRIA_MAX_PATH];
  char debArchitecture[32];  /* kosong = otomatis dari arsitektur host */
} PackConfig;

typedef struct {
  char name[EMBED_NAME_LEN]; /* entry key; uppercase jadi prefix macro */
  bool enable;
  char src[SATRIA_MAX_PATH];     /* direktori yang diarsipkan */
  char extract[SATRIA_MAX_PATH]; /* direktori ekstraksi saat runtime (boleh kosong) */
  char pattern[128];      /* pola scan freshness, default ".rp" tidak generik */
  /* Ekstensi konten proyek (`<proyek>.extension = .rp`, atau
     `<alias>.extension`): dipakai untuk walk freshness/input arsip saat
     `pattern` kosong. Isi arsip tetap ditentukan `pattern`/exclude; extension
     hanya mempersempit input yang divalidasi (mis. rupamod: .rp saja). */
  char extension[64];
  List excludes;          /* pola/path yang dikeluarkan dari archive */
  char archiveDir[EMBED_PATH_LEN];
  char archiveName[EMBED_NAME_LEN];
  bool tar;
  char ext[16];

  /*
   * Arsip jadi (embedded.<n>.file): bila diset, satria TIDAK mengarsipkan
   * <src> sendiri — <file> dipakai sebagai arsip input (mis. hasil proyek
   * kemasan lain di workspace). Freshness tetap dicek terhadap mtime
   * <file>. <src> boleh kosong dalam mode ini.
   */
  bool usePrebuilt;
  char prebuiltPath[SATRIA_MAX_PATH];

  /* Override prefix macro EMBED_<N>_ (embedded.<n>.variable). */
  char variable[EMBED_NAME_LEN];

  /* Kunci akses getEmbed("<key>") (embedded.<n>.key); kosong = nama entri. */
  char key[EMBED_NAME_LEN];
  /* Label type di struct Embedded (embedded.<n>.type); kosong = inferensi
     "archive" bila .file/.src ada, selain itu "asset" (design/embedded.md). */
  char type[32];

  /* diturunkan di configFinalizeEntry */
  char archivePath[SATRIA_MAX_PATH + 192]; /* <archiveDir>/<n>[.tar.<ext>] */
  char objectPath[SATRIA_MAX_PATH + 64];   /* <buildDir>/<n>.o */
} EmbeddedEntry;

/*
 * Target sufiks properti Buildfile (design/flags.md): platform OS + compiler.
 * Nama alternative map ke entri yang sama (lihat sfxTarget() di config.c):
 *   darwin -> macos; win32/mingw -> windows; posix -> unix;
 *   g++ -> gcc; clang++ -> clang; msvc -> cl.
 */
typedef enum {
  SFX_LINUX = 0,
  SFX_ANDROID,
  SFX_MACOS,
  SFX_WINDOWS,
  SFX_FREEBSD,
  SFX_UNIX, /* fallback POSIX bila tak ada suffix platform spesifik */
  SFX_GCC,
  SFX_CLANG,
  SFX_CL,
  SFX_COUNT
} SfxTarget;

typedef struct {
  char root[SATRIA_MAX_PATH];
  /* Root proyek anggota workspace (mis. "bade"); kosong = single-project.
     Hanya basis perhitungan path sumber/object. Sengaja TIDAK memengaruhi
     `root` (yang berarti cwd untuk cmdBuildEx/profile), dan tidak
     diserialisasi cache: konfigurasi workspace dibangun di memori. */
  char projRoot[SATRIA_MAX_PATH];

  List sources;
  List flags;
  List headerInternal; /* dipantau sebagai input build (jalur cepat fingerprint), TIDAK jadi -I */
  List headerPublic;   /* tiap entri jadi -I<entry> */
  List libraries;      /* library aktif: flat + platform yang dipilih */
  /* Provenance cdeps: path library yang ditambahkan oleh ekspansi cdeps.
     Linker memakainya untuk membungkus arsip cdeps dalam group (GNU/ELF)
     agar urutan/relasi siklik tidak membuat link gagal. */
  List cdepsLibs;
  List compilers; /* yang pertama tersedia menang */

  /*
   * defines (design/flags.md §2.1): makro preprocessor TANPA prefix -D;
   * translasi ke -D (GNU/Clang) atau /D (MSVC) terjadi saat command dibangun
   * (definesFlags di compile.c).
   */
  List defines;

  /*
   * Suffix spesifik per properti (design/flags.md): <properti>.<target>
   * untuk flags, library, headers, defines, dan std. `library.linux` lama
   * (dan alias darwin/win32/mingw) memakai bucket yang sama — perilaku
   * lama tidak berubah. Merge:
   *   - platform (linux/android/macos/windows/freebsd/unix) di configFinalize,
   *     deteksi host compile-time (#ifdef) — global dulu, suffix di-append
   *     dengan dedup;
   *   - compiler (gcc/clang/cl) di resolveCompiler setelah cc terpilih
   *     (ccSuffixDone menandai sudah digabung — idempotent).
   */
  List sfxFlags[SFX_COUNT];
  List sfxLibrary[SFX_COUNT];
  List sfxHeaders[SFX_COUNT];
  List sfxDefines[SFX_COUNT];
  char sfxStd[SFX_COUNT][32];
  bool ccSuffixDone;

  char std[32];
  char cc[128];

  /*
   * target (Buildfile: target, opsional): arsitektur yang dituju compiler.
   * Kosong = host (perilaku lama). Nilai yang dikenal: x86_64, arm64,
   * riscv64 — dipetakan ke flag compiler/linker sesuai toolchain (GNU/Clang:
   * -march/-arch/-mabi; MSVC: /ARCH:AVX512 dsb.) dan disertakan di compdb.
   */
  char target[32];

  bool cleanBuildDir;
  bool cleanCompileCommands;

  /*
   * Bahasa proyek (diturunkan, bukan setting Buildfile): true bila salah
   * satu sumber berakhiran .cpp (folder/entri sources discan saat
   * loadConfig — SEBELUM defaults & finalisasi). Mengubah default std
   * (c++17 vs gnu11), urutan kandidat compiler (g++/clang++ vs gcc/clang),
   * dan pemilihan toolchain link. Proyek campuran C/C++ ikut jalur C++
   * (linker C++ menyelesaikan runtime keduanya).
   */
  bool langCpp;

  /*
   * true bila bahasa proyek DIDEKLARASIKAN lewat `use project c|cpp|c++`.
   * Deklarasi menang atas deteksi: proyek C yang dideklarasikan tidak
   * memungut .cpp saat walk sumber (file C++ nyasar di tree bukan bagian
   * proyek), dan proyek C++ tetap memakai jalur C++ meski belum ada .cpp.
   * Tanpa deklarasi, langCpp diturunkan dari isi sources seperti semula.
   */
  bool langDeclared;

  /*
   * extension (Buildfile: `<proyek>.extension = .rp`): ekstensi berkas yang
   * menjadi konten proyek untuk pelacakan inkremental. Proyek arsip/embed yang
   * sumbernya bukan C (mis. modul Rupa) memakai ini agar walk freshness hanya
   * menyentuh `.rp`, bukan seluruh isi folder. Nilai diturunkan ke tiap
   * EmbeddedEntry (kecuali entri punya `.extension` sendiri) dan TIDAK
   * mengubah isi arsip — `archive.pattern`/`embedded.<n>.pattern` tetap
   * menentukan berkas yang dikemas.
   */
  char extension[64];

  bool progressBar;
  bool progressErrorAlways;

  /*
   * foreground (default true): bila true, child build berjalan di process
   * group yang sama dengan satria (perilaku klasik — Ctrl+C dibawa terminal
   * ke semua proses). Bila false, child berjalan di process group terpisah
   * sehingga SIGINT dari terminal hanya sampai ke satria; satria meneruskannya
   * ke child secara eksplisit lalu membatalkan build dengan rapi.
   */
  bool foreground;

  /*
   * background (Buildfile: background = true; design/background.md §1):
   * build dijalankan di child proses terpisah (output ->
   * .satria/background.log, PID -> .satria/build.pid); induk keluar segera
   * dan user memantau lewat `satria watch`. Default false.
   * Di WsBuildfile dinyatakan sebagai setting global (baris bare
   * `background = true`) — dibaca workspace.c dari commonLines.
   */
  bool background;
  bool logEnabled;

  List excludes; /* nama/path file yang dilepas dari build (mis. main.c) */

  /*
   * Alias "canonical\talias" (format "use alias", lihat config.c). Hanya
   * terisi saat parse Buildfile — tidak di-cache (cache menyimpan config
   * final yang key-nya sudah kanonik).
   */
  List aliases;

  /* false akan mengabaikan menghasilkan binary */
  bool binary;

  char outBinaryName[128];
  char outBinaryDir[SATRIA_MAX_PATH];
  char outBuildDir[SATRIA_MAX_PATH];
  char outCompileCommands[16]; /* "true" | "false" | "auto" */

  /*
   * library (opsional): selain binary, build memproduksi library dari
   * object yang sama. Hasil:
   *   statis  -> <libDir>/lib<libName>.a     (ar; Windows: <libName>.lib)
   *   shared  -> <libDir>/lib<libName>.so    (Linux/macOS: .so/.dylib;
   *                                            Windows: <libName>.dll)
   * <libDir> default "lib", <libName> default = outBinaryName.
   * Library hanya dibangun bila libraryName/libraryStatic/libraryShared
   * disebut di Buildfile (libRequested).
   */
  bool libRequested;
  bool libStatic;
  bool libShared;
  char outLibName[128];
  char outLibDir[SATRIA_MAX_PATH];

  /*
   * pack: pengemasan artefak (Buildfile: pack; lihat PackConfig di atas).
   */
  PackConfig pack;

  /* Section `release.*` di Buildfile single-project (design/release.md
     revisi 2). PackConfig di atas dipakai bersama: release memakai engine
     dan kunci yang sama. Flag ini hanya menandai bahwa default release
     (artefak binary + library) perlu diisi saat finalisasi; tidak ikut
     diserialisasi karena setelah finalisasi daftar files sudah konkret. */
  bool releaseSection;

  /*
   * embedded: entri bernama yang asetnya diarsipkan dan di-embed ke binary
   * (Buildfile: embedded). Generik — project yang menentukan apa yang
   * di-embed; satria mengarsipkan, men-generate embedded.c/embedded.h
   * (codegen getEmbed — design/embedded.md).
   */
  EmbeddedEntry emb[MAX_EMBEDDED];
  int embCount;
} Config;

Config configDefaults(void);
bool loadConfig(Config *c, const char *path);

/*
 * loadConfigEx — varian loadConfig dengan kontrol penulisan cache.
 * cacheWrite=false: parse Buildfile TANPA menulis .satria (cache config) —
 * untuk jalur non-mutating (`satria profile`) yang tidak boleh memperbarui
 * cache build normal. Membaca cache yang valid tetap diizinkan (read-only).
 */
bool loadConfigEx(Config *c, const char *path, bool cacheWrite);

/*
 * configApplyLine — terapkan SATU baris `key = value` format `use project`
 * (key bertitik; tanpa indentasi; alias sudah di-resolve pemanggil) ke
 * Config. Dipakai jalur workspace: WsConfig menyusun Config per proyek
 * DI MEMORI dari WsBuildfile — tanpa file sintesis & tanpa loadConfig
 * (design/workspace_v1.md §Pemisahan Jalur Build). Panggil configFinalize()
 * setelah seluruh baris diterapkan (lihat urutan di uses/workspace.c).
 */
void configApplyLine(Config *c, const char *key, const char *value);

/* true bila `lib` adalah path library yang berasal dari cdeps. */
bool configIsCdepsLib(const Config *c, const char *lib);

/*
 * configFinalize — terapkan konvensi proyek standar pada Config yang sudah
 * di-parse (sources->src, headers->include bila folder ada, nama binary
 * dari cwd, deteksi C++, resolusi path embedded). Dipanggil loadConfig
 * setelah parse; juga publik untuk jalur tanpa Buildfile (satria profile).
 * MURNI derivasi in-memory — tidak menulis file apa pun.
 */
void configFinalize(Config *c);

/*
 * configWalkSources — kumpulkan sumber di direktori `dir` ke `out` sesuai
 * bahasa proyek. Proyek yang dideklarasikan C (`use project c`) hanya
 * memungut .c; selain itu .c + .cpp (deteksi otomatis lama, termasuk
 * proyek campuran). `cached` = true memakai walk cache .satria/sources.cache
 * (mode workspace), false = walkDir langsung. Satu titik aturan supaya
 * koleksi build, compdb, dan profile memakai filter yang sama.
 */
void configWalkSources(const Config *c, const char *dir, List *out, bool cached);

/*
 * configMergeUnique — append src ke dst tanpa duplikat (perbandingan
 * mengabaikan '-' di depan, jadi "Wall" == "-Wall"). Dipakai merge suffix
 * flags/library/headers/defines (design/flags.md §3: dedup otomatis);
 * publik agar merge suffix compiler di compile.c bisa memakainya.
 */
void configMergeUnique(List *dst, const List *src);

/*
 * configApplyCompilerSuffix — gabungkan <properti>.gcc/.clang/.cl ke nilai
 * final setelah cc terpilih (design/flags.md). Idempotent (ccSuffixDone).
 * Dipanggil resolveCompiler(); publik agar dipanggil dari compile.c.
 */
void configApplyCompilerSuffix(Config *c);

/* ============ API internal antar-file modul config (semula static) ============
   Definisi di config.c; dipakai config_apply.c (parser & penerapan). */

/* Append entri comma-list (`a, b, c`) ke list tujuan tanpa duplikat. */
void addCommaList(List *dst, const char *value);
/* Target suffix platform/compiler dari nama entri (`linux.gcc` -> ...). */
int sfxTarget(const char *name);

/* ---- --dev (mode pengembangan) ----
 * `satria --dev` [dan `satria -w --dev`]: section release pada WsBuildfile
 * dan pack.* pada Buildfile DIABAIKAN untuk run ini — build hanya compile +
 * link, tanpa tarball/deb/checksum. Dipakai mengukur biaya compile+link
 * saat mengembangkan, tanpa biaya release yang stabil tapi mahal. Flag
 * sifatnya per-run: tidak disentuh state .satria, tidak mengubah Buildfile.
 * Disebar lewat global (bukan param Config) karena dibaca di tiga titik
 * yang tidak menerima Config run ini: fase release workspace (wsRunCore),
 * fase pack proyek binary (cmdsPackAfterBinary), dan proyek kemasan murni
 * (cmdsPackOnlyProject) — pola sama dengan wsModeSet/wsModeActive. */
void cliDevSet(bool on);
bool cliDevActive(void);

/* ---- override release single-project (`satria release -- key=value`) ----
 * Seperti workspace, pasangan key=value menimpa setting release.* hanya
 * untuk run ini dan tidak ditulis ke cache/Buildfile. Disimpan sebagai
 * string milik Bootstrap (bebas setelah run). */
void cliReleaseOverrideSet(const char *sel);
const char *cliReleaseOverride(void);
/* ---- mode perintah release single-project ----
 * `satria release` selalu berjalan di foreground: artefak paket adalah
 * hasil perintah itu sendiri, jadi menjalankannya sebagai child background
 * (Buildfile `background = true`) akan menelan satu-satunya balasan dan
 * mengembalikan rc 0 sebelum pekerjaan selesai. */
void cliReleaseCmdSet(bool on);
bool cliReleaseCmdActive(void);
/* Isi default release single-project: artefak binary + library bila
 * release.files tidak disebut, lalu name/version/output/deb prefix.
 * Dipanggil configFinalize (section release.* ada) dan jalur override CLI. */
void configReleaseDefaults(Config *c);

#endif /* SATRIA_V0_1_0_CONFIG_H */
