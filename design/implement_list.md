# Implement design list

Berikut daftar design yang telah diimplementasikan dan statusnya terhadap kode
aktif (`src/`). Rujukan bukti berupa berkas source dan tes yang benar-benar ada.

## ✅ Implemented

- [startup.md](startup.md) — skeleton `.satria` sekali clean cold, fase startup
  (`* discovery / resolving / indexing / preparing`), `startup.state`.
  Bukti: `src/startup.c`, `src/workspace/ws_startup.c`, `src/background.c`;
  rekaman startup diuji `tests/unit/common/background.sh`.
- No-op skala besar: output `build/` lewat `readdir` per direktori dan stat
  source paralel (maks. 8 child POSIX) di `src/workspace/ws_cache_noop.c`.
  Pada workspace 5000 source/proyek di PRoot, no-op ~15,1 -> ~2,6 dtk.
- [startup-audit.md](startup-audit.md) — audit trail verifikasi startup (selesai;
  temuan sudah masuk desain/source).
- [background.md](background.md) — `background = true`: spawn (§2), `watch`
  replay+progres+summary (§3), PID/status/log/artefak (§4), gate clean (§4.4).
  Bukti: `src/background.c`; `tests/unit/common/background.sh` (miniws 39/0).
- [build_report.md](build_report.md) — format `# Execution`/`# Summary` +
  fallback no-op lama + `report.blob` replay; banner `* Release :` dihapus
  (off-spec); header menampilkan `Cores` (core aktif + jobs) dan output
  paralel paksa `SATRIA_WS_PAR` dicetak per proyek selesai. Bukti:
  `src/log/report_blob.c`, `src/log/build_report.c`,
  `src/workspace/ws_exec.c`, `src/cmds/cmds_pass.c`,
  `src/runners/parallel.c`; 11 tes teks keluaran disesuaikan.
- [workspace.md](workspace.md) — `WsBuildfile` (nama resmi tanpa ekstensi;
  `Buildfile.ws`/`Buildfile.workspace` masih dibaca dengan peringatan
  deprecasi), build selektif `-w <nama>`, `--with-cdeps` (closure cdeps
  opt-in), gerbang no-op global + CompDB merged, release close. Bukti:
  `src/workspace/*` (`ws_startup`, `ws_exec`, `ws_cache_save`, `ws_lang`,
  compdb), `workspaceFileName` di `workspace.c`; tes
  `workspace_selective_target`, `selective_noop_full`, `router_noop`,
  `wsbuildfile_legacy`.
- [buildfile.md](buildfile.md) — semantik dua format, alias (`projects.core as
  core`, `core.library as corelib`), pemilihan bahasa `use project c|cpp|c++`
  (menghentikan walk `.cpp` di proyek C murni, termasuk di `WsBuildfile`),
  cache konfigurasi. Bukti: `src/config.c`, `src/config_apply.c`,
  `src/workspace/ws_lang.c`. Tes: `semantic_header_workspace`, `legacy_sweep`.
- [flags.md](flags.md) — `flags = MMD, MP`, suffix platform/compiler untuk
  flags/library/headers/defines/std. Bukti: `src/config_apply.c`; tes
  `opts_sources_sync`.
- [compile.md](compile.md) — mode ad-hoc `-o`/`-b`/`-F` (compile + link tanpa
  config, tanpa state `.satria`), `-jN` paralel, quick.conf via `-F`; fase
  compile/link/library dengan `compileLibraryOne` dan runner paralel. Bukti:
  `src/adhoc.c`, `src/bootstrap.c`, `src/cmds/cmds_build.c`,
  `src/cmds/cmds_pass*.c`, `src/runners/parallel.c`; perilaku ad-hoc
  diverifikasi manual (design/compile.md §3.1) — belum ada tes unit khusus.
