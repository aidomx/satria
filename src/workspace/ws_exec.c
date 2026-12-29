/* ws_exec.c — Eksekusi satu proyek dari root workspace (build/clean, archive-only).
 * Bagian dari modul workspace (src/workspace/). Lihat ws_internal.h.
 */
#include "ws_internal.h"
#include "../log/build_report.h" /* blok # Execution (design/build_report.md) */
#include "../prof/prof.h" /* profMark: audit overhead */
#include "../background.h" /* bgProgress: progres watcher (design/background.md) */


/* DELETE source: orphan compiler outputs kini dipangkas di dalam pass
 * (cmds_pass.c: wsPruneOrphanSources) memakai daftar sumber SEGAR hasil
 * koleksi — tanpa membuka satu pun file .d (audit 30/10: versi lama di sini
 * membaca baris pertama tiap .d = 10.003 fopen+read per build di workspace
 * 10k objek, dan lagipula memakai daftar sumber yang belum ter-scan).
 * Prune tetap HANYA fase library proyek non-arsip — syarat identik dengan
 * pemanggilan lama di bawah. */

/* true bila proyek menonaktifkan binary (output.binary = false): proyek
   seperti ini hanya boleh berjalan di fase library/arsip, bukan fase link
   binary. */
bool wsProjectBinaryDisabled(const WsProject *p) {
  for (int i = 0; i < p->lines.count; i++)
    if (strcmp(p->lines.items[i], "output.binary = false") == 0) return true;
  return false;
}

/* true bila proyek kemasan murni: output.binary = false + archive.* tanpa
   permintaan library. Proyek library-only (output.binary = false +
   output.libraryName/libraryStatic/libraryShared) BUKAN archive-only —
   ia tetap mengompilasi source dan menghasilkan lib<name>.a/.so. */
bool wsProjectArchiveOnly(const WsProject *p) {
  if (!wsProjectBinaryDisabled(p)) return false;
  bool archiveCfg = false, library = false;
  for (int i = 0; i < p->lines.count; i++) {
    const char *ln = p->lines.items[i];
    if (strncmp(ln, "archive.", 8) == 0 && ln[8]) archiveCfg = true;
    else if (strncmp(ln, "output.libraryName = ", 21) == 0) library = true;
    else if (strcmp(ln, "output.libraryStatic = true") == 0) library = true;
    else if (strcmp(ln, "output.libraryShared = true") == 0) library = true;
  }
  return archiveCfg && !library;
}
/*
 * Jalankan SATU proyek dari root workspace — pengganti wsExecOne (yang
 * dulu chdir ke root proyek lalu memanggil cmdBuildEx; keduanya kini
 * dilarang design/workspace_v1.md):
 *   cmd "clean" -> Config in-memory (wsBuildConfig) + cmdsCleanRun;
 *   cmd "build" -> label pass -> fast-state -> wsBuildConfig ->
 *                  resolveCompiler -> cmdsBuildPassCompile + cmdsLinkPass.
 * State per proyek ditandai cmdsStateSetWsProject (.satria/workspace/<n>.*).
 */
