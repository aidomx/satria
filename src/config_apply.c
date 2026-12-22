/*
 * config_apply — penerapan konfigurasi Buildfile: parser baris (section,
 * dua level nesting, key/value) dan penerapannya ke Config, ditutup
 * loadConfigEx/loadConfig (finalisasi + cache).
 * Dipisah dari config.c (audit refactor: berkas kandidat >600 baris).
 */
#include "config.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg/config_cache.h"
#include "compile.h"
#include "embed.h"
#include "pack/pack_internal.h"
#include "uses/alias.h"
#include "uses/use.h"

#define SECTION_LEN 64

#include "portability.h"
#include "util.h"
/* ==================== Penerapan konfigurasi ==================== */

/* Salin nilai path Buildfile ke Config; placeholder `{user}` diekspansi. */
static void copyCfgPath(char *dst, size_t n, const char *value) {
  char expanded[SATRIA_MAX_PATH * 2];
  if (expandUserPath(value, expanded, sizeof(expanded))) {
    copyStr(dst, n, expanded);
    return;
  }
  fprintf(stderr, "satria: cannot expand user path '%s' (HOME/USERPROFILE not set?)\n", value);
  copyStr(dst, n, value);
}

/*
 * Buildfile sengaja berupa file konfigurasi YAML-like kecil. Kita hanya
 * mem-parse subset yang dimiliki satria: section, dua level nesting, dan
 * pasangan key/value skalar (mis. embedded -> archive -> with). Opsi yang
 * tidak dikenal tetap aman diabaikan.
 */
