# DSL unit test

Menulis unit test dengan bash/sh itu bukanlah perkara mudah, akar masalah:
- Sulit untuk dirawat
- Perlu pemahaman bash/sh script
- Perlu memahami perilaku satria
---
# Tujuan

Dengan memperlakukan unit test sebagai bagian dari dsl, itu akan mempermudah penulisan, pembacaan, dan dapat didokumentasikan serta pengguna bisa mencoba menulis unit testnya sendiri terhadap satria tanpa perlu memahami cara kerja internal dari satria.

Ukuran keberhasilan:
- Seluruh `tests/unit/common` (31 tes) dapat dinyatakan **tanpa satu pun baris
  bash/sh di sisi penulis tes** — dicapai bertahap lewat milestone parser.
- Syntax baru yang harus dipelajari penulis tes kecil: **8 objek action +
  3 objek hasil + 14 direktif** — dan objek bisa dibuka untuk keperluan lain
  tanpa menambah bentuk syntax.
- Kontrak runner (`scripts/unit.sh` + `scripts/lib/unit_runner.sh`) tidak
  berubah: verdict, klasifikasi, snapshot, dan discovery tetap seperti semula.

---

# File spesifik

`example.test` menjadi standard yang dibaca oleh shell script penguji yaitu `unit.sh`
(nama `example.t` pun sah).

Perincian:
- Format berkas: `tests/unit/common/*.test` (`.t` juga sah) — satu suite datar
  bersama `*.sh` (design/unit_test.md §1: fixture adalah input runner, bukan
  pemilik tes). Discovery runner: nama sama → `.test`/`.t` menang atas `.sh`
  (`.sh` jadi transisi selama migrasi per tes).
- Interpreter: `tests/unit/lib/dsl.sh` — membaca `.test` dan mengeksekusi
  klausanya; dipanggil `unit_dev.sh` untuk berkas `.test`, sama seperti ia
  memanggil `*.sh` hari ini. Runtime boleh tetap shell; yang dilarang bash
  adalah **isi berkas `.test`**.
- Parser: `scripts/lib/parser.sh` — modul **parse-only terisolasi**
  (tokenisasi + heredoc + tumpukan blok, tanpa eksekusi apa pun).
  `unit_dev.sh`/`unit.sh` TIDAK meng-consume-nya sampai M0 stabil, sehingga
  suite yang berjalan hari ini tak tersentuh; `dsl.sh` nanti tinggal
  mengeksekusi event hasil parse modul ini. Padanan C-nya (M4a) ada di
  `src/test/parser.c` + `src/test/parser_cli.c` dan dapat dipanggil lewat
  `satria test --parse …`.