int wsRunProject(const WsModel *m, const char *name, const char *cmd, int jobs,
                        bool libOnly, bool compileOnly) {
  int idx = wsFindProject(m, name);
  if (idx < 0) return 1;
  const WsProject *p = &m->projects[idx];
  if (!p->root[0]) return 1;

  cmdsStateSetWsProject(name);
  /* Memo stat dipakai lintas proyek seperti jalur non-plan; penulisan output
     membuang entri terkait lewat cmdsStatMemoForget. Rencana tidak lagi
     mengosongkan memo setelah proyek pertama membangun: reset total memaksa
     stat ulang 10k input dan membuat edit kecil lebih lambat dari non-plan. */

  if (strcmp(cmd, "clean") == 0) {
    Config c;
    bool touched = false;
    int rc = wsBuildConfig(m, idx, &c) ? cmdsCleanRunEx(&c, &touched) : 1;
    if (touched) wsCleanTouched = true;
    cmdsStateSetWsProject("");
    return rc;
  }

  /* Rencana scheduler (P4): verifikasi read-only bahwa proyek ini memang bagian
     rencana fase yang sedang dieksekusi. Nilai kembali tidak mengubah
     keputusan build. */
  wsPlanAdmit(name, libOnly);

  /* Label fase: proyek kemasan (output.binary = false) fase 1-nya ARSIP.
     Format lama `| Project :` / `| Fase :` diganti blok `# Execution` +
     `> Nama` (design/build_report.md): fase library mencetak `> Nama` +
     compile line; fase binary meng-upsert (tanpa cetak ulang). */
  const char *passLabel = "binary";
  if (libOnly) passLabel = wsProjectArchiveOnly(p) ? "archive" : "library";
  bgProgress(1, "Project: %s (%s)", name, passLabel); /* watcher §3B */

  /* Reuse the phase configuration for the build: Config disusun sekali di sini
   * dan dipakai sampai pass berjalan. Prune .d orphan TIDAK lagi di sini —
   * dipindah ke bawah, setelah gerbang fast-state (lihat catatan di sana).
   * Previously a cache miss constructed the same Config twice. */
  Config c = {0};
  bool configReady = false;
  profMark("cfg-pre"); /* profil: sebelum perakitan Config */
  if (!wsProjectArchiveOnly(p)) {
    if (!wsBuildConfig(m, idx, &c)) {
      cmdsStateSetWsProject("");
      return 1;
    }
    configReady = true;
    profMark("cfg-build"); /* profil: perakitan Config murni (tanpa prune) */
  }
  profMark("ws-config"); /* profil: perakitan Config (prune pindah setelah gate) */

  /* Fast no-op per fase — padanan bagian atas cmdBuildEx. Label META
     stabil per proyek (file sintesis sudah tidak ada; label lama berupa
     path .Buildfile gagal validasi -> rebuild penuh sekali saat migrasi). */
  /* Label META memuat bahasa efektif: `use workspace c` <-> `cpp` bukan
     perubahan file sumber atau output, jadi tanpa tag ini fast-state tetap
     "valid" dan kompilasi C/C++ tidak pernah diulang (std & driver berubah). */
  WsLang langEff = wsProjectLang(m, idx);
  const char *langTag = langEff == WS_LANG_C ? "c" : langEff == WS_LANG_CPP ? "cpp" : "hybrid";
  char bfLabel[WS_NAME_LEN + 48];
  const char *wsf = workspaceFileName();
  if (!wsf) wsf = SATRIA_FILENAME;
  snprintf(bfLabel, sizeof(bfLabel), "%s:%s:%s", wsf, name, langTag);
  int planVerdict = wsPlanFastConsume(name, libOnly);
  bool fastHit = planVerdict == 1;
  if (planVerdict < 0) fastHit = wsFastStateValid(bfLabel, libOnly);
  if (fastHit) {
    wsLogFastOk[idx] = true;
    /* Artefak cached proyek fast-hit: catat ke # Execution summary (design §2)
       hanya bila path output bisa diresolusi dari config. Tanpa blok # Execution
       (tidak ada aktivitas compile). */
    if (buildReportActive() && configReady) {
      if (libOnly) {
        if (c.libRequested) {
          char lp[SATRIA_MAX_PATH * 2];
          if (c.libStatic) {
            cmdsLibStaticPath(&c, lp, sizeof(lp));
            buildReportAddLibrary(lp, REP_CACHED, fsFileSize(lp));
          }
          if (c.libShared) {
            cmdsLibSharedPath(&c, lp, sizeof(lp));
            buildReportAddLibrary(lp, REP_CACHED, fsFileSize(lp));
          }
        }
      } else if (c.binary) {
        char target[SATRIA_MAX_PATH * 2];
        snprintf(target, sizeof(target), "%s/%s", c.outBinaryDir, c.outBinaryName);
        buildReportAddBinary(target, REP_CACHED, fsFileSize(target));
      }
    }
    /* Fast-state valid = pasti tanpa kompilasi (audit 4/11 item 1): tabel
       compiled perlu entri eksplisit false — proyek ini tidak melalui
       pass finish yang menjadi penulis normal tabel. */
    wsPhaseCompiledSet(false);
    cmdsStateSetWsProject("");
    return 0;
  }
  /* Plan miss sudah diverifikasi scheduler; hit basi memakai fallback di atas. */
  wsPlanNoteBuilt(name);
  profMark("ws-faststate"); /* profil: validasi fast-state per fase */

  if ((!configReady && !wsBuildConfig(m, idx, &c)) || !resolveCompiler(&c)) {
    cmdsStateSetWsProject("");
    return 1;
  }
  profMark("ws-resolvecc"); /* profil: resolveCompiler (probe compiler) */

  /* Prune .d orphan tidak lagi di sini: pindah ke pass compile sesudah
     koleksi sumber (lihat catatan di atas file ini). */
  procSetForeground(jobs > 1 ? false : c.foreground);

  /* pack.* diabaikan (v1): proyek tanpa arsip, tanpa library, dan tanpa
     binary = tidak ada target build — lewati, jangan gagalkan seluruh run. */
  if (!c.binary && c.embCount == 0 && !c.libRequested) {
    printf("%s Skipped : tanpa target build (pack.* diabaikan)\n", repPrefix());
    /* Tanpa target = tanpa kompilasi (audit 4/11 item 1). */
    wsPhaseCompiledSet(false);
    cmdsStateSetWsProject("");
    return 0;
  }

  /* Blok # Execution: cetak `> Nama` utk proyek ini (baru -> cetak; fase
     binary -> upsert tanpa cetak ulang). Setelah seluruh jalur awal kembali
     (fast-state / skip) agar proyek tanpa aktivitas compile tidak memblok.
     Proyek ARSIP-ONLY dilewati: tercatat pada bagian # Archive (step 2),
     bukan sebagai blok proyek di # Execution (design §5/§7). */
  if (buildReportActive() && !wsProjectArchiveOnly(p)) buildReportProject(name);

  /* Dua pass eksplisit: compile lalu link. Fase library selesai di compile;
     proyek binary menyerahkan tail ke pass link sebelum state/finalisasi. */
  CmdsPassTail *tail = NULL;
  int rc = cmdsBuildPassCompile(jobs, c, bfLabel, libOnly, &tail);
  if (rc == 0 && tail) {
    if (compileOnly) cmdsBuildPassDiscard(tail);
    else rc = cmdsLinkPass(tail);
  }
  if (rc != 0) cmdsStatMemoReset(); /* build gagal: output mungkin berubah sebagian */
  cmdsStateSetWsProject("");
  return rc;
}