static void configApply(Config *c, const char *section, const char *sub, const char *subsub,
                        const char *key, const char *value) {
  if (!c || !key || !value) return;
  bool b;

  if (!section) { /* skalar top-level */
    if (strcmp(key, "root") == 0)
      copyStr(c->root, sizeof(c->root), value);
    else if (strcmp(key, "std") == 0)
      copyStr(c->std, sizeof(c->std), value);
    else if (strcmp(key, "log") == 0 && parseBool(value, &b))
      c->logEnabled = b;
    else if (strcmp(key, "foreground") == 0 && parseBool(value, &b))
      c->foreground = b;
    else if (strcmp(key, "background") == 0 && parseBool(value, &b))
      c->background = b; /* design/background.md §1 */
    else if (strcmp(key, "target") == 0)
      copyStr(c->target, sizeof(c->target),
              value); /* Key bare hasil sintesis WsBuildfile (prefix projects.<n>. dan
       aliasnya dilepas): name/version/files/output/... -> pack. Tanpa
       files/output proyek biasa tidak terpengaruh (pack tak aktif). */
    else if (strcmp(key, "extension") == 0)
      copyStr(c->extension, sizeof(c->extension),
              value); /* ekstensi konten proyek (arsip/embed non-C) */
    else if (strcmp(key, "name") == 0 || strcmp(key, "version") == 0 ||
             strcmp(key, "output") == 0 || strcmp(key, "compress") == 0 ||
             strcmp(key, "optimize") == 0 ||
             strcmp(key, "checksum") == 0 || strcmp(key, "format") == 0 ||
             strcmp(key, "files") == 0 || strcmp(key, "exclude") == 0)
      packApply(c, key, value);
    return;
  }

  if (strcmp(section, "clean") == 0) {
    /* clean.compdb (dulu clean.compileCommands — nama lama tetap diterima,
       selaras clean.build yang dulu clean.buildDir). */
    if (strcmp(key, "build") == 0 && parseBool(value, &b))
      c->cleanBuildDir = b;
    else if ((strcmp(key, "compdb") == 0 || strcmp(key, "compileCommands") == 0) &&
             parseBool(value, &b))
      c->cleanCompileCommands = b;
    return;
  }

  if (strcmp(section, "std") == 0) {
    /* std.<target> (design/flags.md) — suffix, bukan key std biasa;
       skalar, jadi di-merge sebagai override saat finalize. */
    int t = sfxTarget(key);
    if (t >= 0) copyStr(c->sfxStd[t], sizeof(c->sfxStd[t]), value);
    return;
  }

  if (strcmp(section, "progress") == 0) {
    if (strcmp(key, "bar") == 0 && parseBool(value, &b))
      c->progressBar = b;
    else if (strcmp(key, "error") == 0)
      c->progressErrorAlways = (strcmp(value, "always") == 0);
    return;
  }

  if (strcmp(section, "output") == 0) {
    if (strcmp(key, "binary") == 0 && parseBool(value, &b)) c->binary = b;
    if (strcmp(key, "binaryName") == 0)
      copyStr(c->outBinaryName, sizeof(c->outBinaryName), value);
    else if (strcmp(key, "binaryDir") == 0)
      copyStr(c->outBinaryDir, sizeof(c->outBinaryDir), value);
    else if (strcmp(key, "buildDir") == 0)
      copyStr(c->outBuildDir, sizeof(c->outBuildDir), value);
    else if (strcmp(key, "compileCommands") == 0)
      copyStr(c->outCompileCommands, sizeof(c->outCompileCommands), value);
    else if (strcmp(key, "libraryName") == 0) {
      /* output.libraryName menandai library diminta + menetapkan namanya. */
      c->libRequested = true;
      c->libStatic = true;
      copyStr(c->outLibName, sizeof(c->outLibName), value);
    } else if (strcmp(key, "libDir") == 0)
      copyStr(c->outLibDir, sizeof(c->outLibDir), value);
    else if (strcmp(key, "libraryStatic") == 0 && parseBool(value, &b))
      c->libStatic = b;
    else if (strcmp(key, "libraryShared") == 0 && parseBool(value, &b)) {
      c->libShared = b;
      if (b) c->libRequested = true;
    }
    return;
  }

  if (strcmp(section, "embedded") == 0) {
    /* sub adalah nama entri (key apa pun pilihan project); lazily ditambahkan */
    if (!sub) return;

    EmbeddedEntry *e = NULL;
    for (int i = 0; i < c->embCount; i++) {
      if (strcmp(c->emb[i].name, sub) == 0) {
        e = &c->emb[i];
        break;
      }
    }
    if (!e) {
      if (c->embCount >= MAX_EMBEDDED) return;
      e = &c->emb[c->embCount++];
      memset(e, 0, sizeof(*e));
      copyStr(e->name, sizeof(e->name), sub);
      e->enable = true;
      e->tar = true;
      copyStr(e->archiveDir, sizeof(e->archiveDir), "modules");
      copyStr(e->archiveName, sizeof(e->archiveName), sub);
      copyStr(e->ext, sizeof(e->ext), "gz");
      listAdd(&e->excludes, ".git");
      /* State/cache satria bukan aset: tanpa exclude ini scan freshness
         menganggap arsip basi setiap run (folder .satria berubah) dan
         tar diulang percuma — biaya no-op workspace membesar. */
      listAdd(&e->excludes, ".satria");
    }

    if (subsub && strcmp(subsub, "with") == 0) {
      if (strcmp(key, "tar") == 0 && parseBool(value, &b))
        e->tar = b;
      else if (strcmp(key, "ext") == 0)
        copyStr(e->ext, sizeof(e->ext), value);
    } else if (subsub && strcmp(subsub, "archive") == 0) {
      if (strcmp(key, "exclude") == 0) addCommaList(&e->excludes, value);
    } else if (strcmp(key, "src") == 0) {
      copyCfgPath(e->src, sizeof(e->src), value);
    } else if (strcmp(key, "extract") == 0) {
      copyCfgPath(e->extract, sizeof(e->extract), value);
    } else if (strcmp(key, "pattern") == 0) {
      copyStr(e->pattern, sizeof(e->pattern), value);
    } else if (strcmp(key, "extension") == 0) {
      /* Override per-entri untuk ekstensi input freshness. */
      copyStr(e->extension, sizeof(e->extension), value);
    } else if (strcmp(key, "enable") == 0 && parseBool(value, &b)) {
      e->enable = b;
    } else if (strcmp(key, "dir") == 0) {
      copyCfgPath(e->archiveDir, sizeof(e->archiveDir), value);
    } else if (strcmp(key, "name") == 0) {
      copyStr(e->archiveName, sizeof(e->archiveName), value);
    } else if (strcmp(key, "file") == 0) {
      /* embedded.<n>.file: pakai arsip jadi (skip tar). Ditangani lebih
         lanjut di configFinalizeEntry. */
      e->usePrebuilt = true;
      copyCfgPath(e->prebuiltPath, sizeof(e->prebuiltPath), value);
    } else if (strcmp(key, "variable") == 0) {
      /* Override prefix macro EMBED_<N>_ — mis. BUILTIN_MODULES. */
      copyStr(e->variable, sizeof(e->variable), value);
    } else if (strcmp(key, "key") == 0) {
      /* Kunci getEmbed("<key>"); default = nama entri (design/embedded.md). */
      copyStr(e->key, sizeof(e->key), value);
    } else if (strcmp(key, "type") == 0) {
      /* Label type di struct Embedded; default disimpulkan saat codegen. */
      copyStr(e->type, sizeof(e->type), value);
    }
    return;
  }

  if (strcmp(section, "pack") == 0) {
    /* Proyek pengemasan: pack.<key> (name/version/output/...),
       pack.files (daftar koma), atau pack.deb.<key>. */
    if (sub && strcmp(sub, "deb") == 0) {
      packApplyDeb(c, key, value);
      return;
    }
    packApply(c, key, value);
    return;
  }

  if (strcmp(section, "release") == 0) {
    /* Section release.* — kekuatan pack penuh, scope workspace/proyek
       (design/release.md revisi 2). Model identik dengan pack.*, jadi
       cukup dilaporkan sebagai pack. Pencetus section ini adalah
       pengaktif pack: sekali release.* diset, fase release berjalan. */
    if (sub && strcmp(sub, "deb") == 0) {
      packApplyDeb(c, key, value);
    } else {
      packApply(c, key, value);
    }
    c->pack.requested = true;
    c->releaseSection = true;
    return;
  }

  if (strcmp(section, "deb") == 0) {
    /* Key bare deb.<key> (hasil sintesis WsBuildfile: kunci
       `deb.maintainer = ...` di-rute sebagai section "deb"). */
    packApplyDeb(c, key, value);
    return;
  }

  if (strcmp(section, "archive") == 0) {
    /*
     * Proyek kemasan (workspace): memproduksi arsip saja, tanpa binary.
     * Key set ini MEMAKAI entri embedded sebagai penyimpanan setting tar
     * (nama/with.tar/with.ext/dir), memakai arsip jadi via file, lalu
     * menonaktifkan binary (output.binary = false secara implisit).
     * Aset yang diarsipkan: archive.src.
     */
    if (!c->embCount) {
      if (c->embCount >= MAX_EMBEDDED) return;
      EmbeddedEntry *e = &c->emb[c->embCount++];
      memset(e, 0, sizeof(*e));
      copyStr(e->name, sizeof(e->name), "archive");
      e->enable = true;
      e->tar = true;
      copyStr(e->archiveDir, sizeof(e->archiveDir), "dist");
      copyStr(e->archiveName, sizeof(e->archiveName), "archive");
      copyStr(e->ext, sizeof(e->ext), "gz");
      copyStr(e->pattern, sizeof(e->pattern), "");
      listAdd(&e->excludes, ".git");
      listAdd(&e->excludes, ".satria"); /* state/cache satria bukan aset */
    }
    EmbeddedEntry *e = &c->emb[0];

    if (subsub && strcmp(subsub, "with") == 0) {
      if (strcmp(key, "tar") == 0 && parseBool(value, &b))
        e->tar = b;
      else if (strcmp(key, "ext") == 0)
        copyStr(e->ext, sizeof(e->ext), value);
      return;
    }
    if (strcmp(key, "with") == 0) {
      /* with = tar | tar, gz | tar, xz | with.tar = true + with.ext = <e>
       * `tar` polos (tanpa koma) = tar TANPA kompresi: ext default "gz"
       * harus dikosongkan, otherwise buildEmbeddedArchiveEntry memilih
       * flag `z` (tar czf) dan nama arsip tetap <name>.tar.gz (bug).
       */
      char buf[128];
      copyStr(buf, sizeof(buf), value);
      char *comma = strchr(buf, ',');
      if (comma) {
        *comma = '\0';
        char *format = trim(buf);
        char *ext = trim(comma + 1);
        e->tar = strcmp(format, "tar") == 0;
        copyStr(e->ext, sizeof(e->ext), ext);
      } else if (strcmp(trim(buf), "tar") == 0) {
        e->tar = true;
        e->ext[0] = '\0'; /* tanpa .tar.<ext> — tar murni */
      } else {
        e->tar = false;
        copyStr(e->ext, sizeof(e->ext), trim(buf));
      }
      return;
    }
    if (strcmp(key, "exclude") == 0) {
      addCommaList(&e->excludes, value);
      return;
    }
    if (strcmp(key, "src") == 0) {
      copyCfgPath(e->src, sizeof(e->src), value);
    } else if (strcmp(key, "pattern") == 0) {
      copyStr(e->pattern, sizeof(e->pattern), value);
    } else if (strcmp(key, "extension") == 0) {
      /* Ekstensi input freshness khusus proyek arsip; isi arsip tetap
         mengikuti pattern/exclude. */
      copyStr(e->extension, sizeof(e->extension), value);
    } else if (strcmp(key, "name") == 0) {
      copyStr(e->archiveName, sizeof(e->archiveName), value);
    } else if (strcmp(key, "dir") == 0) {
      copyCfgPath(e->archiveDir, sizeof(e->archiveDir), value);
    }
    c->binary = false; /* proyek kemasan tidak memproduksi binary */
    c->libRequested = false;
    return;
  }
}

