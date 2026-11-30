# Unit test (DSL `.test`)

## Domain flow

`satria test <target>` (`src/test/runner.c`)
  -> staging (`tests/unit/common`, `lib`, `classes.conf`)
  -> discovery (`satria -w -g compdb` -> `sources.tsv`)
  -> seleksi kelas (cold/snap) + jadwal (`-j`)
  -> parse (`src/test/parser.c`; paritas `scripts/lib/parser.sh`)
       header `@suite @fixture @purpose @requires @keep`
  -> eksekusi DSL (`src/test/exec.c`, evaluator `src/test/eval.c`)
       `@requires` -> gate kelas + platform
       `run.*` -> spawn proses (Windows: path absolut, fallback `.exe`)
       penulisan berkas data -> mode biner
  -> verdict per asersi (`PASS` / `FAIL` / `PRECONDITION`) -> ringkasan runner

## Responsibilities

runner:
  Menyiapkan staging, discovery, dan binary satria terpin; menetapkan
  `UNIT_CLASS`, `UNIT_DISCOVERY`, `UNIT_FIXTURE`, `UNIT_*`. Verdict dihitung
  dari prefiks baris log: `FAIL` mengalahkan `PRECONDITION`, lalu `PASS`.

parser:
  Satu-satunya sumber bentuk header. `@requires` menerima daftar syarat
  dipisah spasi/koma: `cold`/`snap` (kelas run) dan `posix`/`windows`
  (platform). Parser C dan `scripts/lib/parser.sh` harus menerima/menolak
  bentuk yang sama.

exec:
  `@requires` platform yang tidak terpenuhi berhenti sebagai `PRECONDITION`
  (rc 3, dihitung PRE), bukan FAIL; kelas yang tidak cocok tetap menolak run.
  `run.exec`/`run.execbg` mengoper path absolut hanya untuk program berbentuk
  path (mengandung `/` atau `\`), lalu `dslExePath` menambahkan `.exe` bila
  perlu; nama tanpa pemisah tetap lewat PATH.

eval:
  Selektor `project()/repo()/work()/ws()` menghasilkan path relatif terhadap
  WORK atau absolut; path absolut gaya Windows (`D:/...`, `\\...`) tidak
  boleh ditempel lagi ke WORK. `project(p).source` mengambil kolom sumber
  sources.tsv saja (proyek<TAB>sumber<TAB>object) agar path tidak berisi TAB.
  Predikat `glob()` satu level direktori: POSIX memakai `glob(3)`, Windows
  memakai pencocokan internal (`*`, `?`) karena MSVC tidak menyediakan
  `glob()`.

port:
  Berkas data (rekaman `background.startup`, cache, report blob, `sources.tsv`)
  ditulis mode biner agar Windows tidak menyisipkan CRLF yang merusak
  perbandingan byte/`out.matches ...$`.

## Invarian

- Syarat platform tak terpenuhi = PRE; tes tidak boleh dianggap gagal.
- Tes yang bergantung mekanisme POSIX (tracer `LD_PRELOAD`, `proc.signal
  stop/cont`, `kill -0`, `#warning` + `sed -i`, ekstraksi via shell) wajib
  `@requires posix` agar Windows tidak menghasilkan FAIL palsu.
- Berkas data lintas platform ditulis biner; mode teks hanya untuk keluaran
  terminal.
- `run.exec` tidak boleh mengabsolutkan nama program tanpa pemisah direktori
  (kalau tidak, `awk`/`sed`/`tar` gagal di PATH).
- Log/berkas fixture selalu path absolut di CI Windows agar artefak terunggah.
- `.satria-version` adalah milik tool satria di root repo, bukan berkas
  project fixture; tes workspace tidak menulisnya untuk memancing catatan
  versi.

## Related tests

- background
- background_watch
- build_log
- embed_getembed
- trace_summary
- trace_summary_basic
- trace_src_sync
- watcher_staging
- report_artifact
- cache_noop
- p_meta_noop
- cmdhelp_crlf
