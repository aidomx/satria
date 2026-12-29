/*
 * cmds_passfinish — ekor pass build: fase library workspace (libOnly),
 * keputusan link, link command, pack, dan summary.
 * Badan dipindah apa adanya dari pass build lama (commands.c);
 * state dibuka dari CmdsPassTail sehingga logika tidak berubah.
 * Dipisah dari commands.c (audit refactor: berkas kandidat >600 baris).
 */
#include "../commands.h"
#include "../cache/artifact.h"
#include "../log/build_log.h"
#include "../log/build_report.h"
#include "../log/report_blob.h"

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

#include "../cmdhelp.h"
#include "../background.h"
#include "../startup.h"
#include "cmds_internal.h"
#include "../compdb.h"
#include "../compile.h"
#include "../config.h"
#include "../deps.h"
#include "../embed.h"
#include "../pack/pack.h"
#include "../portability.h"
#include "../prof/prof.h"
#include "../uses/workspace.h"
#include "../util.h"

/* Driver di Windows menambahkan ".exe" sendiri (cl dan gcc/ld), jadi path
   yang diminta Buildfile belum tentu sama dengan file hasil link. State no-op
   mencatat path output APA ADANYA: menyimpan path tanpa ".exe" membuat
   fastStampNsSize gagal ("stamp target gagal"), save dibatalkan, dan run
   berikutnya selalu rebuild. Sebelum perbaikan ini, no-op pertama sesudah
   cold build di Windows tidak pernah HIT (object dikompilasi ulang sekali
   lagi) karena file target baru ada SETELAH link. Panggil sekali sebelum
   keputusan link (target lama sudah ada) dan sekali sesudah link sukses. */
static void resolveLinkTarget(char *target, size_t cap) {
#ifdef _WIN32
  if (fsFileExists(target)) return;
  char withExe[SATRIA_MAX_PATH * 2 + 16];
  snprintf(withExe, sizeof(withExe), "%s.exe", target);
  if (fsFileExists(withExe) && strlen(withExe) < cap)
    memcpy(target, withExe, strlen(withExe) + 1);
#else
  (void)target;
  (void)cap;
#endif
}