static void listForSection(Config *c, const char *section, const char *sub, const char *item) {
  int sfx = sfxTarget(sub);
  if (strcmp(section, "sources") == 0)
    listAdd(&c->sources, item);
  else if (strcmp(section, "flags") == 0) {
    if (sfx >= 0)
      listAdd(&c->sfxFlags[sfx], item);
    else
      listAdd(&c->flags, item);
  } else if (strcmp(section, "defines") == 0) {
    if (sfx >= 0)
      listAdd(&c->sfxDefines[sfx], item);
    else
      listAdd(&c->defines, item);
  } else if (strcmp(section, "library") == 0) {
    if (sfx >= 0)
      listAdd(&c->sfxLibrary[sfx], item);
    else
      listAdd(&c->libraries, item); /* flat + nama tak dikenal (default, ...) */
  } else if (strcmp(section, "compiler") == 0)
    listAdd(&c->compilers, item);
  else if (strcmp(section, "exclude") == 0)
    listAdd(&c->excludes, item);
  else if (strcmp(section, "headers") == 0) {
    if (sub && strcmp(sub, "internal") == 0)
      listAdd(&c->headerInternal, item);
    else if (sfx >= 0)
      listAdd(&c->sfxHeaders[sfx], item);
    else
      listAdd(&c->headerPublic, item);
  } else if (strcmp(section, "pack") == 0) {
    /* Format colon: section pack + item list = entri pack.files. */
    listAdd(&c->pack.files, item);
  }
}