- Parser dibangun bertahap (milestone M0–M3, lihat #Parser bertahap); tiap
  milestone diuji konforman sebelum dipakai memigrasi tes.
- Env yang diwarisi runner tetap sama: `UNIT_REPO`, `UNIT_TMP`, `UNIT_BASE`,
  `UNIT_JOBS`, `UNIT_DISCOVERY` (sources.tsv hasil `-w -g compdb`, §6).
- `classes.conf` tetap wajib: `.test` juga harus terdaftar `[cold]`/`[snap]`.

---

# Prinsip rancangan

1. **Objek, bukan verba datar.** Perilaku dikelompokkan ke objek; satu bentuk
   pernyataan: `<objek>.<action> [argumen…]`. Objek baru menambah kosakata tanpa
   menambah bentuk syntax.
2. **Kendali aliran hanya di lapis `@`.** `@if @while @for` adalah direktif
   blok ber-`@end` — bukan shell. Tidak ada shell inline di berkas `.test`.
3. **Ekspresi menggantikan cabang.** Ternary `kondisi ? a : b` (dipakai lewat
   `@return`, di fragmen `@include` maupun badan utama) adalah alternatif
   if-else bercabang.
4. **Nama berkas tidak di-hardcode.** Selektor membaca `sources.tsv` (warisan
   `lib/layout.sh`): miniws `core/src/core.c`, rupaws `core/src/main.c` — satu
   tes untuk semua target.
5. **PRECONDITION bukan FAIL.** Prasyarat lewat `@guard` dan selektor berakhir
   `PRECONDITION` rc 0 (kategori PRE), bukan kegagalan satria.
6. **Grammar verdict runner tidak berubah.** Runtime menulis `PASS:` / `FAIL:` /
   `PRECONDITION` yang dihitung `unit_runner.sh` apa adanya, plus ringkasan
   `lulus: N gagal: M`.
7. **Kelas [snap] melarang penghapusan state.** `work.clean` ditolak runtime
   pada `[snap]` (aturan classes.conf ditegakkan, bukan hanya komentar).
8. **Kesalahan selalu bernomor baris.** `FAIL <nama>: <file>.test:<baris>: <pesan>`.
9. **Generalisasi hemat.** Objek/action/direktif baru hanya bila ≥ 2 tes
   membutuhkannya.

---

# Model eksekusi: persiapan → action → tanggapan

Tiga peran Given/When/Then dari draft awal kini diekspresikan lewat objek:
pernyataan sudah cukup jelas dari objeknya, dan asersi berkumpul di
`@response` — prefiks `_G/_W/_T` diganti sepenuhnya (keputusan desain 1).

| Peran | Diekspresikan lewat |
| --- | --- |
| Given (menata panggung) | `work`, `fixture`, `file`, `env`, `time`, `stage` |
| When (action yang diuji) | `run` (build/cmd/exec/bg/tool), mutasi `file` |
| Then (tanggapan) | blok `@response` + `@guard` |

Kaidah penulisan:
- Satu baris = satu pernyataan atau satu direktif, selalu berbentuk
  `<objek>.<action> [argumen…]` — termasuk asersi di dalam `@response` (tak ada
  bentuk spasi). Komentar `#` diteruskan ke log; baris kosong diabaikan.
- Blok direktif selalu ditutup `@end`; isi berkas memakai heredoc
  `file.write <path> <<T … T`: penutup `T` sendirian di barisnya, marker bebas
  asal unik (`T`, `EOF`), isi diteruskan apa adanya — baris `#` di dalam
  heredoc adalah isi, bukan komentar. Penutup opsional: tanpa penutup, isi
  berakhir di EOF (sah).
- Urutan baris = urutan eksekusi; `@response` dinilai segera.
- Label run: `as <nama>` di akhir pernyataan `run.*`; tanpa `as` → label
  `last` (ditimpa run berikutnya).

---

# DSL format

## Tiga lapis syntax

| Lapis | Isi | Bentuk |
| --- | --- | --- |
| L1 struktur | `@suite @fixture @purpose @requires @keep` | direktif header |
| L2 pernyataan | objek action + objek hasil, blok `@guard @response @include @set @get @find @if @while @for @return` | `<objek>.<action>`, blok `… @end` |
| L3 ekspresi | selektor, predikat, pembanding, ternary, interpolasi `{…}` | nilai di dalam argumen/kondisi |

## Direktif (L1 + kendali)

| Direktif | Makna | Catatan |
| --- | --- | --- |
| `@suite <mode,…>` | `workspace`, `project`, atau keduanya | Dua mode = badan dieksekusi dua kali, dir kerja berakhiran `.workspace`/`.project`; `run.build` menyesuaikan mode (`-w` di workspace) |
| `@fixture <nama>` | Salin `tests/<nama>` sebagai input | Tanpa `@fixture` = proyek authored lewat `file.write` |
| `@purpose "<judul>"` | Judul tes, dicetak di header log | |
| `@requires <syarat…>` | Syarat dipisah spasi/koma. `cold`/`snap` = kelas run (validasi silang `classes.conf`); `posix`/`windows` = platform. Kelas tak cocok = run ditolak; platform tak cocok = `PRECONDITION` (tes dilewati, dihitung PRE) | Contoh: `@requires cold posix` untuk tracer LD_PRELOAD dan `proc.signal stop/cont` |
| `@keep` | Dir kerja disimpan saat FAIL (debug) | Default: dihapus otomatis (trap) |
| `@include <path> [as <nama>]` | Sisip klausa dari berkas lain (setup bersama); dengan `as` → nilai `@return` fragmen tersimpan sebagai `{<nama>}` | Bukan `source` shell — yang disisip klausa DSL, bukan kode bash |
| `@guard <ekspresi>` | Salah → `PRECONDITION <klausa>` rc 0 | Selain guard otomatis dari selektor |
| `@response [label] … @end` | Kumpulan asersi atas hasil run; tiap baris = satu verdict | Barisnya action objek hasil; label default `last` |
| `@if <ekspresi> [@else …] @end` | Cabang | Ekspresi L3 |
| `@while <ekspresi> @end` | Ulang selalu benar | Untuk menunggu: polling + `time.tick` |
| `@for <var> in <rentang\|koleksi> @end` | Rentang `1..30`, koleksi `project(p).sources` atau `{nama}` hasil `@find` | `{var}` diinterpolasi ke argumen & isi heredoc |
| `@set <nama> <ekspresi>` | Simpan nilai skalar; diakses lewat `{<nama>}` | Ternary boleh di ekspresinya |
| `@find <nama> <pola>` | Simpan koleksi path cocok pola glob (relatif dir kerja) | Dipakai `@for p in {nama}` |
| `@get <nama>` | Baca/catat nilai variabel ke log (tracing) | Akses dalam argumen tetap `{<nama>}` |
| `@return [ekspresi]` | Fleksibel: di fragmen `@include` = nilai balik; di badan utama = berhenti lebih awal | `@return fail` memaksa verdict FAIL; selain itu verdict dari penghitung |

## Objek action

| Objek.Action | M | Makna | Dipetakan dari `tests/unit/common` |
| --- | --- | --- | --- |
| `fixture.copy` | M0 | Salin fixture ke dir kerja (`cp -a`) | cache_noop, cdeps_group, crud_touch_delete, … |
| `work.new [nama]` | M0 | Dir kerja bersih `$UNIT_TMP/<nama>` + trap | boilerplate semua tes (default: nama berkas) |
| `work.clean all\|state` | M0 | Buang artefak — **hanya [cold]**; `all` = build bin lib modules .satria, `state` = .satria | selective_noop_full, cdeps_flag (all), build_log (state) |
| `file.write <path> <<T … T` | M0 | Tulis berkas via heredoc — penutup `T` opsional (tanpa penutup = berakhir di EOF); heredoc hanya sah di sini; TAB literal didukung (di-escape di jejak event lalu dikembalikan) | report_binaries_uptodate, faststate_external_header, watcher_staging (plan/timing TSV) |
| `file.append <path> <teks>` | M0 | Tambah baris — konfigurasi MAUPUN mutasi sumber | cache_noop (`flags = MMD, MP`), cdeps_group, workspace_selective_target |
| `file.touch <path>` | M0 | Ubah mtime saja → PATCH stamp tanpa rebuild | crud_touch_delete (update) |
| `file.delete <path>` | M0 | Hapus berkas/sumber | crud_touch_delete (delete) |
| `file.copy <src> <dst> [lf\|crlf]` | M1 | Salin + konversi akhiran baris | cmdhelp_crlf (`awk` ke CRLF) |
| `env.set <VAR>=<nilai>` / `env.unset` | M1 | Env untuk run berikut; nilai boleh `{var}`/selektor (mis. `work(stage)` absolut) | NO_COLOR (umum), SATRIA_CACHE_NOOP=0, SATRIA_CACHE_TRACE, UNIT_STAGE |
| `time.tick` | M0 | Tunggu tick mtime (bukan `sleep 1`) | `wait_tick` |
| `time.stamp as <n>` | M4 | Rekam stempel ISO-8601 UTC ke variabel | watcher_staging (`RUN_STARTED`/`RUN_ENDED` sintetis) |
| `time.mark <path> as <n>` | M1 | Rekam mtime berkas | embed_stamp_skip (`cp emb.orig` + stat) |
| `run.build [as <label>]` | M0 | Run satria mode ini (`-w` di workspace) + `-j$UNIT_JOBS` | `"$SAT" -j2 -w`, `"$SAT" -j2` |
| `run.cmd <args…> [as <label>]` | M0 | Panggilan satria verbatim | `version`, `-w -g compdb`, `help`, `trace` |
| `run.exec <bin> [args…] [as <label>]` | M1 | Jalankan program HASIL build | embed_getembed (`bin/bade`) |
| `run.bg <args…> [as <label>]` | M3 | Run di latar + rekam startup | background (`-w &`) |
| `run.stop [label]` / `run.wait [label] [batas]` | M3 | Kendali proses latar: `stop` kirim SIGINT; `wait` tunggu + rc tercatat, batas detik (default 120) | build_resume (Ctrl+C), background |
| `run.tool <skrip> [args…] [as <label>]` | M3 | Jalankan alat repo (cwd=UNIT_REPO; bukan shell inline) | — (generator tracer tidak lagi memakai skrip; lihat `run.gen`) |
| `run.gen tracer-src <in.src> <out.h> [as <label>]` | — | Generate `tracer_src.h` dari `tracer.src` langsung di C (`src/trace/tracer_gen.c`), tanpa sh/sed | `tests/unit/common/trace_src_sync.test` |
| `stage.set <berkas> <isi>` / `stage.log <berkas> <teks>` | M3 | Rekaman staging sintetis (run.pid, run.env, plan.tsv, timing) tanpa run nyata | watcher_staging |
| `text.count <path> <pola> [as <nama>]` / `text.aggregate <src> <dst>` | M3 | Hitung baris cocok (`as` → variabel `{nama}`); agregasi `sort\|uniq -c\|sort -rn\|head` | trace_summary (pipeline manual) |

## Objek hasil (asersi — di dalam `@response`)

| Objek.Action | M | Makna | Dipetakan dari |
| --- | --- | --- | --- |
| `rc.ok\|rc.fail` | M0 | Kode keluar run berlabel | cdeps_key_reject, version_alias |
| `out.contains\|out.not-contains <teks>` | M0 | Substring stdout+stderr | "Nothing to build", "Cache valid", "Binaries   : 1 linked, 0 up-to-date", "(up-to-date)" |
| `out.matches <regex>` | M0 | grep -E | `"Binaries *:"` |
| `out.equals <A> <B>` | M0 | cmp keluaran dua label | version_alias (v1=v2), cdeps_group (compdb identik) |
| `file.exists\|file.absent <path>` | M0 | Keberadaan berkas | legacy_sweep, build_log, report_artifact |
| `file.same <a> <b>` | M0 | cmp dua berkas | trace_src_sync, regenerasi embedded.c |
| `file.contains <path> <pola>` | M0 | `grep -qE` isi berkas | cache_noop (format SATRIASRC2) |
| `mtime.changed\|mtime.unchanged <n>` | M1 | Bandingkan dengan `time.mark` | embed_stamp_skip |

Label artefak per run: `out.<label>`, `rc.<label>`; `NO_COLOR=1` diekspor
runtime sehingga `contains` aman dari SGR.

Path binary tetap ditulis portabel tanpa sufiks (`bin/bade`). Di Windows/MSVC
hasil link bernama `bin/bade.exe`, jadi selektor `project(p).binary`,
`file.exists|file.absent`, dan `run.exec|run.execbg` mencoba `<path>.exe`
bila `<path>` tidak ada (dan tidak ada ekstensi). Di POSIX path dipakai apa
adanya, sehingga tes lama tidak perlu diubah. `run.exec|run.execbg` selalu
mengoper path absolut ke program (Windows: `CreateProcessA` tidak mencari
executable relatif di `cwd` anak), jadi `bin/<nama>` tetap jalan di kedua OS.

## Ekspresi (L3)

- **Selektor**: `project(p).source|sources|binary|dir|embedded|stamp|archive`
  (`sources.tsv` proyek<TAB>sumber<TAB>object: `source`/`sources` memakai
  kolom sumber saja; micro-read WsBuildfile, perilaku `lib/layout.sh` termasuk
  fallback proyek-pertama; `embedded.c` selalu di-skip) dan `repo(<rel>)`
  (berkas di UNIT_REPO, untuk cmdhelp/trace_src_sync), `work(<rel>)`
  (berkas/berkasar di WORK, mendukung path absolut), `ws(<kunci-WsBuildfile>)`
  (nilai kunci workspace). `repo()` tidak mem-validasi keberadaan berkas —
  predikat `exists`/`absent` yang memutuskan; selektor lain yang tidak
  terurai di argumen → PRECONDITION otomatis.
- **Predikat**: `exists(<path>)`, `contains(<label>,"teks")`,
  `matches(<label>,<regex>)`, `rc(<label>)`, `lines(<path>)`,
  `count(<path>,<pola>)`, `size(<path>)` (byte, mengikuti `wc -c`),
  `glob(<pola>)` (jumlah path cocok; satu level direktori, `*`/`?`),
  `changed(n)`, `unchanged(n)`, `same(a,b)`. Di Windows `glob()` memakai
  pencocokan internal karena MSVC tidak menyediakan `glob()` POSIX.
- **Pembanding**: `== != < > <= >= ~ !~`, `and or not`; ternary
  `<kondisi> ? <a> : <b>`.
- **Interpolasi**: `{expr}` di argumen dan isi heredoc (untuk `@for`);
- **Variabel**: `{nama}` — hasil `@set`, koleksi `@find`, atau `@include … as` —
  dipakai di argumen, isi heredoc, dan kondisi;
- **Tanpa aritmetika**: tidak ada math umum — DSL murni unit test, deklaratif
  dengan kemampuan logika terbatas (`@if`, `@while`, predikat); math akan
  mengubah DSL menjadi bahasa pemrograman, bukan bahasa uji.
  escape `\r \n \t` di literal.
- **Angka**: `lines`, `count` menghasilkan angka — cukup untuk asersi hitungan.

## Verdict & integrasi runner

- Setiap baris `@response` menulis `PASS: <klausa>` / `FAIL: <klausa> (dapat
  X, harap Y)`; ringkasan akhir `lulus: N gagal: M`; rc tes 1 bila gagal > 0 —
  pola `check()` yang sudah dihitung `unit_runner.sh`.
- Asersi gagal tidak menghentikan (penghitung); `@guard` salah →
  `PRECONDITION <pesan>` rc 0.
- `work.clean` pada [snap] → `FAIL <nama>: clean hanya untuk kelas [cold]`.
- Kesalahan parse menghentikan tes dengan nomor baris berkas `.test`.
- `unit.sh` men-discovery `common/*.test` bersama `common/*.sh`; snapshot,
  plan, timing, pause/stop/resume tidak tersentuh.

---

# Contoh terjemahan dari tests/unit/common

Migrasi final — berkas `.sh` asli yang jadi acuan ada di
`tests/unit/common/arsip/` (skrip aslinya dikutip di tiap judul).

### report_binaries_uptodate.sh → report_binaries_uptodate.test

Proyek authored tanpa fixture (mode `project`), 41 baris bash → 20 baris:
```test
@suite project
@purpose "Ringkasan binaries: up-to-date tercatat, bukan 0 linked, 0 up-to-date"

file.write Buildfile <<T
use project
T

file.write src/main.c <<T
int main(void){return 0;}
T

run.build as cold
run.build as noop1
@response noop1
  out.contains "Binaries   : 1 linked, 0 up-to-date"
@end

file.append src/main.c "/* komentar */"    # object identik -> link dilewati
run.build as touch
@response touch
  out.contains "(up-to-date)"
@end

run.build as noop2
@response noop2
  out.contains "Binaries   : 0 linked, 1 up-to-date"
@end
```

### cache_noop.sh → cache_noop.test

Tes [snap]: tanpa `work.clean`, mulai dari snapshot; mutasi sumber cukup
`file.append`/`file.touch` — tidak ada verba `edit` terpisah:
```test
@suite workspace
@fixture miniws
@purpose "Cache no-op: sentuh tetap no-op; edit isi membangun"
@requires snap

file.append WsBuildfile "flags = MMD, MP"   # cache butuh file .d (-MMD)
time.tick                                    # hindari racy mtime snapshot

run.build as noop1                           # laporan STATUS build terakhir
@response noop1
  out.contains "Nothing to build"
  out.contains "Cache valid"
@end

file.touch project(core).source              # mtime berubah, isi sama -> PATCH
run.build as noop2
@response noop2
  out.contains "Nothing to build"
@end

file.append project(core).source "/* edit */"  # isi berubah -> build ulang
run.build as warm
@response warm
  out.not-contains "Nothing to build"
@end
```

### cdeps_group.sh → cdeps_group.test

Query `compdb` sebagai pembanding + validasi pesan bernomor baris:
```test
@suite workspace
@fixture miniws
@purpose "Grup cdeps: gabungan/tumpang tindih setara compdb; salah bentuk ditolak"

fixture.copy
run.cmd -w -g compdb as base

file.append WsBuildfile "cdeps = {a, b}"    # setara a.cdeps = b && b.cdeps = a
run.cmd -w -g compdb as grouped
@response grouped
  rc.ok
  out.equals base grouped
@end

file.append WsBuildfile "cdeps = {solo}"    # grup satu anggota: ditolak
run.cmd -w -g compdb as solo
@response solo
  rc.fail
  out.contains "WsBuildfile:"
  out.contains "cdeps"
@end
```

### embed_stamp_skip.sh → embed_stamp_skip.test

Kelas [cold] + asersi mtime via `time.mark`:
```test
@suite workspace
@fixture miniws
@purpose "Stamp arsip: isi sama dilewati; isi baru hanya regenerasi embedded.c"
@requires cold

work.clean all
run.build as cold
@response cold
  file.exists project(bade).stamp
@end

time.mark project(bade).embedded as m0
time.mark project(bade).binary as b0

run.build as noop                            # arsip tidak berubah
@response noop
  out.contains "Nothing to build"
  mtime.unchanged m0
  mtime.unchanged b0
@end

file.append project(bade).archive "isi arsip berubah"
run.build as regen
@response regen
  mtime.changed m0                           # embedded.c diregenerasi
  out.not-contains "Nothing to build"
@end
```

### Kendali aliran & fragmen (@for, @include, ternary, @if)

Build_resume (A/B) menunjukkan `@for` + interpolasi; fragmen `@include` +
`@return` ternary menggantikan if-else bercabang lintas tes:
```test
@suite project
@purpose "Build gagal melanjutkan dari kemajuan, bukan mengulang dari awal"

@for i in 1..30
  file.write src/f{i}.c <<T
int f{i}(void){return {i};}
T
@end

# sengaja gagal di satu sumber
file.write src/bad.c <<T
int bad(void){ return "x"; }
T

run.build as cold
@response cold
  rc.fail
@end

file.write src/bad.c <<T
int bad(void){ return 0; }
T

run.build as fix
@response fix
  rc.ok                                      # detail "hanya sumber gagal" mengikuti tes asli
@end
```
Fragmen bersama (nilai balik = ternary):
```test
# tests/unit/fragmen/toolchain.test
@return exists({repo}(bin/satria.exe)) ? cl : gcc
```
```test
@include fragmen/toolchain.test as tool      # {tool} = "cl" atau "gcc"
@if {tool} == cl
  # ekspektasi khusus MSVC
@else
  # ekspektasi gcc/clang
@end
```
Menunggu proses latar (`@while` + polling, fase M3):
```test
run.bg -w as bg
@while not exists(.satria/background.startup)
  time.tick
@end
run.cmd watch as w
@response w
  out.contains "summary"
@end
```

---

# Pemetaan cakupan tests/unit/common → milestone

| Tes | Kelas | @suite | M | Action kunci |
| --- | --- | --- | --- | --- |
| build_log | cold | workspace | M0 | `work.clean state`, `file.absent` |
| cache_noop | snap | workspace | M0 | contoh §terjemahan |
| cdeps_flag | cold | workspace | M0 | `rc fail` + pesan penyedia |
| cdeps_group | cold* | workspace | M0 | `run.cmd -w -g compdb`, `out.equals` |
| cdeps_key_reject | cold* | workspace | M0 | `rc fail`, pesan baris |
| crud_touch_delete | snap | project,workspace | M0 | `file.touch/delete`; dua mode |
| faststate_external_header | snap | project | M0 | `file.write` blok authored |
| legacy_sweep | snap | workspace | M0 | `file.absent` path lama + no-op |
| opts_sources_sync | snap | workspace | M0 | mutasi berkas cache + sync route |
| release_files_multiline | cold | workspace | — | `release.files` lanjutan enter+tab: hanya entri terdaftar di dist |
| report_artifact | cold | workspace | M0 | `file.exists` + no-op display |
| report_binaries_uptodate | snap | project | M0 | contoh §terjemahan |
| router_noop | snap | workspace | M0 | `file.append` flags + "Cache valid" |
| selective_noop_full | cold | workspace | M0 | `work.clean all` + closure selektif |
| semantic_header_workspace | cold* | workspace | M0 | dua `work.new` (unused/consumed) |
| version_alias | snap | — | M0 | `run.cmd version/--version`, `out.equals` |
| workspace_selective_target | cold* | workspace | M0 | selektor core + bade |
| wsbuildfile_legacy | cold | workspace | — | `init -w` menulis WsBuildfile; Buildfile.ws lama masih dibaca + warning deprecasi |
| embed_getembed | cold | workspace | M1 | `run.exec` program hasil build |
| embed_stamp_skip | cold* | workspace | M1 | contoh §terjemahan (time.mark/mtime) |
| p_meta_noop | snap | workspace | M1 | `env.set SATRIA_CACHE_TRACE` + contains |
| cmdhelp_crlf | snap | — | M1 | `file.copy crlf` + escape `\r` |
| build_resume | cold | project | M2 | A–C di `build_resume_abc.test`, D (Ctrl+C) di `build_resume_d.test` (`run.bg`/`run.stop`/`run.wait`, sumber berat) |
| background | cold | project,workspace | M3 | `run.bg`, `proc.signal <pidfile> stop/cont`, replay watch, PID hidup memblokir — port penuh |
| watcher_staging | snap | — | M3 | port penuh: `run.execbg sleep` sebagai PID run, `time.stamp` untuk run.env, `matches(<label>)` membaca output run latar selagi berjalan (`@while` polling), `proc.signal <pidfile>`/`run.stop term` |
| trace_summary | cold* | workspace | M3 | port penuh di `trace_summary.test`: paritas top via `run.exec` berantai (awk/sort/uniq/head) + `text.count` |
| trace_src_sync | snap | — | M3 | `run.tool` + `file.same` + `repo()` — port penuh; `.sh` asli di `arsip/` |

`*` = klasifikasi "sementara cold" di classes.conf. Sampai milestone-nya
tercapai, tes itu tetap `.sh` (transisi, bukan pengecualian desain).

---

# Parser bertahap

| Milestone | Isi parser | Uji konforman sebelum migrasi |
| --- | --- | --- |
| M0 | Header + pernyataan objek dasar + `@response/@guard/@requires/@include/@set/@get/@find` (tanpa ekspresi) + selektor source/binary + verdict | contoh kecil tiap action M0 |
| M1 (✓) | Evaluator ekspresi (predikat, pembanding, ternary), variabel `@set/@get/@find`, `@return` badan utama, interpolasi `{}`, escape, selektor embed + `repo()`/`work()`/`ws()` | tabel ekspresi benar/salah — `tests/unit/dsl/` 8/8 |
| M2 (✓) | `@if/@else`, `@for` + rentang/koleksi, `@while` | kit `tests/unit/dsl/` (blok + `@include as`) + pilot `build_resume_abc` |
| M3 (✓) | `run.bg/stop/wait`, `stage`, `text`, `run.tool` | kit (run_bg, stage_text) + pilot trace/background |
| M4 | Port infrastruktur test bash → C di dalam satria (parser, evaluator/eksekutor, `satria test` native tanpa bash) | kit konforman `.test` tetap hijau — output runner C harus identik |

- Runtime M0 cukup parser baris (`read`); evaluator M1+ diekstrak jadi fungsi
  tersendiri agar mudah diuji tanpa menjalankan satria.
- Tiap milestone selesai = berkas parser-tests lulus, baru tes milik milestone
  dimigrasi ke `.test` dan `classes.conf` diperbarui.

**Isolasi parser** (sudah berjalan). Parser dikembangkan terpisah sebagai
`scripts/lib/parser.sh` — parse-only: tokenisasi per baris, mesin status
heredoc, tumpukan blok, validasi objek/action, kesalahan bernomor baris; tanpa
mengeksekusi apa pun. Selama stabilisasi `unit_dev.sh`/`unit.sh` TIDAK
meng-consume modul ini — suite `.sh` hari ini tak tersentuh. Konforman diuji
berdiri sendiri:
```
bash tests/unit/parser/run.sh            # positif + negatif (# expect:)
bash scripts/lib/parser.sh <file.test>   # jejak event TSV untuk inspeksi
```
Event jejak: `HDR DIR BLOCK ENDB STMT OPEN TEXT CLOSE CMT`, semua bernomor
baris. Status: `unit_runner.sh` mengonsumsi parser via `tests/unit/lib/dsl.sh`
(staging `$STAGE/lib/parser.sh`); `unit_dev.sh` tetap tidak menyentuh keduanya.

Padanan C (M4a) menjaga kontrak yang sama byte-per-byte:
```
gcc -std=gnu11 -Wall -Wextra -Isrc -o /tmp/test_parser \
    tests/unit/test_parser.c src/test/parser.c && /tmp/test_parser
./bin/satria test --parse <file.test>          # jejak event TSV
./bin/satria test --parse --check <file>       # sunyi; rc 0=sah 1=salah
./bin/satria test --parse --suite <dir>        # --check tiap *.test di dir
bash tests/unit/parser/parity.sh               # C vs bash: stdout/stderr/rc
```
Uji paritas mencakup kit parser (positif + negatif), seluruh `.test`/`.t` di
`tests/unit/common`, kit DSL, fragmen, serta mode `--check`/`--suite` dan
berkas yang tidak ada. Jalur `--parse` tidak pernah mendelegasikan ke bash.

---

# M4 — port infrastruktur test bash → C

Tujuan: seluruh mesin test hidup di dalam binary satria — `satria test`
menjadi runner asli, tanpa bash sama sekali. Tes tetap berkas `.test`/`.t`
(DSL tidak berubah); yang berpindah adalah mesinnya. Setelah M4 paritas penuh,
`scripts/unit.sh`+`unit_dev.sh`+`lib/unit_*.sh` dipensiunkan (diarsipkan).

| Fase | Port dari → ke | Kriteria lulus |
| --- | --- | --- |
| M4a parser | `scripts/lib/parser.sh` → `src/test/parser.c` | kit parser (positif + negatif) diport jadi uji unit C; jejak event TSV identik byte-per-byte dengan parser bash |
| M4b evaluator+eksekutor (✓) | `tests/unit/lib/dsl.sh` → `src/test/eval.c` + `exec.c` (konvensi `EV`/`CUR`, tabel `obj.action` → fungsi C) | kit konforman `tests/unit/dsl/` 14/14 dijalankan runner C, hasil verdict identik — `tests/unit/dsl/parity.sh` |
| M4c runner/discovery (✓) | `lib/unit_runner.sh` → `src/test/runner.c`: discovery `.test`>`.t`>`.sh` + dedupe, `classes.conf`, staging/snapshot, `-j`, log/timing | sweep miniws via runner C = 524 asersi / 32 tes, log & timing.tsv setara |
| M4d `satria test` native (✓) | delegasi `cmdTest` (src/test.c) diganti pemanggilan runner C langsung (in-process, tanpa exec) | jalur run default in-process; `-b` fork/setsid, `-w` watcher, dan `stop`/`pause`/`resume` native (`pause.flag`, kill run tree, plan−timing); `satria test miniws -j4` 605/32 rc 0 tanpa `scripts/unit.sh`; sisa: arsip `unit.sh`/`unit_dev.sh` |

Catatan rancangan:

- **Snapshot lazy-load tidak diperlukan lagi**: alasan `unit.sh` menyalin
  loader per proses adalah bash membaca skrip secara lazy saat berjalan;
  binary yang sudah ditautkan tidak berubah di tengah run.
- **Runner C tetap mengisolasi kerja per tes** (staging/UNIT_TMP/kontrak cold
  vs snap) — semantik `classes.conf` dan guard "tes [snap] tidak boleh
  menghapus .satria" dipertahankan apa adanya.
- **Fitur proses `.sh` terselesaikan**: background/Ctrl+C (`run.bg` +
  `run.stop` = sinyal INT + `proc.signal <pidfile> stop/cont`), trace_summary
  paritas `top` (`run.exec` berantai awk/sort/uniq/head), dan watcher_staging
  (`run.execbg sleep` + `time.stamp` + `matches(<label>)` atas output run
  latar yang masih berjalan). Tidak ada lagi `.sh` di `common/`; semua di
  `arsip/`.
- **Klaim "tanpa bash" diverifikasi**: unit test repo sendiri (miniws +
  complexws) dijalankan dengan binary yang tidak menyentuh sh/bash —
  dites dengan `satria trace` (tidak ada exec bash).

---

# Keputusan desain (terkunci)

1. **Peran Given/When/Then**: prefiks `_G/_W/_T` diganti sepenuhnya objek +
   `@response`; peran persiapan → action → tanggapan tetap sebagai konsep baca.
2. **Variabel disediakan**: `@set` (skalar), `@find` (koleksi glob),
   `@get` (baca/catat ke log); akses lewat `{nama}` di argumen, isi heredoc,
   dan kondisi.
3. **`@return` fleksibel**: nilai balik fragmen `@include` (ternary) dan
   berhenti lebih awal di badan utama; `@return fail` memaksa FAIL, selain itu
   verdict tetap dari penghitung.
4. **`run.tool` generik**: satu action untuk semua alat repo — bukan verba
   spesifik per alat.
5. **`@include` berparameter (makro)**: ditunda — kebutuhannya ditutupi
   variabel (kembali ke poin 2).
6. **Tanpa aritmetika umum**: DSL murni unit test — deklaratif dengan
   kemampuan logika terbatas (`@if`, `@while`, predikat); math akan mengubah
   DSL menjadi bahasa pemrograman, bukan bahasa uji.
7. **Ekstensi**: `*.test` sah, `*.t` juga sah — parser dan runner menerima
   keduanya.
8. **Heredoc fleksibel**: penutup opsional — tanpa penutup, isi berakhir di
   EOF (sah); marker bebas satu token; hanya pada `file.write`.
9. **`satria test` (parser berpindah ke satria)**: fase 1 jalan — delegasi ke
   `scripts/unit.sh` (`src/test.c`, root dari exe; shorthand `satria test
   miniws` menyisipkan binary sendiri). Porting mesin ke C = milestone M4
   (fase M4a–M4d di atas).

Tersisa terbuka (kecil): varian `<<-T` buang-indentasi; kapan `.t` dipakai
resmi untuk tes di `tests/unit/common`.

---

# Daftar implementasi

- [x] `scripts/lib/parser.sh` — parse-only: tokenisasi seluruh kosakata + heredoc + tumpukan blok
- [x] Isolasi parser: tidak di-consume `unit_dev.sh`; konforman mandiri `tests/unit/parser/run.sh`
- [x] M0: parser baris + header + objek dasar (work, fixture, file, time.tick, run.build/cmd) — `tests/unit/lib/dsl.sh`
- [x] M0: `@response/@guard/@requires/@include/@set/@get/@find/@keep` + verdict PASS/FAIL/PRECONDITION + ringkasan
- [x] M0: selektor `project(p).source/binary` dari sources.tsv + guard otomatis
- [x] M0: gate `work.clean` pada [snap]; kesalahan parse bernomor baris
- [x] M0: integrasi `unit.sh` (discovery `*.test`/`*.t` + `*.sh`, nama sama `.test`/`.t` menang; staging `parser.sh`; eksekusi via `dsl.sh` dengan env `UNIT_CLASS/UNIT_FIXTURE/UNIT_DISCOVERY/SATRIA`)
- [x] M0 pilot: report_binaries_uptodate.test (3/3) + cache_noop.test (24/24) lewat `unit.sh`; asersi cache yang butuh penulisan-ulang berkas (alamat nol, self-heal SATRIASRC1) menunggu M1
- [x] M1: evaluator ekspresi + ternary; variabel `@set/@get/@find`; `@return` badan utama; interpolasi `{}`; escape; `time.mark`/mtime; `run.exec`; `env.set`; `file.copy crlf`; `repo()`/`work()`/`ws()`; predikat `size()` — kit konforman `tests/unit/dsl/` 8/8
- [x] M1 pilot: embed_stamp_skip.test (8/8) + cmdhelp_crlf.test (7/7) + embed_getembed.test (24/24) lewat `unit.sh` miniws; `p_meta_noop` tidak diport — butuh penulisan-ulang cache via `sed -i`, tak terekspresikan DSL (tetap `.sh`)
- [x] M2: `@if/@else`, `@for` + interpolasi blok, `@while` — badan blok dikumpulkan ke berkas event lalu diputar ulang (id unik per invokasi, aman bersarang); rentang `a..b` dua arah; koleksi selektor/`{var}`; guard 1000 iterasi `@while` — kit `tests/unit/dsl/` 12/12
- [x] M2 pilot: `build_resume_abc.test` (A–C, 8/8 via `unit.sh`) + fragmen `tests/unit/fragmen/toolchain.test` (`@return` ternary, dikonsumsi `@include … as` di kit) — `build_resume.sh` tetap berjalan (kasus D Ctrl+C: kalibrasi + sinyal timing, tetap `.sh`); satria keluar rc 0 walau compile/link gagal, jadi asersi pakai hitungan `OK ` + keberadaan binary
- [x] Contoh acuan `example.test` + `example.t` (8/8 via `unit.sh`) — nama sama `.test` > `.t` > `.sh`, discovery mendeduplikasi supaya keduanya bisa hidup berdampingan
- [x] M3: `run.bg/stop/wait`, `stage`, `text.count/aggregate`, `run.tool` — `run.bg` memakai `exec` dalam subshell (PID latar = satria; sinyal benar); `run.stop` = SIGINT, `run.wait [label] [batas]` rekam rc; `run.tool` cwd=UNIT_REPO; `stage.set <berkas> <isi>`/`stage.log <berkas> <teks>`; `text.count … [as <nama>]` (pola tanpa spasi — kutip tak diproses), `text.aggregate <src> <dst>`. Bug laten ditemukan: assignment elemen array me-reset `$?` → `RC[label]` selalu 0; semua rc kini direkam via `_rc=$?` — kit `tests/unit/dsl/` 14/14
- [x] M3 pilot: `trace_src_sync.test` penuh via `run.tool` (2/2, port utuh); `trace_summary_basic.test` (8/8) dan `trace_summary.test` (14/14, termasuk paritas hitungan `top`); `background_watch.test` (14/14) dan `background.test` (54/54, SIGSTOP/SIGCONT via `proc.signal`); `watcher_staging.test` (39/39, staging sintetis + multi-watch/lock basi via `run.execbg sleep`, `time.stamp`, `matches(<label>)` live) — sweep miniws penuh 605 asersi / 32 tes, 0 gagal
- [x] Arsip `.sh` yang sudah tergantikan port `.test` penuh ke `tests/unit/common/arsip/` (cache_noop, report_binaries_uptodate, cmdhelp_crlf, embed_stamp_skip, embed_getembed, trace_src_sync, version_alias, cdeps_key_reject, wsbuildfile_legacy) — discovery `.test` > `.t` > `.sh` membuat mereka tak pernah dieksekusi lagi; `.sh` yang masih berjalan tetap di `common/`
- [x] Contoh acuan `example.test` untuk penulis tes baru (lihat butir M2 pilot)
- [x] `satria test` fase 1 (delegasi, tanpa porting): parsing standalone-break (pola `trace`) + `src/test.c` menemukan root repo dari exe (`/proc/self/exe`, fallback cwd bila `scripts/unit.sh` ada di cwd) lalu exec `bash scripts/unit.sh <args…>`; shorthand `satria test miniws` — binary satria sendiri disisipkan bila argumen pertama bukan opsi/kata mode/path binary, dan path binary relatif-repo dari subdirektori diabsolutkan (unit.sh me-resolve relatif cwd); rc unit.sh = rc satria; sweep miniws via `satria test miniws` 348/29, rc 0; `help test` tersedia
- [x] M4a: parser → C (`src/test/parser.c`, CLI `src/test/parser_cli.c`) — `satria test --parse [--check|--suite]` native tanpa delegasi bash; uji unit C `tests/unit/test_parser.c` (37 cek: jejak positif, heredoc/CRLF/EOF, seluruh error bernomor baris) + paritas byte-per-byte `tests/unit/parser/parity.sh` 81/81 (stdout/stderr/rc) atas kit parser, `common/*.test|*.t`, kit DSL, fragmen, `--check`, `--suite`, dan berkas hilang
- [x] M4b: evaluator + eksekutor → C (`src/test/eval.c`, `src/test/exec.c`) — `satria test <file.test>` menjalankan DSL native tanpa bash (proses `run.*` fork+exec, regex ERE internal, selektor/ekspresi/variabel/blok/verdict); paritas `tests/unit/dsl/parity.sh` 14/14 (lulus/gagal, baris PASS/FAIL, PRECONDITION, rc). `fixture.copy` menjaga struktur direktori dan membuang artefak build; bila `UNIT_DISCOVERY` tidak diisi, discovery dibuat dari fixture (`satria -w -g compdb` → `sources.tsv`). Diverifikasi pada tes repo: `cache_noop` 27/27, `embed_getembed` 24/24 (setelah `run.exec` tidak lagi dibungkus binary satria)
- [x] M4c: runner/discovery/klasifikasi → C (`src/test/runner.c`) — `satria test --run <target> [-j N] [-s tes[,tes...]]`; staging `test.state`, klasifikasi `classes.conf`, fixture tanpa artefak, snapshot cold, discovery compdb (`sources.tsv`), eksekusi cold→snap (`.test`/`.t` lewat eksekutor C, `.sh` lewat sh), log per tes, `timing.tsv`/`plan.tsv`/`run.env`, ringkasan + top 5; runner hanya foreground (belum `-b`/`-w`/pause/resume). Sweep miniws via runner C: **PASS=524 FAIL=0 PRE=0 tes=32**, rc 0 (skrip bash masih ~406/32 sebelum perbaikan label `out.equals`/`out.contains`); `watcher_staging` tetap .sh (sleep ~213 s)
- [x] M4d: `satria test` native in-process — jalur run default memanggil `testRunnerMain` tanpa exec `scripts/unit.sh`; `-b` (fork+setsid, PID/log/Stop, trap SIGTERM/INT/HUP), `-w/--watch` (header, auto-pilih target, entri tes, summary), serta `stop`/`pause`/`resume` native (`testRunnerControl`: pause.flag → `RUN_PAUSED=1`, stop = kill tree + simpan plan/timing, resume = plan−timing dengan binary dari `run.env`). Sweep miniws `satria test miniws -j4` → 605/32, rc 0, tanpa `unit.sh`; primitif M4d: `time.stamp`, `matches(<label>)` untuk run latar (tanpa `hasRc`), `env.set` mengekspansi `{var}`/selektor, heredoc TAB di jejak event; sisa: arsip `unit.sh`/`unit_dev.sh`/`lib/unit_*.sh`
