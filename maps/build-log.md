# Build log

## Domain flow

```
build start
  -> buildLogBegin (relay stderr via pipe, unlink .satria/build.log lama)
  -> relay/capture: hanya tulis baris diagnostik
  -> buildLogEnd: status != 0 menambah baris "build failed"
  -> satria --log: baca .satria/build.log
```

## Responsibilities

log/build_log.c:
  Relay stderr ke `.satria/build.log` saat `log = true`. Isi lama dihapus
  saat relay mulai supaya `--log` tidak menampilkan diagnostik build
  sebelumnya. File hanya dibuat bila ada baris diagnostik.

## Decision

- Hapus di awal (`buildLogBegin`), bukan truncate di akhir: relay dan capture
  sama-sama membuka dengan mode `a`, jadi file kosong di akhir akan tertinggal.
- Build tanpa diagnostik meninggalkan keadaan tanpa file; `--log` menjawab
  `build.log belum tersedia`.

## Related tests

- build_log