/*
 * configApplyResolved — routing SATU baris `key = value` format `use
 * project` SETELAH alias di-resolve: key bertitik dipecah menjadi
 * section/sub/subsub, lalu dirutekan ke listForSection (section list:
 * sources/flags/compiler/exclude/headers/library/defines — value dipotong
 * koma di tempat) atau configApply (section lain). key & value MUTABLE dan
 * dipotong di tempat — pemanggil menyiapkan buffer sendiri.
 */
static void configApplyResolved(Config *c, char *key, char *v) {
  char *parts[8];
  int np = 0;
  for (char *tok = key; tok && np < 8;) {
    char *dot = strchr(tok, '.');
    parts[np++] = tok;
    if (!dot) break;
    *dot = '\0';
    tok = dot + 1;
  }

  bool isListSection = strcmp(parts[0], "sources") == 0 || strcmp(parts[0], "flags") == 0 ||
                       strcmp(parts[0], "compiler") == 0 || strcmp(parts[0], "exclude") == 0 ||
                       strcmp(parts[0], "headers") == 0 || strcmp(parts[0], "library") == 0 ||
                       strcmp(parts[0], "defines") == 0;
  if (isListSection) {
    if (!*v) return;
    for (char *save = v;;) {
      char *comma = strchr(save, ',');
      if (comma) *comma = '\0';
      char *item = trim(save);
      if (*item) listForSection(c, parts[0], np >= 2 ? parts[1] : NULL, item);
      if (!comma) break;
      save = comma + 1;
    }
    return;
  }

  if (np == 1)
    configApply(c, NULL, NULL, NULL, parts[0], v);
  else if (np == 2)
    configApply(c, parts[0], NULL, NULL, parts[1], v);
  else if (np == 3)
    configApply(c, parts[0], parts[1], NULL, parts[2], v);
  else if (np == 4)
    configApply(c, parts[0], parts[1], parts[2], parts[3], v);
  else if (np >= 5 && strcmp(parts[np - 2], "with") == 0)
    configApply(c, parts[0], parts[1], "with", parts[np - 1], v);
}