- [compile.md](compile.md) — **anggota arsip statis unik**: nama anggota
  memakai basename object, sehingga object dengan basename sama di-staging
  (`<tag>_<nama>.o`) sebelum `ar rcs`; arsip lama dibuang saat rebuild dan isi
  arsip diverifikasi (`ar t`) ketika staging terjadi, sehingga arsip dobel/basi
  dari build lama menyembuhkan diri. Update inkremental (`ar rcs` hanya object
  yang berubah) dipakai bila set sumber tetap; link `.so` memakai arsip statis
  (`--whole-archive`/`-force_load`) agar tidak membuka ribuan object langsung.
  **Update inkremental tanpa `ar` (GNU/ELF)**: arsip ditulis ulang dengan
  menyalin blok anggota tetap apa adanya dan membangun ulang armap dari
  indeks lama + `nm` object yang berubah; armap ganda/rusak, MSVC, macOS, atau
  objek LTO memakai `ar rcs` seperti biasa.
  Bukti: `src/cmds/cmds_lib.c` (`objsStageCollisions`, `objMemberName`,
  `archiveMembersMatch`, `arRewriteIndexed`, `cmdsBuildLibraryEx2`); profil
  5001 object/proot: `ar` 74,8 s -> 16,5 s (update 1 object 13,4 s -> 0,2 s),
  `.so` 58,8 s -> 4,9 s.
- [startup.md](startup.md) § Optimasi editrel single-project — **arsip link privat single-project (POSIX/ELF)**: bila 
  executable memakai >= 512 source tanpa library pengguna, object dikemas ke
  `build/.satria-link.a` dan linker memakai `--whole-archive`. Arsip ditulis
  tanpa `ar` eksternal (header ar polos, tanpa symbol table), dengan manifest
  `.list` dan update inkremental: arsip lama di-mmap, hanya anggota yang
  object-nya lebih baru dari arsip yang ditulis ulang; set sumber berubah/arsip
  rusak -> bangun penuh. Gagal menulis arsip -> fallback daftar object langsung.
  Bukti: `cmdsLinkArchiveBuild` di `src/cmds/cmds_lib.c`, dipanggil dari
  `src/cmds/cmds_passfinish.c`; editrel 2.000 source/proot: link ~9,5 -> ~2,1
  dtk, tulis arsip inkremental ~40 ms, median total 13,1 -> 6,9 dtk.
- [embedded.md](embedded.md) — codegen sebagai satu-satunya mekanisme
  (`embedded.c/.h`, `getEmbed`, tabel), makro kompat `EMBED_*`, no-op
  content-based. Bukti: `src/embed*.c`; tes `embed_getembed` (common,
  PRECONDITION bila fixture tanpa embed) + `embed_stamp_skip`.
- [trace.md](trace.md) — trace build + `tracer.src`/`tracer_src.h` sync.
  Bukti: `src/trace.c`, `src/trace/`, `src/trace/tracer_gen.c`; tes
  `trace_summary`, `trace_src_sync`.
- [fast-state.md](fast-state.md) — state valid = no-op tanpa re-hash penuh;
  header eksternal tepat. Bukti: `src/cmds/cmds_fast.c`,
  `src/cmds/cmds_wsstate.c`; tes `faststate_external_header`.
- [packaging.md](packaging.md) — `pack.*` tarball+`.deb`+checksum;
  `pack.optimize` dua langkah tar→gzip-1 level FASTEST. Bukti:
  `src/pack/pack.c`; CI MSVC smoke lulus; `format = deb` MENAMBAHKAN `.deb`.
- [release.md](release.md) — `release.format = deb` tambah `.deb` (tarball
  tetap), `release.optimize`, dan **`--dev`**: fase release/pack diabaikan satu
  run tanpa menyentuh state (ditolak bersama `release`/selektor `--`). Bukti:
  `src/workspace/ws_release.c`, `src/bootstrap.c`, `src/satria.c`,
  `src/cmds/cmds_lib.c`; docs `docs/guide/releases.md`,
  `docs/reference/cli.md` §Dev mode.
- [profile.md](profile.md) — profil eksekusi build (phases/mono ms). Bukti:
  `src/profile.c`, `src/prof/`, `src/prof_sandbox.c`, `src/prof_steps.c`.
- [interactive_init.md](interactive_init.md) — `satria init -p` scaffold
  interaktif (termasuk pilihan bahasa c/cpp). Bukti: `src/commands.c`
  (`askLine`, pre-cek overwrite), `src/commands.h`.
