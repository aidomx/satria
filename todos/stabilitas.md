# Stabilitas satria

Menentukan kualitas **satria** menjelang v1.0.0, yang fokus sebelumnya adalah membangun kemampuan **satria**, sekarang fokusnya memastikan seluruh kemampuan yang sudah dibangun benar-benar terdefinisi, konsisten, dapat dipahami, dan bisa diandalkan pengguna.

## Enam pekerjaan yang saling berkaitan:

| Prioritas | Pekerjaan                  | Tujuan                                                                                       |
| --------- | -------------------------- | -------------------------------------------------------------------------------------------- |
| 1         | Dokumentasi ID dan EN      | Pengguna dapat memahami dan menggunakan Satria dalam kedua bahasa                            |
| 2         | Pemetaan maps/             | Memahami seluruh hubungan domain dan alur eksekusi                                           |
| 3         | Sinkronisasi design/       | Desain mencerminkan implementasi aktual                                                      |
| 4         | Audit problems/            | Tidak membawa masalah usang atau melupakan masalah terbuka                                   |
| 5         | Audit daftar pekerjaan     | Tidak ada pekerjaan selesai yang masih dianggap terbuka atau pekerjaan penting yang terlewat |
| 6         | Stabilitas dan peningkatan | Mempertahankan hasil v0.6.8 sekaligus mencari peningkatan yang terbukti aman                 |

Keenam pekerjaan ini tidak dikerjakan sebagai enam proyek terpisah.

Contohnya, ketika memetakan satu domain di `maps/`, kita sekaligus bisa menemukan:

- Apakah implementasinya sesuai `design/`?
- Apakah ada masalah terkait di `problems/`?
- Apakah ada pekerjaan yang belum selesai?
- Apakah dokumentasi pengguna menjelaskan perilakunya dengan benar?
- Apakah pengujiannya cukup untuk menjaga kestabilannya?

Dengan begitu, satu audit menghasilkan beberapa pembaruan yang saling terverifikasi.

## Prinsip kerja untuk menjaga stabilitas **satria**:
- Audit sebelum mengubah.
- Source menentukan perilaku aktual.
- Design menentukan perilaku yang dimaksudkan.
- Maps menjelaskan hubungan dan alur.
- Problems dan todos mencatat pekerjaan serta persoalan yang belum terselesaikan.
- Dokumentasi pengguna menjelaskan perilaku yang benar-benar tersedia.
- Setiap perubahan harus mempertahankan atau meningkatkan kestabilan yang sudah ada.

**Satria** tidak membutuhkan banyak fitur baru untuk mendekati v1.0.0. **Satria** membutuhkan kepastian bahwa apa yang sudah dimilikinya memang bekerja sebagaimana mestinya, dan pengguna bisa memahaminya tanpa harus membongkar source code.