void configApplyLine(Config *c, const char *key, const char *value) {
  if (!c || !key || !value) return;
  char k[256], v[2048];
  if (strlen(key) >= sizeof(k)) return;
  copyStr(k, sizeof(k), key);
  copyStr(v, sizeof(v), value);
  configApplyResolved(c, k, v);
}

static void parseLine(Config *c, char *section, char *sub, char *subsub, int *subIndent,
                      int *subsubIndent, char *text, int indent, bool useAlias) {
  bool isItem = text[0] == '-';
  if (isItem) text = trim(text + 1);

  /* ---- format `use alias` / `use project`: key = value (kualifikasi
     titik, alias aktif) ----
     Baris `X as Y` = definisi alias, bukan pengaturan. Baris `a = b`:
     key tanpa titik mewarisi prefix section aktif (baris menjorok), lalu
     alias di-resolve, dan hasilnya dirutekan ke configApply/listForSection
     yang sama dengan format lama — tidak ada jalur konfigurasi kedua.
     `use project` adalah nama baru untuk jalur ini; `use alias` tetap
     diterima (kompatibilitas). */
  if (useAlias && !isItem) {
    /* Format baru menerima komentar // (selain # yang sudah dibuang
       loadConfig). Dipotong sebelum apapun — nilai berisi "//" (URL) tak
       didukung di format ini. */
    char *slash2 = strstr(text, "//");
    if (slash2) *slash2 = '\0';
    if (!*trim(text)) return;

    if (aliasLineAdd(&c->aliases, text)) return;
    char *eq = strchr(text, '=');
    if (eq) {
      *eq = '\0';
      char *k = trim(text);
      char *v = trim(eq + 1);
      if (!*k) return;

      char key[ALIAS_KEY_MAX];
      if (strlen(k) >= sizeof(key)) return; /* key tidak masuk akal — abaikan */
      copyStr(key, sizeof(key), k);
      if (indent > 0 && section[0] && !strchr(key, '.')) {
        char qual[3 * SECTION_LEN + 4];
        if (subsub[0])
          snprintf(qual, sizeof(qual), "%s.%s.%s", section, sub, subsub);
        else if (sub[0])
          snprintf(qual, sizeof(qual), "%s.%s", section, sub);
        else
          snprintf(qual, sizeof(qual), "%s", section);
        char full[sizeof(qual) + sizeof(key)];
        snprintf(full, sizeof(full), "%s.%s", qual, key);
        copyStr(key, sizeof(key), full);
      }
      aliasResolve(&c->aliases, key, sizeof(key));
      configApplyResolved(c, key, v);
      return;
    }
    /* tanpa '=' dan tanpa ' as ': jatuh ke jalur parse lama di bawah */
  }

  char *colon = strchr(text, ':');
  if (!colon) {
    if (!isItem || !section[0]) return; /* teks nyasar, abaikan */
    listForSection(c, section, sub[0] ? sub : NULL, text);
    return;
  }

  *colon = '\0';
  char *key = trim(text);
  char *value = trim(colon + 1);

  if (!*value) {
    if (indent == 0) {
      snprintf(section, SECTION_LEN, "%s", key);
      sub[0] = '\0';
      subsub[0] = '\0';
    } else if (!sub[0] || indent <= *subIndent) {
      snprintf(sub, SECTION_LEN, "%s", key);
      *subIndent = indent;
      subsub[0] = '\0';
    } else {
      snprintf(subsub, SECTION_LEN, "%s", key);
      *subsubIndent = indent;
    }
    return;
  }

  if (indent == 0) {
    configApply(c, NULL, NULL, NULL, key, value);
    return;
  }
  if (!section[0]) return;
  if (subsub[0] && indent > *subsubIndent)
    configApply(c, section, sub, subsub, key, value);
  else
    configApply(c, section, sub, NULL, key, value);
}