- [cli.md](cli.md) — tabel perintah + bantuan `cmd.txt` (`SATRIA_CMD` sumber
  truth urutan pertama), `satria test` delegasi runner. Bukti:
  `src/cmdhelp.c`, `src/cmd.txt`, `src/test.c`; tes `cmdhelp_crlf`.
- [diagnostics.md](diagnostics.md) — NO_COLOR (standar no-color.org) + warna
  TTY + pola warning MSVC `warning C<n>:`. Bukti: `src/commands.c`.
- [convert.md](convert.md) — konversi Ninja/Makefile (`-xf`/`-xcf`). Bukti:
  `src/nc/nc_convert.c`, `src/make/mk_convert.c`, `src/makeconv.h`,
  `src/ninjaconv.h`; tes `legacy_sweep`.
- [cdeps_group.md](cdeps_group.md) — cdeps flag/idx-group, tolak key tak
  dikenal. Bukti: `src/deps/`; tes `cdeps_flag`, `cdeps_group`,
  `cdeps_key_reject` (*klasifikasi [cold] sementara — tunggu tinjauan, lihat
  `classes.conf`*).
- [packaging CI](../.github/workflows/tests-manual.yml) — workflow manual
  Windows/MSVC: bootstrap→self-host→unit suite→smoke `pack.optimize`.

## 📝 Rancangan

- [hybrid.md](hybrid.md) — rancangan multibahasa per sumber dalam satu proyek
  (`lang = c, cpp`, `compiler`, `std` per bahasa). Belum diimplementasikan.

## 🔶 Implement sebagian

- [unit_test.md](unit_test.md) — runner `scripts/unit.sh` (konsumen tipis
  `scripts/unit_dev.sh`): scope v1 lengkap per bagian 2–6, 7, 8, 10-11 + `-t`
  seleksi + §9 watcher `-w` (pemantau read-only atas staging, bukan pemicu
  run). `satria test <target>` men-delegasikan ke runner. Interactive
  configuration (mantan §7) dihapus dari design. Tabel status lengkap:
  unit_test.md §13; ringkasan pemakaian di `docs/reference/unit-test.md`.
- [unit_test_dsl.md](unit_test_dsl.md) — DSL `.test` M0–M3 selesai
  (`tests/unit/lib/dsl.sh`, `scripts/lib/parser.sh`, 38 berkas `.test`/`.t`,
  kit konforman `tests/unit/dsl/`); M4 (port parser/evaluator/runner ke C di
  dalam satria) belum dimulai.
- [bench_ws_output.md](bench_ws_output.md) — `bench/run.sh`+`jobs.sh`+
  `scale-build.sh` ada; format keluaran ws belum sepenuhnya mengikat design.

## ❓ Perlu verifikasi pemilik

- [architecture.md](architecture.md) — dokumen peta; kesesuaian bagian
  "lingkungan khusus" (Windows/MSVC/jalur tanpa `.d`) belum diaudit ulang
  pasca reshuffle runner.

## Catatan status pengujian tim

- miniws (runner stabil, 31 tes): **PASS=371 FAIL=0 PRE=0** (ukur terakhir di
  host Linux, termasuk `report_artifact`, `p_meta_noop`, `cache_noop`, dan
  `wsbuildfile_legacy`).
- complexws (runner stabil, 31 tes): **PASS=371 FAIL=0 PRE=0** (ukur terakhir
  di host Linux, termasuk `wsbuildfile_legacy`).
- rupaws: `background.sh` 39/39 pasca fix **fixture staged bersih** (`$FIX` di
  runner — akar: `tests/rupaws/.satria/startup.state` menyebabkan
  coldStart=false); suite penuh belum dijalankan lagi (berat — vendor ke
  CI/opsi `-t`).
- `-j` tiga lapis: runner `-j N` → `UNIT_JOBS`; tes `-j${UNIT_JOBS:-2}`
  (fallback 2); binary tanpa `-j` baca env `SATRIA_JOBS` sebelum fallback nproc.
