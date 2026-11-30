# tests/unit — suite unit test

Satu suite datar; **fixture adalah input runner, bukan pemilik tes**
(design/unit_test.md §1). Karena itu tidak ada subfolder `miniws/` atau
`rupaws/`: tes yang butuh struktur tertentu mendeklarasikan prasyarat dan
berakhir sebagai PRECONDITION bila fixture tidak memenuhinya.

| Berkas | Isi |
| --- | --- |
| `common/` | Semua tes (`*.test`, DSL native), dijalankan untuk target apa pun — tidak ada lagi `.sh` aktif |
| `common/arsip/` | Skrip `.sh` asli yang sudah diport penuh ke `.test` (acuan, tidak dijalankan) |
| `lib/layout.sh` | Helper fixture-aware untuk skrip `.sh` arsip; tes aktif memakai selektor DSL |
| `lib/meta_tools.py` | Rekayasa state cache presisi untuk `.test` (`strip-meta`, `corrupt-same-second`) |
| `classes.conf` | Klasifikasi tiap tes: `[cold]` atau `[snap]` — wajib, runner menolak tes yang tidak terdaftar |

## Menjalankan

```
satria test <target> [-b] [-j N] [-o <log>] [-s <tes>[,<tes>...]] [--clean]
satria test -w [target]
satria test pause|resume|stop <target>
```

`<target>` adalah nama fixture di `tests/<target>` (mis. `miniws`, `complexws`,
`rupaws`), bukan path. Runner native (`src/test/runner.c`) berjalan in-process,
menyalin fixture ke `/tmp/satria-unit/targets/<target>/{fixture,snap,work,t}`
dan menulis log ke `.../log/`. Satu run melayani satu target. Binary yang
menjalankan perintah dipakai ulang untuk tes, jadi `satria test miniws` cukup.

```
satria test complexws -j 2                 # seluruh suite
satria test complexws -j 2 -s cache_noop   # satu tes (daftar dipisah koma)
satria test -w                             # watcher: satu-satunya run aktif
satria test -w complexws                   # watcher satu target (Ctrl-C)
satria test rupaws --clean                 # hapus staging target
satria test complexws -b -o log/unit.log   # run di latar
```

`-w` **hanya memantau kemajuan run**, tidak menjalankan atau memicu run. Sumber
statusnya `targets/<target>/log/` di staging: `run.pid` (masih hidup?), `run.env`
(total tes, waktu mulai/selesai), `plan.tsv` (urutan tes), `timing.tsv` (tes
selesai + PASS/FAIL/PRE), dan log run (tes yang sedang berjalan). Status mengalir
per tes (design §9):

```
# Watch unit test
* PID      : 5339
* Staging  : /tmp/satria-unit/targets
* Interval : 1s, Ctrl-C untuk berhenti
* Target   : complexws - 5150

[13/24] build_log
* PASS: 4 FAIL: 0 PRE: 0
[14/24] cache_noop
* process: 00:00:02 41%
```

Saat run berakhir (`RUN_ENDED`), `# Summary` dicetak sekali. Run yang mati tanpa
`RUN_ENDED` tidak ditandai selesai dan tidak mendapat summary. Tanpa argumen,
watcher memilih target satu-satunya run aktif — jadi selama cuma satu run
berjalan, `-w` cukup tanpa nama target. Bila ada beberapa run aktif maupun nol
run aktif, `-w` berhenti dan menyebut kandidatnya: sebut salah satu, mis.
`-w complexws`. Beberapa watcher boleh berjalan bersamaan; masing-masing memegang lock sendiri di `$UNIT_STAGE/watch/<pid>` (berisi target), dan lock basi (PID mati) dibersihkan saat watcher baru mulai. Ctrl-C menghapus lock milik watcher itu. Interval poll: `UNIT_WATCH_INTERVAL` (detik, default 1).
Watcher berjalan di foreground dan tidak menerima `-b`, `--clean`, atau `-s`.
Di non-TTY (mis. output dialihkan ke berkas) hanya entri selesai dan summary
yang ditulis.

Pilih target sesuai kebutuhan: `complexws` adalah workspace tiga proyek yang
menghasilkan program CLI nyata (build hitungan detik), `rupaws` adalah proyek
nyata yang lambat, `miniws` contoh minimal.

## Aturan menulis tes

1. **Jangan hardcode nama berkas fixture.** Pakai selektor DSL
   (`project(p).source`, `project(p).sources`, `repo(rel)`, `work(rel)`);
   `sources.tsv` dari discovery adalah sumber kebenaran. Membuat berkas baru
   saat "touch" memicu build ulang sehingga asersi no-op gagal.
2. **PRECONDITION, bukan FAIL,** bila fixture memang tidak menyediakan
   kebutuhan tes. Guard selektor dan `@guard <ekspresi>` menghasilkan `PRE`
   (rc 0); jangan memaksa tes gagal.
3. **Daftarkan tes di `classes.conf`** dan deklarasikan kelasnya di header
   (`@requires cold` / `@requires snap`). Tes `[snap]` tidak boleh menghapus
   `.satria`, `build`, `bin`, `lib` (runner menolaknya); tes yang butuh build
   dari nol masuk `[cold]`.
4. **Platform:** tes yang membutuhkan POSIX (mis. `LD_PRELOAD`, sinyal proses,
   `sed -i`) menulis `@requires ... posix`; di Windows hasilnya PRECONDITION,
   bukan FAIL.
5. **Jangan mengandalkan konfigurasi yang hanya ada di fixture.** Buildfile
   proyek nyata bisa sudah punya `release.*` (rupaws memakai `release.format =
   deb`), jadi tes yang menambah blok `release.*` sendiri harus menetapkan
   semua kunci yang menentukan hasilnya (`release.format`, `release.output`).
   Hal yang sama berlaku untuk `scripts/` milik repo Satria: pakai root repo.
6. Root repo tidak ditebak dari cwd atau `$0`: runner mengekspor `UNIT_REPO`
   ke setiap tes dan menetapkan cwd tes ke root repo.