/* ---- release.files/pack.files multi-baris -------------------------------
   Nilai daftar boleh ditulis berlanjut dengan indentasi (spasi/tab):

       release.files = bin/satria:bin/satria,
                       README.md:share/satria/README.md

   Baris lanjutan digabung dengan koma; koma/spasi/tab pemisah tidak pernah
   ikut menjadi nama entri. Tanpa ini baris lanjutan dibuang diam-diam dan
   hanya entri pertama yang masuk paket. */
static void filesContAppend(char *buf, size_t n, size_t *len, const char *item) {
  char tmp[2048];
  copyStr(tmp, sizeof(tmp), item);
  char *s = trim(tmp);
  size_t l = strlen(s);
  while (l > 0 && (s[l - 1] == ',' || s[l - 1] == ' ' || s[l - 1] == '\t')) s[--l] = '\0';
  s = trim(s);
  if (!*s) return;
  int w = snprintf(buf + *len, *len < n ? n - *len : 0, "%s%s", *len ? ", " : "", s);
  if (w > 0) {
    size_t add = (size_t)w;
    *len = (*len + add < n) ? *len + add : n - 1;
  }
}

/* Nama release single-project: aturan sama dengan wsValidName. */
static bool releaseNameValid(const char *s) {
  if (!s || !*s) return false;
  for (const char *p = s; *p; p++) {
    char ch = *p;
    bool ok = (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
              (ch >= '0' && ch <= '9') || ch == '_' || ch == '-';
    if (!ok) return false;
  }
  return true;
}

/* Terapkan `satria release -- key=value[,key=value...]` ke Config yang sudah
   difinalisasi. Override hanya untuk run ini: dipanggil SETELAH cache ditulis
   (jalur parse) atau sesudah cache dimuat, jadi tidak pernah dipersistenkan. */
static bool releaseOverrideApply(Config *c) {
  const char *sel = cliReleaseOverride();
  if (!sel || !*sel) return true;

  /* Satu run bisa memuat Config lebih dari sekali (peek background lalu
     build); pesan validasi cukup sekali, dan run tetap gagal. */
  static bool warned = false;
  const char *p = sel;
  while (*p) {
    char pair[1024];
    const char *comma = strchr(p, ',');
    size_t len = comma ? (size_t)(comma - p) : strlen(p);
    if (len == 0 || len >= sizeof(pair)) {
      if (!warned) fprintf(stderr, "satria: release: override tidak valid\n");
      warned = true;
      return false;
    }
    memcpy(pair, p, len);
    pair[len] = '\0';
    char *eq = strchr(pair, '=');
    if (!eq) {
      if (!warned)
        fprintf(stderr,
                "satria: release: override '%s' tidak valid (pakai key=value, mis. version=1.0)\n",
                trim(pair));
      warned = true;
      return false;
    }
    *eq = '\0';
    char *k = trim(pair);
    char *v = trim(eq + 1);
    const char *key = strcmp(k, "target") == 0 ? "format" : k;
    if (strcmp(key, "format") == 0 && *v && strcmp(v, "tar") != 0 &&
        strcmp(v, "deb") != 0 && strcmp(v, "none") != 0) {
      if (!warned) fprintf(stderr, "satria: release: format '%s' tidak dikenal (tar, deb)\n", v);
      warned = true;
      return false;
    }
    if (strcmp(key, "name") == 0 && !releaseNameValid(v)) {
      if (!warned) fprintf(stderr, "satria: release: nama release '%s' tidak valid\n", v);
      warned = true;
      return false;
    }
    if (strncmp(key, "deb.", 4) == 0)
      packApplyDeb(c, key + 4, v);
    else
      packApply(c, key, v);
    if (!comma) break;
    p = comma + 1;
  }
  configReleaseDefaults(c);
  return true;
}

bool loadConfigEx(Config *c, const char *path, bool cacheWrite) {
  char cachePath[SATRIA_MAX_PATH];
  cfgCachePathFor(path, cachePath, sizeof(cachePath));

  /* Cache validation only stats Buildfile; the Buildfile itself is not opened
     on a cache hit. */
  if (cfgCacheLoad(c, path, cachePath)) return releaseOverrideApply(c);

  /* A corrupt/stale cache may have partially populated c before failing. */
  *c = configDefaults();

  FILE *fp = fopen(path, "rb");
  if (!fp) {
    fprintf(stderr, "satria: cannot open %s\n", path);
    return false;
  }

  char line[1024];
  char section[SECTION_LEN] = {0};
  char sub[SECTION_LEN] = {0};
  char subsub[SECTION_LEN] = {0};
  int subIndent = 0, subsubIndent = 0;
  /* Format baru: `use alias` (nama lama) atau `use project` (nama baru,
     sinonim persis) — tanpa baris itu, parse lama. */
  bool useAlias = false;
  /* Penampung release.files/pack.files yang nilainya berlanjut. */
  bool filesOpen = false;
  char filesKey[64] = "";
  char filesVal[4096] = "";
  size_t filesLen = 0;
  while (fgets(line, sizeof(line), fp)) {
    char *comment = strchr(line, '#');
    if (comment) *comment = '\0';

    int indent = 0;
    for (char *q = line; *q && (*q == ' ' || *q == '\t'); q++)
      indent += (*q == '\t') ? 2 : 1;

    char *text = trim(line);
    if (!*text) continue;

    /* Baris lanjutan daftar file: indentasi menandakan masih bagian nilai.
       Baris setting baru (ada '=') atau alias level-0 menutup daftar. */
    char *eq = strchr(text, '=');
    if (!eq) {
      if (filesOpen && indent > 0) {
        filesContAppend(filesVal, sizeof(filesVal), &filesLen, text);
        continue;
      }
    }
    if (filesOpen) {
      configApplyLine(c, filesKey, filesVal);
      filesOpen = false;
      filesLen = 0;
    }
    /* Awal daftar: nilai kosong atau sudah berisi entri (trailing comma). */
    if (eq) {
      char kbuf[256];
      copyStr(kbuf, sizeof(kbuf), text);
      *strchr(kbuf, '=') = '\0';
      char *k = trim(kbuf);
      if (strcmp(k, "release.files") == 0 || strcmp(k, "pack.files") == 0) {
        copyStr(filesKey, sizeof(filesKey), k);
        filesOpen = true;
        filesLen = 0;
        filesVal[0] = '\0';
        filesContAppend(filesVal, sizeof(filesVal), &filesLen, trim(eq + 1));
        continue;
      }
    }
    if (indent == 0) {
      if (useLineMode(text) == USE_PROJECT) {
        useAlias = true;
        /* Alias bawaan format `use alias`/`use project` (design/compile.md
           §4: quick.conf memakai o.buildDir TANPA baris `output as o`).
           Konvensi yang sama dengan Buildfile standar satria. Alias pertama
           menang, jadi definisi user TIDAK menimpa tiga ini — dokumen
           konfigurasi yang menambah alias lain tetap berlaku normal. */
        aliasListAdd(&c->aliases, "output", "o");
        aliasListAdd(&c->aliases, "clean", "c");
        aliasListAdd(&c->aliases, "library", "lib");
        /* `use project <lang>`: bahasa dideklarasikan — menang atas deteksi
           isi tree (proyek C tidak memungut .cpp; lihat configWalkSources). */
        const char *lang = useLineLang(text);
        if (lang[0]) {
          c->langDeclared = true;
          c->langCpp = strcmp(lang, "cpp") == 0;
        }
        continue;
      }
      /* `use project <arg>` dengan bahasa di luar c|cpp|c++: JANGAN dibuang
         diam-diam — pengguna mengira bahasanya terkunci padahal walk tetap
         memakai deteksi otomatis. Barisnya tetap tidak dipakai (perilaku lama),
         tapi sekarang dilaporkan. */
      if (useLineLangArg(text)) {
        const char *arg = useLineLangArg(text);
        char bad[32];
        size_t bl = 0;
        while (arg[bl] && arg[bl] != ' ' && arg[bl] != '\t' && bl + 1 < sizeof(bad)) {
          bad[bl] = arg[bl];
          bl++;
        }
        bad[bl] = '\0';
        if (bl > 0) {
          /* Buildfile bisa di-parse lebih dari sekali per run (config utama +
             fingerprint): peringatkan sekali saja untuk isi yang sama. */
          static char warned[128];
          char msg[128];
          snprintf(msg, sizeof(msg), "%s|%s", path, bad);
          if (strcmp(msg, warned) != 0) {
            copyStr(warned, sizeof(warned), msg);
            fprintf(stderr,
                    "satria: %s: bahasa '%s' pada baris use project tidak dikenal "
                    "(pakai: c | cpp | c++) — baris diabaikan, bahasa dideteksi otomatis\n",
                    path, bad);
          }
        }
      }
      /* `use workspace` / `use` tak dikenal: baris `use` BUKAN setting —
         jangan biarkan jatuh ke parse lama sebagai section. */
      if (strncmp(text, "use", 3) == 0 && (text[3] == '\0' || text[3] == ' ')) continue;
    }
    parseLine(c, section, sub, subsub, &subIndent, &subsubIndent, text, indent, useAlias);
  }
  if (filesOpen) configApplyLine(c, filesKey, filesVal);
  fclose(fp);
  configFinalize(c);
  if (cacheWrite) cfgCacheSave(c, path, cachePath);
  /* Override CLI sengaja sesudah simpan cache: cache = konfigurasi dasar. */
  return releaseOverrideApply(c);
}

bool loadConfig(Config *c, const char *path) { return loadConfigEx(c, path, true); }