int cmdsBuildPassFinish(CmdsPassTail *t) {
  /* "Ada kompilasi" (audit 4/11 item 1): dicatat di kedua jalur (library
     dan link) — diwarisi anak fork lalu distaging ke induk lewat
     ws-verdict-* (runners/parallel.c); save-walk memakainya. */
  wsPhaseCompiledSet(t->compiled > 0);
  /* Buka konteks serah dari cmds_pass.c — nama lokal dipertahankan agar
     badan di bawah bisa dipindah verbatim. */
  Config c = t->c;
  const char *buildfilePath = t->buildfilePath;
  bool libOnly = t->libOnly;
  List srcs = t->srcs;
  StatPlan plan = t->plan;
  struct DepCache *deps = t->deps;
  List pending = t->pending;
  char *inc = t->inc;
  char *wf = t->wf;
  char obj[SATRIA_MAX_PATH];
  memcpy(obj, t->obj, sizeof(obj));
  CmdsBuildFingerprint currentFp = t->currentFp;
  int compiled = t->compiled;
  int skipped = t->skipped;
  int warnings = t->warnings;
  bool objectsChanged = t->objectsChanged;
  bool sourceSetChanged = t->sourceSetChanged;
  bool linkConfigChanged = t->linkConfigChanged;
  int64_t maxObjM = t->maxObjM;
  bool anyObjMissing = t->anyObjMissing;
  /* Fase library workspace (pass 1 dari cmdBuildEx, lihat commands.h):
     kemas lib<name>.a/.so dari object milik proyek ini lalu berhenti —
     link binary ditunda ke fase normal (pass 2) agar proyek yang saling
     memakai library lintas-proyek bisa link setelah SEMUA library ada.
     Library ber-path proyek lain (mis. ../ruka/lib/libruka.a) tidak
     disertakan pada link .so: .a proyek lain belum tentu ada di titik ini
     dan shared library memang tidak perlu inline-kan kode proyek lain. */
  if (libOnly) {
    /* Fase library workspace: .so ditunda ke fase binary supaya link-nya
       menindih link binary (lihat cmds_internal.h). Proyek tanpa binary
       (kemasan) tetap membangun .so di sini — fase binary melewatinya. */
    cmdsLibraryDeferShared(wsModeActive() && c.binary);
    bool libOk = cmdsBuildLibraryEx2(&c, &srcs, false, sourceSetChanged);
    if (!libOk) {
      cmdsLibraryDeferShared(false);
      free(inc);
      free(wf);
      depsFree(deps);
      return 1;
    }
    profMark("libs");
    if (depsSnapshotIncomplete(deps)) {
      for (int i = 0; i < srcs.count; i++)
        depsRecordUpdate(deps, srcs.items[i]);
    } else if (compiled > 0) {
      for (int i = 0; i < pending.count; i++)
        depsRecordUpdate(deps, pending.items[i]);
    }
    profMark("deps-rec");  /* profil: rekam snapshot hash sumber */
    depsSave(deps);
    profMark("deps-save"); /* profil: tulis deps.cache */
    if (wsModeActive()) wsFastStateSave(deps, &c, &srcs, "", buildfilePath, true);
    profMark("fs-save");   /* profil: tulis fast-state + stamp fase */
    depsFree(deps);
    wsPhaseObjectChangeSet(objectsChanged);
    /* libOnly=true: commit hash compile saja — sources/link diserahkan ke
       pass binary supaya source set/link config berubah tetap terdeteksi
       di pass yang sama (lihat cmdsFingerprintSave). */
    cmdsFingerprintSave(&currentFp, libOnly);
    /* State fase library (miniws): no-op pass 1 berikutnya dilewati total.
       target "" = proyek tanpa library — direkam sebagai "-". */
    if (!wsModeActive()) cmdsFastStateSave(&c, &srcs, "", buildfilePath, true);
    /* Library & hitungan masuk Build Report (design/build_report.md). */
    buildReportProjectCounts(compiled, skipped, warnings);
    cmdsLibraryDeferShared(false);
    free(inc);
    free(wf);
    profReport();
    return 0;
  }

  /* link: hanya jalankan linker bila target belum ada atau salah satu
     input object lebih baru daripada target. Gunakan nanosecond mtime agar
     keputusan incremental tidak kehilangan perubahan yang terjadi dalam
     detik yang sama. */
  /* Sisa 8 byte disediakan untuk sufiks ".exe": target selalu memuat path
     final yang utuh, bukan path yang kehilangan sufiksnya. */
  char target[SATRIA_MAX_PATH * 2 + 8];
  snprintf(target, sizeof(target) - 8, "%s/%s", c.outBinaryDir, c.outBinaryName);
  resolveLinkTarget(target, sizeof(target));

  bool phaseObjectsChanged = false;
  bool phaseObjectVerdict = compiled == 0 && wsPhaseObjectChangeGet(&phaseObjectsChanged);
  bool linkNeeded = linkConfigChanged || sourceSetChanged || objectsChanged ||
                    (phaseObjectVerdict && phaseObjectsChanged);
  /* Satu stat untuk ada/tidak (file, bukan direktori) + mtime target:
     pola fsFileExists lalu fsMTimeNs membayar dua stat untuk path yang sama
     pada jalur no-op/leaf yang paling sering. */
  int64_t targetMtime = -1;
  if (!linkNeeded) {
    bool targetIsDir = false;
    if (!fsStatDirMTimeNs(target, &targetIsDir, &targetMtime) || targetIsDir)
      linkNeeded = true;
  }
  if (!linkNeeded) {
    if (targetMtime < 0) {
      linkNeeded = true;
    } else {
      if ((compiled > 0 && !objectsChanged) || (phaseObjectVerdict && !phaseObjectsChanged)) {
        /* Object pass ini atau library pass sebelumnya boleh saja menulis
           ulang object, tetapi byte hasilnya identik. Mtime baru bukan input
           linker baru, jadi jangan relink hanya karena timestamp. */
      } else if (compiled == 0 && !anyObjMissing) {
        /* Tidak ada object yang ditulis ulang sejak fase 1: mtime yang sudah
           dikumpulkan masih berlaku — nol stat tambahan pada build no-op. */
        if (maxObjM > targetMtime) linkNeeded = true;
      } else {
        for (int i = 0; i < srcs.count && !linkNeeded; i++) {
          if (!objectPathFor(&c, srcs.items[i], obj, sizeof(obj))) continue;
          int64_t objectMtime = fsMTimeNs(obj); /* sesudah compile: langsung, bukan memo */
          if (objectMtime < 0 || objectMtime > targetMtime) linkNeeded = true;
        }
      }

      /* Library lintas-proyek (cdeps -> `library = <dep>/lib/x.a`) adalah input
         link nyata: perubahan isi .a proyek lain harus me-relink binary ini,
         meski object milik proyek sendiri tidak berubah. Tanpa ini bin/bade
         menyimpan salinan basi kode core — audit ws-benchmark 2026-10-15. */
      for (int i = 0; i < c.libraries.count && !linkNeeded; i++) {
        const char *lib = c.libraries.items[i];
        if (!strchr(lib, '/') && !strchr(lib, '\\')) continue; /* bentuk -l: bukan path */
        int64_t libM = fsMTimeNs(lib);
        if (libM < 0 || libM > targetMtime) linkNeeded = true;
      }
    }
  }

  if (!linkNeeded) {
    /* Baris live ini dipertahankan oleh desain §7 ("Linking: ... (up-to-date)
       dicetak"); status `cached` dicatat terpisah pada Build Report. */
    // printf("%s Linking : %s (up-to-date)\n", repPrefix(), target);
    /* Library bisa jadi masih perlu dibangun (baru diaktifkan di
       Buildfile / terhapus manual) meski binary sudah up-to-date. */
    if (c.libRequested && !cmdsBuildLibraryEx2(&c, &srcs, true, sourceSetChanged)) {
      free(inc);
      free(wf);
      return 1;
    }
    free(inc);
    free(wf);
    profReport();
    /* Build sukses: rekam snapshot hash source + dependensi agar build
       berikutnya bisa membedakan `touch` (isi sama) dari perubahan konten.
       No-op murni (tidak ada kompilasi, tidak ada yang berubah sejak rekam
       terakhir) melewatinya — DFS + ribuan snapshotSet murni CPU sia-sia
       pada project besar. depsSave tetap dipanggil: verifikasi konten
       (kasus touch) memperbarui mtime snapshot, dan depsSave sendiri murah
       bila tidak ada yang berubah. */
    if (depsSnapshotIncomplete(deps)) {
      for (int i = 0; i < srcs.count; i++)
        depsRecordUpdate(deps, srcs.items[i]);
    } else if (compiled > 0) {
      for (int i = 0; i < pending.count; i++)
        depsRecordUpdate(deps, pending.items[i]);
    }
    profMark("deps-rec");  /* profil: rekam snapshot hash sumber */
    depsSave(deps);
    profMark("deps-save"); /* profil: tulis deps.cache */
    if (wsModeActive()) wsFastStateSave(deps, &c, &srcs, target, buildfilePath, libOnly);
    profMark("fs-save");   /* profil: tulis fast-state + stamp fase */
    depsFree(deps);
    cmdsFingerprintSave(&currentFp, libOnly);
    /* Packaging (pack.*) sebelum summary; fast state disimpan di dalamnya
       bila pack sukses — gagal kemasan tidak merekam state. */
    bool fastSaved = false;
    if (!cmdsPackAfterBinary(&c, &fastSaved, &srcs, target, buildfilePath)) {
      statPlanFree(&plan);
      return 1;
    }
    /* Workspace: fase binary TIDAK mencetak hitungan (design §5 — angka fast-
       tail `0 compiled, N skipped` bukan compile pass kedua). Hitungan berasal
       dari fase library; tanpa ini runner paralel mencetak blok ganda karena
       child fork tidak mewarisi catatan hasCounts milik induk. */
    if (!wsModeActive()) buildReportProjectCounts(compiled, skipped, warnings);
    buildReportAddBinary(target, REP_CACHED, fsFileSize(target));
    if (!fastSaved && !wsModeActive()) cmdsFastStateSave(&c, &srcs, target, buildfilePath, false);
    return 0;
  }

  /* Executable ditautkan lewat arsip statis proyek bila ada. Daftar object
     langsung membuat ld membuka setiap object satu per satu; pada proyek
     besar itu jauh lebih mahal daripada membaca arsip berindeks. Arsip
     dibangun lebih dulu di sini karena pada single-project fase library
     normalnya berjalan SESUDAH link. Source yang di-exclude dari library
     (mis. main.c) tetap ditautkan sebagai object langsung. --whole-archive
     mempertahankan semantik lama: semua TU ikut, termasuk constructor yang
     tidak dirujuk simbol lain. */
  bool useStaticArchive = false;
  bool libraryBuilt = false;
  bool sharedDeferred = false;
  char staticLib[SATRIA_MAX_PATH * 2] = {0};
  if (c.libRequested && c.libStatic && !compilerIsMSVC(&c)) {
    cmdsLibStaticPath(&c, staticLib, sizeof(staticLib));
    /* Fase binary workspace: .so belum dibangun (ditunda fase library). .a
       disiapkan di sini karena dipakai link di bawah; .so dimulai setelah
       perintah link siap agar kedua proses berjalan bersamaan. */
#ifdef _WIN32
    sharedDeferred = false; /* tanpa fork: .so dibangun di fase library */
#else
    sharedDeferred = wsModeActive() && c.libShared;
#endif
    if (sharedDeferred) cmdsLibraryDeferShared(true);
    bool libOk = cmdsBuildLibraryEx2(&c, &srcs, true, sourceSetChanged);
    cmdsLibraryDeferShared(false);
    if (!libOk) {
      free(inc);
      free(wf);
      depsFree(deps);
      statPlanFree(&plan);
      return 1;
    }
    useStaticArchive = true;
    libraryBuilt = !sharedDeferred;
  }

  /* Single-project besar tanpa library pengguna: kemas object ke arsip privat
     di build dir. Linker lalu membuka satu file berurutan, bukan ribuan object;
     pada proot 2.000 object ini memangkas link dari ~9,5 dtk ke ~2,3 dtk.
     Arsip tidak dicatat sebagai artefak dan dibersihkan bersama build dir. */
#if !defined(_WIN32) && !defined(__APPLE__)
  if (!useStaticArchive && !wsModeActive() && !compilerIsMSVC(&c) &&
      srcs.count >= CMDS_LINK_ARCHIVE_MIN_SRCS) {
    snprintf(staticLib, sizeof(staticLib), "%s/.satria-link.a", c.outBuildDir);
    if (cmdsLinkArchiveBuild(&c, &srcs, staticLib)) {
      useStaticArchive = true;
    } else {
      staticLib[0] = '\0';
    }
    profMark("link-archive");
  }
#endif

  size_t n = strlen(c.cc) + strlen(c.outBinaryDir) + strlen(c.outBinaryName) + 256;
  for (int i = 0; i < srcs.count; i++)
    if (objectPathFor(&c, srcs.items[i], obj, sizeof(obj))) n += strlen(obj) + 2;
  for (int i = 0; i < c.libraries.count; i++)
    n += strlen(c.libraries.items[i]) + 8;
  n += 64 + (size_t)c.cdepsLibs.count * 24; /* link group/force_load cdeps */
  if (useStaticArchive) n += strlen(staticLib) + 64;

  char *cmd = malloc(n);
  strcpy(cmd, c.cc);
  for (int i = 0; i < srcs.count; i++) {
    /* Objek yang sudah ada di arsip tidak diulang: --whole-archive di bawah
       yang memasukkannya. Hanya source ber-exclude yang butuh object langsung. */
    if (useStaticArchive && !excludedSource(&c, srcs.items[i])) continue;
    if (!objectPathFor(&c, srcs.items[i], obj, sizeof(obj))) continue;
    strcat(cmd, " ");
    strcat(cmd, obj);
  }
  if (useStaticArchive) {
#ifdef __APPLE__
    strcat(cmd, " -Wl,-all_load ");
    strcat(cmd, staticLib);
    strcat(cmd, " -Wl,-noall_load");
#else
    strcat(cmd, " -Wl,--whole-archive ");
    strcat(cmd, staticLib);
    strcat(cmd, " -Wl,--no-whole-archive");
#endif
  }
  if (compilerIsMSVC(&c)) {
    /* MSVC: object dikumpulkan dulu, opsi linker setelah token /link.
       /OUT menentukan target; link.exe untuk EXE tanpa /LD tidak menulis
       .lib/.exp sampingan, jadi tidak perlu /IMPLIB. (Nama variabel beda
       dari `target` luar — MSVC /W4 memperingatkan shadowing, C4456.) */
    char linkTarget[SATRIA_MAX_PATH * 2];
    snprintf(linkTarget, sizeof(linkTarget), "%s/%s", c.outBinaryDir, c.outBinaryName);
    /* link.exe TIDAK menambahkan .exe pada /OUT yang tanpa ekstensi (beda dari
       MinGW gcc yang menambahkannya sendiri). Tanpa ekstensi, binary self-host
       berakhir sebagai file terpisah dari target inkremental bin/<name>.exe —
       ringkasan membaca .exe basi dan run berikutnya menautkan ulang. */
    {
      size_t ltLen = strlen(linkTarget);
      if (ltLen < 4 || strcmp(linkTarget + ltLen - 4, ".exe") != 0)
        strcat(linkTarget, ".exe");
    }
    strcat(cmd, " /link /nologo /INCREMENTAL:NO /OUT:");
    strcat(cmd, linkTarget);
    for (int i = 0; i < c.libraries.count; i++) {
      const char *lib = c.libraries.items[i];
      if (lib[0] == '-') lib++; /* -lssl -> ssl */
      if (lib[0] == 'l') lib++; /* "lssl" -> "ssl", seperti konvensi headers "I." */
      strcat(cmd, " ");
      strcat(cmd, lib);
      strcat(cmd, ".lib");
    }
  } else {
    strcat(cmd, " -o ");
    strcat(cmd, c.outBinaryDir);
    strcat(cmd, "/");
    strcat(cmd, c.outBinaryName);
    /* Driver C (compiler = gcc eksplisit) + source C++: runtime libstdc++
       harus di-link manual; driver C++ (g++/cl) sudah membawanya sendiri. */
    if (c.langCpp && !compilerIsCppDriver(&c)) strcat(cmd, " -lstdc++");
    /* Arsip cdeps bisa siklik dan saling membutuhkan; group linker (GNU/ELF)
       membuat urutan deklarasi tidak menentukan hasil link. macOS ld64 tidak
       mendukung --start-group: fallback -Wl,-force_load per arsip cdeps agar
       semua anggota dimuat dan urutan/siklus tidak menggagalkan link. MSVC
       link.exe sudah iteratif. */
#ifdef __APPLE__
    bool cdepsForce = true, canGroup = false;
#else
    bool cdepsForce = false, canGroup = !compilerIsMSVC(&c);
#endif
    bool cdepsGroup = false;
    for (int i = 0; i < c.libraries.count; i++) {
      const char *lib = c.libraries.items[i];
      bool isPath = strchr(lib, '/') || strchr(lib, '\\');
      if (cdepsForce && isPath && configIsCdepsLib(&c, lib)) {
        strcat(cmd, " -Wl,-force_load,");
        strcat(cmd, lib);
        continue;
      }
      if (canGroup && !cdepsGroup && configIsCdepsLib(&c, lib)) {
        strcat(cmd, " -Wl,--start-group");
        cdepsGroup = true;
      }
      /* "ssl" -> -lssl, "lm" -> -lm (leading 'l' sudah termasuk, seperti "I."
         di headers); entri yang sudah diawali '-' diteruskan apa adanya */
      strcat(cmd, " ");
      if (isPath) {
        /* Workspace project-library resolution may provide an explicit
           artifact path (../project/lib/libname.a). Do not turn it into
           -l../...; pass the path directly to the linker. */
        strcat(cmd, lib);
      } else {
        if (lib[0] == '-' || lib[0] == 'l')
          strcat(cmd, "-");
        else
          strcat(cmd, "-l");
        strcat(cmd, lib);
      }
    }
    if (cdepsGroup) strcat(cmd, " -Wl,--end-group");
  }

  /* Output link = <outBinaryDir>/<outBinaryName> (MSVC /OUT dan gcc -o sama).
     Di Windows exe yang masih dipakai proses lain (terkunci / discan AV) tidak
     bisa DITIMPA: linker gagal LNK1104. Exe lama dipindah ke <out>.old lebih
     dulu. Rename file yang sedang dieksekusi diizinkan di Windows. */
  /* Sisa 8 byte untuk sufiks ".exe" (lihat `target` di atas). */
  char outPath[SATRIA_MAX_PATH * 2 + 8];
  char oldPath[SATRIA_MAX_PATH * 2 + 16];
  snprintf(outPath, sizeof(outPath) - 8, "%s/%s", c.outBinaryDir, c.outBinaryName);
#ifdef _WIN32
  /* gcc/ld di Windows menambah .exe sendiri: file aktual bisa <out>.exe, dan
     itulah yang terkunci saat self-rebuild. Pilih file yang benar-benar ada. */
  if (!fsFileExists(outPath)) {
    char withExeOut[sizeof(outPath) + 4];
    snprintf(withExeOut, sizeof(withExeOut), "%s.exe", outPath);
    if (fsFileExists(withExeOut)) memcpy(outPath, withExeOut, strlen(withExeOut) + 1);
  }
#endif
  snprintf(oldPath, sizeof(oldPath), "%s.old", outPath);
  bool movedOld = false;
  if (fsFileExists(outPath)) {
    remove(oldPath); /* sisa build sebelumnya; gagal (masih terkunci) tidak fatal */
    if (rename(outPath, oldPath) != 0) {
      fprintf(stderr, "satria: tidak bisa menyiapkan %s (file dipakai proses lain?)\n", outPath);
      free(cmd);
      statPlanFree(&plan);
      return 1;
    }
    movedOld = true;
  }
  bgProgress(95, "Linking: %s/%s", c.outBinaryDir, c.outBinaryName); /* §3B */
  /* Link .so (ditunda fase library) dimulai sebelum link binary: dua proses,
     dua artefak berbeda, jadi waktu = max(.so, binary) bukan jumlahnya. */
  int sharedPid = 0;
#ifndef _WIN32
  if (sharedDeferred) sharedPid = cmdsSharedJobStart(&c, &srcs, sourceSetChanged);
#endif
  bool linked = runCmd(cmd);
  profMark("link");
  int sharedState = 1; /* 1 = up-to-date / tak ditangani di sini */
#ifndef _WIN32
  if (sharedPid > 0) sharedState = cmdsSharedJobWait(sharedPid);
#endif
  /* Diagnosa: bila link gagal, cetak perintah lengkap yang dijalankan
     (objek, /OUT, library) agar penyebabnya terlihat di log CI. */
  if (!linked) fprintf(stderr, "satria: link command: %s\n", cmd);
  free(cmd);
  if (movedOld) {
    if (linked) remove(oldPath);                       /* best effort */
    else if (!fsFileExists(outPath)) rename(oldPath, outPath); /* kembalikan exe lama */
  }
  if (sharedDeferred) {
    char sharedPath[SATRIA_MAX_PATH * 2];
    cmdsLibSharedPath(&c, sharedPath, sizeof(sharedPath));
    if (sharedPid > 0) {
      if (sharedState < 0) {
        fprintf(stderr, "satria: shared library build failed: %s\n", sharedPath);
        statPlanFree(&plan);
        return 1;
      }
      /* Catat di sini: Ex2 tidak lagi dipanggil untuk varian shared (status
         "built" tidak boleh tertimpa REP_CACHED jalur no-op). */
      buildReportAddLibrary(sharedPath,
                            sharedState == 0 ? REP_BUILT : REP_CACHED,
                            fsFileSize(sharedPath));
    } else if (sharedPid < 0) {
      /* fork gagal: bangun .so secara sinkron sebelum state sukses disimpan. */
      if (!cmdsBuildLibraryEx2(&c, &srcs, true, sourceSetChanged)) {
        statPlanFree(&plan);
        return 1;
      }
    }
  }
  /* Link sukses: target aktual (dengan ".exe" di Windows) baru ada sekarang.
     Semua pencatat sesudah titik ini — state no-op, Build Report, pack —
     memakai path yang benar-benar ada di disk. */
  if (linked) resolveLinkTarget(target, sizeof(target));

  free(inc);
  free(wf);

  if (!linked) {
    /* Semua object sudah sukses, hanya link yang gagal: simpan kemajuan agar
       build berikutnya cukup me-link ulang (tidak mengompilasi ulang object).
       Catat deps object yang valid, simpan fingerprint compile, tandai link
       belum jadi (link = 0). */
    if (depsSnapshotIncomplete(deps)) {
      for (int i = 0; i < srcs.count; i++) depsRecordUpdate(deps, srcs.items[i]);
    } else {
      for (int i = 0; i < pending.count; i++) depsRecordUpdate(deps, pending.items[i]);
    }
    depsSave(deps);
    depsFree(deps);
    CmdsBuildFingerprint partial = currentFp;
    partial.link = 0;
    cmdsFingerprintSave(&partial, false);
    fprintf(stderr, "satria: link failed\n");
    statPlanFree(&plan);
    return 1;
  }

  /* Library statis/shared dari object yang sama — object tidak dihapus.
     Bila arsip sudah dibangun sebelum link, pemanggilan ini hanya mencatat
     artefak yang up-to-date. */
  if (!libraryBuilt && !cmdsBuildLibraryEx2(&c, &srcs, true, sourceSetChanged)) {
    statPlanFree(&plan);
    return 1;
  }

  /* Build sukses: rekam snapshot hash (lihat jalur up-to-date di atas). */
  if (depsSnapshotIncomplete(deps)) {
    for (int i = 0; i < srcs.count; i++)
      depsRecordUpdate(deps, srcs.items[i]);
  } else if (compiled > 0) {
    for (int i = 0; i < pending.count; i++)
      depsRecordUpdate(deps, pending.items[i]);
  }
  profMark("deps-rec");  /* profil: rekam snapshot hash sumber */
  depsSave(deps);
  profMark("deps-save"); /* profil: tulis deps.cache */
  if (wsModeActive()) wsFastStateSave(deps, &c, &srcs, target, buildfilePath, libOnly);
  profMark("fs-save");   /* profil: tulis fast-state + stamp fase */
  depsFree(deps);
  cmdsFingerprintSave(&currentFp, libOnly);

  /* Packaging (pack.*) setelah link & state — lihat jalur up-to-date. */
  bool fastSaved = false;
  if (!cmdsPackAfterBinary(&c, &fastSaved, &srcs, target, buildfilePath)) {
    statPlanFree(&plan);
    return 1;
  }

  /* Lihat catatan jalur up-to-date: fase binary workspace tidak mengulang
     hitungan fase library. */
  if (!wsModeActive()) buildReportProjectCounts(compiled, skipped, warnings);
  buildReportAddBinary(target, REP_LINKED, fsFileSize(target));
  if (!fastSaved && !wsModeActive()) cmdsFastStateSave(&c, &srcs, target, buildfilePath, false);
  profMark("fast-save");
  profReport();
  statPlanFree(&plan);
  return 0;
}
