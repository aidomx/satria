#ifndef SATRIA_V0_1_0_USES_WORKSPACE_H
#define SATRIA_V0_1_0_USES_WORKSPACE_H

#include <stdbool.h>
#include <stddef.h>

/*
 * workspace — mode multi-proyek (use workspace di Satriafile).
 *
 * Implementasi dipisah dari use.c supaya use.c tetap satu titik dispatcher
 * kecil; semua logika daftar proyek, topo sort depends_on, dan sintesis
 * Buildfile ada di workspace.c.
 */

/* Nama file konfigurasi satria (project maupun workspace). Mode ditentukan
   oleh baris `use project` atau `use workspace` di dalam file, bukan oleh
   nama file. Nama `Buildfile` milik Ruby, jadi tidak dipakai lagi. */
#define SATRIA_FILENAME "Satriafile"

/* Alias lama: nama default untuk file workspace. Kini sama dengan
   SATRIA_FILENAME. */
#define WORKSPACE_FILENAME SATRIA_FILENAME

/* Batas model workspace (dipakai workspace.c & profile workspace=).
   Cukup besar untuk workspace dengan banyak proyek cdeps siklik. */
#define WS_MAX_PROJECTS 64
#define WS_MAX_RELEASES 8

/* Nama lama — masih dibaca dengan peringatan deprecasi agar proyek lama tetap
   jalan tanpa rename. Semuanya akan dihapus setelah masa transisi. */
#define WORKSPACE_FILENAME_LEGACY_WS "WsBuildfile"
#define WORKSPACE_FILENAME_LEGACY_OLD "Buildfile.ws"
#define WORKSPACE_FILENAME_LEGACY_OLDER "Buildfile.workspace"

/* Nama lama file project single (nama resmi Ruby). */
#define PROJECT_FILENAME SATRIA_FILENAME
#define PROJECT_FILENAME_LEGACY "Buildfile"

/* Folder tempat Buildfile hasil sintesis disimpan (stabil, di root
   workspace) agar cache config & fast path tidak miss tiap run. */
#define WORKSPACE_SYNTH_DIR ".satria/workspace"

/*
 * Jalankan mode workspace untuk command `cmd` ("build", "clean", atau
 * "compdb" = tulis CompDB gabungan tanpa membangun).
 * only: NULL/"" = semua proyek sesuai urutan depends_on; selain itu hanya
 * proyek itu (+ dependency-nya). Build selektif TIDAK membuat paket release
 * kecuali releaseSel diberikan.
 * releaseSel: `-- key=value[,key=value...]` (mis. "version=0.6.0") — OVERRIDE
 * setting release untuk run ini; konfigurasi dasar tetap dari section
 * release.* di WsBuildfile dan section itu tidak wajib ada. `name=<nama>`
 * adalah nama paket release (bukan nama proyek) dan divalidasi sebagai nama;
 * `target=tar|deb` diterima sebagai sinonim lama `format=`. NULL/"" = build
 * seluruh workspace; release hanya jalan bila section release.* ada.
 * withCdeps: `--with-cdeps` — build selektif (`only`) ikut menarik provider
 * cdeps (ketergantungan compile/link) ke closure; tanpa selektor sifatnya
 * no-op. Default false: cdeps tidak pernah memperluas closure (kontrak lama).
 * Return code gaya main(): 0 sukses, 1 gagal, 130 interupsi.
 */
int workspaceRun(const char *cmd, int jobs, const char *only, const char *releaseSel,
                 bool withCdeps);

/*
 * workspaceEnumerate — baca+validasi WsBuildfile di `wsDir` (parse, topo
 * sort, validasi release) lalu ENUMErasikan saja: cekBuildfile menunjukkan
 * apakah Buildfile project `<wsDir>/<name>/Buildfile` atau file `.Buildfile`
 * hasil sintesis ada (dipakai `satria profile workspace=` untuk menghitung
 * proyek tanpa menjalankan build apa pun).
 * projectNames[count] diisi pointer ke buffer internal model (valid selama
 * panggilan; TIDAK perlu dibebaskan oleh pemanggil).
 * Return 0 sukses; 1 bila file tidak ada / parse / validasi gagal.
 */
int workspaceEnumerate(const char *wsDir, int *count, const char **projectNames,
                       int maxProjects);

/* true bila file workspace (Satriafile dengan `use workspace`, atau nama
   lama WsBuildfile/Buildfile.ws/Buildfile.workspace) ada di cwd. */
bool workspaceFileExists(void);

/* Nama file project/workspace yang harus dipakai di cwd (tanpa -f):
   Satriafile diutamakan (mode dari baris `use`), lalu nama lama. NULL bila
   tidak ada kandidat. projectConfigFileName memperingatkan saat memakai
   `Buildfile` lama; workspaceConfigFileName diam (peringatan dicetak
   workspaceFileName saat workspace benar-benar dimuat). */
const char *projectConfigFileName(void);
const char *workspaceConfigFileName(void);

/* true bila pilot router-centric (SATRIA_PLAN, default aktif) aktif. Dipakai jalur
   single-project agar memakai transaksi stage cache yang sama dengan
   workspace tanpa mengubah perilaku default. */
bool workspaceRouterPilotActive(void);

/*
 * wsMemberCwdDetect — true bila cwd berada DI DALAM direktori proyek anggota
 * sebuah workspace INDUK (WsBuildfile di parent; keanggotaan divalidasi
 * lewat model — file workspace di parent saja tidak cukup; design/
 * workspace_v1.md aturan 1 & 5). Mengisi wsRootOut (root workspace induk)
 * dan memberOut (nama proyek anggota) bila true. Cwd pada root workspace
 * sendiri selalu false — jalur mode workspace biasa yang menanganinya.
 */
bool wsMemberCwdDetect(char *wsRootOut, size_t wsRootN, char *memberOut, size_t memberN);

/*
 * wsStateFileExists — true bila cache fingerprint workspace
 * (.satria/caches/fingerprint.cache) ada. Dipakai bootstrap.c hanya untuk
 * status cold kasar di SATRIA_STATUS; keputusan no-op sebenarnya diambil
 * wsCacheNoopValid di workspaceRun (opts.cache -> fingerprint.cache).
 * workspace.state (gerbang legacy) sudah tidak ditulis.
 */
bool wsStateFileExists(void);

/* Nama file workspace yang terdeteksi di cwd — WORKSPACE_FILENAME dulu,
   lalu WORKSPACE_FILENAME_DEPRECATED, lalu WORKSPACE_FILENAME_LEGACY; NULL
   bila tak ada ketiganya. Nama terdepan menang bila beberapa ada. Dipakai
   supaya pesan error & sintesis menyebut nama file yang benar-benar
   dipakai. */
const char *workspaceFileName(void);

#endif /* SATRIA_V0_1_0_USES_WORKSPACE_H */
