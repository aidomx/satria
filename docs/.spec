root: .
name: satriadocs
author: aidomx
version: "1.0"

target: web
arch: unknown
debug: true
release: false

settings: { host: "127.0.0.1", port: 5173 }

# Dokumentasi ditulis sebagai markdown di res/ — dirender modul markdown.
view.engine: markdown

# `rupa go build` meng-crawl route serve.rp dan menulis hasilnya ke dist/.
# Tidak perlu build.rp: route dev yang sama dipakai ulang untuk emisi.
build: "{root}/dist"

hot.reload: true
hot.list: [
  "app",
  "serve.rp",
  "res",
  "styles",
]
