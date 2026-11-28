# SMART HEIGHT SYSTEM — Pengukur Tinggi Badan Otomatis ESP8266

Aplikasi IoT pengukur tinggi badan otomatis berbasis **ESP8266 NodeMCU**, sensor ultrasonik **HC-SR04**, **LCD I2C QAPASS 16x2**, dan **buzzer**. Website dashboard disajikan **langsung dari ESP8266** (tanpa hosting, Firebase, Google Apps Script, server PC, atau API eksternal).

> ⚠️ **Catatan penting:** Hasil adalah **simulasi pemeriksaan awal**, bukan keputusan kelulusan resmi TNI/Polri. Ketentuan tinggi badan wajib mengikuti pengumuman penerimaan resmi pada tahun dan jalur seleksi yang dipilih. Nilai yang belum tersedia sengaja **tidak diarang** — harus diisi manual.

---

## 1. Daftar file

| File | Fungsi |
|---|---|
| `SMART_HEIGHT_ESP8266.ino` | Firmware utama. Sudah memuat HTML/CSS/JS di `PROGMEM` → **cukup upload file ini**. |
| `index.html` | Sumber tampilan dashboard (untuk diedit). |
| `style.css` | Sumber desain (navy + putih + emas, responsif). |
| `script.js` | Sumber logika dashboard & Fetch API. |
| `tools/sync_progmem.py` | utilitas opsional untuk menyalin 3 file web ke dalam `.ino` setelah diedit. |
| `README.md` | Panduan ini. |

Struktur direktori:

```
SMART_HEIGHT_ESP8266/
├── SMART_HEIGHT_ESP8266.ino
├── index.html
├── style.css
├── script.js
├── README.md
└── tools/
    └── sync_progmem.py
```

Letakkan semua file di **satu folder dengan nama sama dengan sketch**, misalnya folder `SMART_HEIGHT_ESP8266`, lalu buka `SMART_HEIGHT_ESP8266.ino` di Arduino IDE.

---

## 2. Komponen yang dibutuhkan

1. ESP8266 NodeMCU (ESP-12E / ESP-12F).
2. Sensor ultrasonik HC-SR04.
3. LCD QAPASS 16x2 + modul adapter I2C (PCF8574/PCF8574A).
4. Buzzer aktif 3,3 V atau modul buzzer yang kompatibel.
5. Resistor untuk pembagi tegangan Echo (**wajib**): mis. **2,2 kΩ** + **3,3 kΩ**.
6. Kabel jumper, breadboard.
7. Sumber daya stabil 5 V / minimal 1 A (jangan ditenagai hanya dari USB PC jika HH-SR04 bergetar/terganggu).

---

## 3. Rangkaian & koneksi pin

Konfigurasi default (bisa diubah di bagian **1. KONFIGURASI PIN** pada file `.ino`):

| Komponen | Pin modul | NodeMCU | GPIO | Keterangan |
|---|---|---|---|---|
| HC-SR04 | Trig | **D5** | GPIO14 | Output 3,3 V dari ESP aman untuk Trig |
| HC-SR04 | Echo | **D6** | GPIO12 | **WAJIB lewat pembagi tegangan** |
| LCD I2C | SDA | **D2** | GPIO4 | Default I2C NodeMCU |
| LCD I2C | SCL | **D1** | GPIO5 | Default I2C NodeMCU |
| Buzzer | + | **D7** | GPIO13 | Aktif HIGH (ubah `BUZZER_ACTIVE_HIGH` jika modul aktif LOW) |
| Buzzer | – | GND | — | — |
| Tombol kalibrasi | one side | **D3** | GPIO0 | Aktif LOW (`INPUT_PULLUP`), sisi lain ke GND |
| Tombol mulai | one side | **D4** | GPIO2 | Aktif LOW (`INPUT_PULLUP`), sisi lain ke GND |
| Semua modul | GND | GND | — | **GND harus sama** |
| HC-SR04 | VCC | 5 V | — | Jangan ke pin 3V3 ESP |
| LCD | VCC | sesuai modul | — | Lihat catatan di bawah |

### 3.1 Pembagi tegangan Echo (WAJIB)

Echo HC-SR04 mengeluarkan **5 V**, sedangkan GPIO ESP8266 hanya **3,3 V tolerant**.

```
HC-SR04 Echo ──[ R1 = 2,2 kΩ ]──●─── ESP8266 D6 (GPIO12)
                                │
                              [ R2 = 3,3 kΩ ]
                                │
                               GND
```

Tegangan ke GPIO ≈ `5 V × 3,3 / (2,2 + 3,3)` = **3,0 V** (aman).
Alternatif umum 1 kΩ + 2 kΩ menghasilkan ≈ 3,33 V (masih borderline, kurang disarankan).

### 3.2 Catatan tegangan LCD QAPASS

Banyak modul I2C QAPASS beroperasi di **5 V**. Karena ESP8266 tidak toleran 5 V pada SDA/SCL:

- **Disarankan:** gunakan modul yang pull-up I2C-nya dapat dihubungkan ke **3,3 V** (lepas resistor pull-up ke VCC, hubungkan ke 3,3 V), atau
- gunakan **level shifter I2C 3,3 V ↔ 5 V**, atau
- modul LCD QAPASS yang memang mendukung logika 3,3 V.

Jika layar tetap gelap, coba ubah `LCD_ADDRESS` dari `0x27` ke `0x3F`.

### 3.3 Catatan pin boot

GPIO0 (D3) dan GPIO2 (D4) adalah pin bootstrap. **Jangan tahan tombol saat ESP8266 dinyalakan / di-upload**, karena modul bisa masuk mode flashing. Gunakan tombol normal (tekan lalu lepas).

---

## 4. Instalasi software

1. Install **Arduino IDE 2.x**.
2. Menu **File → Preferences → Additional boards manager URLs**, tambahkan:
   ```
   http://arduino.esp8266.com/stable/package_esp8266com_index.json
   ```
3. **Tools → Board → Boards Manager** → cari `esp8266` → install **esp8266 by ESP8266 Community (3.x)**.
4. **Tools → Manage Libraries**, install `LiquidCrystal I2C` (salah satu dari:
   `LiquidCrystal I2C` oleh Frank de Brabander **atau** `LiquidCrystal_I2C` oleh johnrickman).
   Firmware sudah mendeteksi keduanya secara otomatis (`begin()` / `init()`).
5. Library lain (**ESP8266WiFi, ESP8266WebServer, Wire, EEPROM, LittleFS**) sudah termasukcore ESP8266 — tidak perlu install terpisah.

### Pengaturan Board

| Pengaturan | Nilai |
|---|---|
| Board | `NodeMCU 1.0 (ESP-12E Module)` |
| Upload Speed | `115200` |
| CPU Frequency | `160 MHz` (opsional, lebih responsif) |
| Flash Size | `4MB (FS:2MB, OTA:~1019KB)` atau `4MB (1M FS / 3M app)` |
| Port | pilih COM port ESP8266 |

> Jika Anda memakai board generic, pin `D1…D8` sudah ada fallback GPIO di dalam kode, jadi tetap bisa dikompilasi.

---

## 5. Upload & pertama kali menyala

1. Hubungkan ESP8266 ke PC via kabel USB **data**.
2. Buka `SMART_HEIGHT_ESP8266.ino`, pilih board & port seperti di atas.
3. Tekan **Verify** lalu **Upload**.
4. Buka **Serial Monitor 115200 baud**. Akan tampil:

```
=== SMART HEIGHT SYSTEM v2.0.0 ===
EEPROM: konfigurasi awal dibuat.
[CFG] Mode manual aktif
[SYS] Boot SMART HEIGHT v2.0.0
LittleFS: 0 riwayat dimuat.
AP SSID: SMART-HEIGHT-ESP8266
AP IP  : 192.168.4.1
Web server aktif di port 80.
```

5. LCD menampilkan:
   ```
   KALIBRASI DULU
   TEKAN TOMBOL D3
   ```

---

## 6. Menghubungkan ke website

### Mode Access Point (default)

1. Di HP/laptop, buka **Wi-Fi**, hubungkan ke jaringan **`SMART-HEIGHT-ESP8266`** (tanpa password).
2. Buka browser, ketik **`http://192.168.4.1`** pada bilah alamat (bukan kolom pencarian Google).
3. Dashboard langsung tampil. Tidak perlu internet.

### Mode router / STA (opsional)

1. Buka dashboard → tombol gear **Pengaturan** → tab **Wi-Fi & Sensor**.
2. Pilih **Terhubung ke Router (STA)**, isi SSID & password router.
3. Simpan, lalu **matikan/nyalakan** perangkat. Kolom password yang dikosongkan berarti "tidak diubah"; ketik `-` untuk menghapus password AP.
4. Alamat IP ESP8266 bisa dilihat di Serial Monitor atau di menu Wi-Fi router (DHCP clients).
5. Jika STA gagal terhubung dalam 15 detik, perangkat **otomatis kembali ke Access Point** `192.168.4.1`.

---

## 7. Kalibrasi (WAJIB sebelum pemakaian)

Sensor dipasang di bagian atas alat, **menghadap ke bawah**.

1. Pastikan area di bawah sensor **kosong** (tidak ada orang/benda).
2. Tekan tombol fisik **D3** ATAU klik **KALIBRASI SENSOR** di website.
3. LCD: `Kalibrasi Sensor` / `Jangan Berdiri!`
4. ESP mengambil 9 pembacaan, memilih **median**, dan menyimpan jarak sensor→lantai sebagai **tinggi referensi** di EEPROM.
5. LCD: `KALIBRASI OK` / `REF: 200.0 CM`.

Jika pembacaan tidak stabil atau tidak ada pantulan, LCD/website menampilkan pesan error dan kalibrasi harus diulang.

Rumus yang dipakai:

```
TINGGI BADAN = JARAK REFERENSI (sensor→lantai) − JARAK SENSOR→KEPALA
```

Contoh: referensi 200,0 cm; jarak ke kepala 35,0 cm → tinggi **165,00 cm**.

---

## 8. Cara melakukan pengukuran

1. Isi **Nama Peserta**, pilih **Jenis Kelamin**.
2. Pilih **Instansi** (TNI / Polri / Lainnya) lalu **Jalur Seleksi**.
3. Pilih **Kategori Wilayah/Penerimaan**:
   - `Umum` → minimum diisi otomatis dari standar.
   - `Kategori wilayah tertentu` / `Jalur khusus lainnya` → **minimum wajib diisi manual** sesuai pengumuman resmi.
4. Periksa kolom **Tinggi Minimum**. Badge `OTOMATIS` atau `MANUAL`.
5. Klik **MULAI PENGUKURAN**.
6. Peserta berdiri **tegak tepat di bawah sensor**, diam, kepala sejajar.
7. ESP mengambil 7 pembacaan setiap 70 ms, membuang yang invalid, lalu memakai **median** (atau rata-rata 3 nilai tengah jika diubah di Pengaturan → Sistem & Sensor) dan menolak hasil jika rentang pembacaan > 3,5 cm. Kecepatan suara dikompensasi otomatis dari **suhu ruangan** yang diatur di pengaturan.
8. Hasil muncul di website dan LCD bersamaan; buzzer berbunyi **satu kali**.

### Perilaku buzzer

| Kondisi | Bunyi | Website | LCD |
|---|---|---|---|
| Tinggi ≥ minimum | 1× ±250 ms | Hijau, `SELAMAT! TINGGI BADAN MEMENUHI SYARAT` | `MEMENUHI SYARAT` |
| Tinggi < minimum | 1× ±2500 ms | Merah, `MAAF, TINGGI BADAN BELUM MEMENUHI SYARAT` + selisih kekurangan | `TIDAK LULUS` + halaman kedua `KURANG: x.x CM` |

Buzzer hanya dipicu sekali di `finishMeasurement()` dan tidak berulang saat status web di-poll. Selain itu tersedia pola notifikasi: **2× bunyi pendek** saat kalibrasi berhasil / antrean kosong / minimum belum valid, dan **3× bunyi** saat error. Semua pola dibuat non-blocking sehingga web tetap responsif.

### Mode otomatis & antrean (hands-free)

1. Isi form peserta seperti biasa, lalu klik **TAMBAHKAN FORM KE ANTREAN**. Ulangi untuk beberapa peserta (maksimal **8**).
2. Aktifkan sakelar **Mode otomatis** di bagian *Mode Otomatis & Antrean* (atau Pengaturan → Sistem & Sensor). LCD akan menampilkan `AUTO MODE AKTIF / SIAP PESERTA`.
3. Saat ada peserta berdiri di bawah sensor dan tinggi terdeteksi 40–220 cm secara stabil selama ±700 ms, ESP mengambil peserta **pertama dalam antrean**, mengukur, menyimpan hasil, lalu berbunyi sesuai hasil.
4. Sistem masuk jeda **2,5 detik** dan menunggu area kosong sebelum peserta berikutnya. Jika antrean habis, buzzer memberi notifikasi 3× dan website menampilkan pesan `Antrean kosong…`.
5. Antrean hanya disimpan di RAM (hilang saat ESP mati). Riwayat tetap tersimpan di LittleFS.

> Mode otomatis memakai pembacaan sensor periodik ±80 ms. Pastikan area di bawah sensor benar-benar kosong saat tidak ada pengukuran, jika tidak deteksi bisa terus aktif.

### Tombol kontrol lain

- **BERHENTI** — membatalkan pengukuran/kalibrasi berjalan.
- **RESET** — menghapus hasil terakhir & seluruh riwayat (kalibrasi & standar tetap tersimpan).
- **CETAK HASIL** — membuka dialog cetak browser (CSS print sudah disiapkan).
- **SIMPAN RIWAYAT** / **Export CSV** — mengunduh `riwayat-tinggi-badan.csv` dari LittleFS ESP8266.
- **Tombol fisik D4** — mulai pengukuran memakai data terakhir yang dikirim dari website (atau default: TNI Akademi, laki-laki).

---

## 9. Standar tinggi badan (data awal TA 2026)

Nilai `0` berarti **belum tersedia → wajib manual**. Tidak ada angka yang direkayasa untuk gender/jalur yang tidak diberikan.

| Instansi | Jalur | Pria | Wanita |
|---|---|---:|---:|
| TNI | Akademi TNI (Taruna/Taruni) TA 2026 | 163 | manual |
| TNI | TNI AD Bintara | 163 | manual |
| TNI | TNI AD Tamtama | 158 | manual |
| Polri | Akpol | manual | manual |
| Polri | Bintara PTU (Umum) | 165 | 160 |
| Polri | Bintara Bakomsus (Umum) | 163 | 160 |
| Polri | Bintara Musik (Umum) | 160 | 158 |
| Polri | SIPSS | 162 | 157 |
| Polri | Tamtama | 165 | manual |
| Lainnya | Pengaturan Manual | manual | manual |

Semua nilai dapat diubah lewat **Pengaturan → Standar Tinggi** tanpa mengubah kode. Tersedia 12 slot; 2 slot kosong bisa dipakai menambah jalur baru (isi ID, nama, instansi, minimum pria/wanita). Data tersimpan di **EEPROM** dan tetap ada setelah mati listrik.

Ketentuan khusus wilayah/jalur penerimaan tertentu: pilih kategori selain `Umum` dan isi nilai resmi yang berlaku untuk wilayah tersebut. Sistem **tidak menebak** angkanya.

---

## 10. Riwayat pengukuran

- Setiap hasil otomatis ditulis ke `/history.csv` di **LittleFS** (persisten, tidak hilang saat restart).
- Tabel menampilkan: No, Nama, JK, Instansi, Jalur, Tinggi, Minimum, Status, Waktu.
- Kolom pencarian menyaring nama/jalur/instansi/status secara langsung.
- Ikon keranjang menghapus satu baris; **Hapus Semua** mengosongkan riwayat.
- Export CSV menghasilkan file siap dibuka di Excel/LibreOffice.
- Filter status **Lulus / Tidak lulus** tersedia di sebelah kolom pencarian.

### Analitik & matriks kelulusan

Bagian **Analitik & Matriks Kelulusan** menampilkan:

- Kartu statistik: total pengukuran, lulus, tidak lulus, tingkat lulus, rata-rata, tertinggi, terendah.
- Grafik batang 10 pengukuran terakhir (hijau = lulus, merah = tidak lulus), digambar dengan `<canvas>` tanpa library eksternal.
- **Matriks Kelulusan Jalur**: hasil terakhir dibandingkan dengan **semua** standar untuk jenis kelamin peserta. Standar bernilai `0` ditandai `MANUAL` (tidak diasumsikan lulus/gagal).
- Tombol **Backup JSON** mengunduh `smart-height-backup.json` berisi pengaturan, standar, dan riwayat (cadangan offline).

### Diagnostik

Tab **Pengaturan → Diagnostik** menampilkan uptime, free heap, fragmentasi, ukuran flash/sketch, pemakaian LittleFS, RSSI/IP, suhu, kecepatan suara, spread, echo time, sampel sensor terakhir, serta **event log 24 kejadian terakhir** (boot, Wi-Fi, kalibrasi, hasil, antrean, error).

---

## 11. Endpoint HTTP

Semua endpoint diakses di `http://<IP-ESP8266>/...`.

| Method | Endpoint | Fungsi |
|---|---|---|
| GET | `/` atau `/index.html` | Dashboard |
| GET | `/style.css`, `/script.js` | Aset web (dari PROGMEM) |
| GET | `/api/status` | Status perangkat, sensor, Wi-Fi, hasil terakhir, progres |
| GET | `/api/standards` | Daftar standar tinggi badan |
| GET | `/api/settings` | Standar + konfigurasi Wi-Fi, suhu, filter, mode otomatis |
| POST | `/api/settings` | Simpan standar / Wi-Fi / suhu / filter / mode otomatis / mDNS |
| POST | `/api/measure/start` | Mulai pengukuran (form-encoded) |
| POST | `/api/measure/stop` | Hentikan pengukuran |
| POST | `/api/calibrate` | Mulai kalibrasi sensor |
| POST | `/api/reset` | Reset hasil & riwayat |
| GET | `/api/history` | Riwayat dalam JSON |
| GET | `/api/history/export` | Riwayat dalam CSV (download) |
| POST | `/api/history/delete` | Hapus satu baris (`no=…`) |
| POST | `/api/buzzer/test` | Uji buzzer 300 ms |
| GET | `/api/queue` | Daftar antrean peserta |
| POST | `/api/queue/add` | Tambah peserta (form-encoded, sama seperti `/api/measure/start`) |
| POST | `/api/queue/remove` | Hapus peserta (`index=…`, mulai dari 0) |
| POST | `/api/queue/clear` | Kosongkan antrean |
| GET | `/api/stats` | Statistik + 10 pengukuran terakhir |
| GET | `/api/diagnostics` | Memori, flash, Wi-Fi, sampel sensor, event log |
| GET | `/api/backup` | Unduh backup JSON (pengaturan + riwayat) |

Contoh:

```bash
curl -X POST http://192.168.4.1/api/calibrate
curl -X POST http://192.168.4.1/api/measure/start \
  -d "nama=ANDI&jenis=pria&instansi=Polri&jalur=polri-bintara-ptu&kategori=umum&minimumManual=165&waktu=2026-11-21%2020%3A15%3A00"
```

---

## 12. Kustomisasi

### Pin, alamat LCD, dan konstanta

Ubah di bagian atas `SMART_HEIGHT_ESP8266.ino`:

```cpp
#define PIN_TRIG          D5
#define PIN_ECHO          D6
#define PIN_LCD_SDA       D2
#define PIN_LCD_SCL       D1
#define PIN_BUZZER        D7
#define PIN_BTN_CALIB     D3
#define PIN_BTN_START     D4
#define LCD_ADDRESS       0x27
#define BUZZER_ACTIVE_HIGH true
#define SAMPLE_COUNT      7
#define MAX_SPREAD_CM     3.5f
#define QUEUE_MAX         8       // maksimal peserta dalam antrean
#define AUTO_STABLE_MS    700     // konfirmasi kehadiran sebelum start
#define AUTO_COOLDOWN_MS  2500    // jeda antar peserta
#define LOG_MAX           24      // jumlah event log
```

Kecepatan suara tidak lagi diatur manual: dihitung dari **Suhu Ruangan** di Pengaturan → Sistem & Sensor dengan rumus `c = 331,3 + 0,606·T` m/s. Misal 25 °C → `0,03465 cm/µs`.

Saat EEPROM berasal dari versi 1.0.0, firmware v2.0.0 **migrasi otomatis** tanpa menghapus kalibrasi, standar, dan pengaturan Wi-Fi.

### Standar bawaan (saat EEPROM kosong)

Ubah di fungsi `initDefaults()`:

```cpp
setStd(4, "polri-bintara-ptu", "Polri Bintara PTU (Umum)", "Polri", 165, 160);
```

Jika EEPROM sudah terisi, klik **Pengaturan → Simpan** cukup untuk memperbarui; atau hapus EEPROM dengan meng-upload sketch `EEPROM.erase()` sementara (jarang diperlukan).

### Mengubah HTML/CSS/JS

File web di folder adalah sumber terpisah, tetapi ESP8266 menyajikan salinan yang tertanam di `PROGMEM`. Setelah mengubah file web, jalankan:

```cmd
python tools/sync_progmem.py
```

lalu **upload ulang sketch**. (Tanpa menjalankan skrip ini, perubahan di HTML/CSS/JS belum masuk ke ESP8266.)

---

## 13. Pemecahan masalah

| Gejala | Penyebab & solusi |
|---|---|
| LCD menyala tapi tidak ada tulisan | Coba `LCD_ADDRESS 0x3F`; cek SDA/SCL; pastikan level I2C 3,3 V |
| LCD tampak "kotak-kotak" | Kontras potensio modul I2C belum disetel |
| Sensor selalu `Error / tidak ada pantulan` | Cek kabel Echo, **pembagi tegangan wajib**, dan GND bersama |
| Hasil jauh lebih pendek/miring | Kalibrasi ulang dengan area bawah sensor kosong; peserta harus diam & tegak |
| Pesan `Peserta belum berada tepat di bawah sensor` | Jarak ke kepala hampir sama dengan referensi (belum ada orang) |
| Pesan `Pembacaan tidak stabil` | Peserta bergerak, atau ada benda di bawah sensor; upload permukaan reflector datar |
| Website tidak terbuka | Hubung Wi-Fi ke `SMART-HEIGHT-ESP8266`, buka `http://192.168.4.1`; cek Serial Monitor |
| Upload gagal (`Timed out waiting for packet header`) | Tahan tombol FLASH/BOOT saat upload, ganti kabel USB data, pilih port benar |
| Buzzer tidak bunyi / selalu bunyi | Cek `BUZZER_ACTIVE_HIGH`; cek pin D7; klik **Uji Buzzer** di Pengaturan |
| Riwayat hilang setelah upload sketch | Upload sketch tidak menghapus LittleFS, tetapi pengaturan Flash Size yang berubah bisa me-reset FS |
| Tombol D3/D4 tidak merespons | Jangan tahan tombol saat boot (pin bootstrap) |

---

## 14. Catatan akurasi & keamanan

- Gunakan **median** dari beberapa pembacaan, bukan satu pembacaan tunggal.
- Pembacaan dengan rentang > 3,5 cm ditolak (peserta diminta diam).
- Hasil di luar 40–220 cm ditolak sebagai tidak wajar.
- Kalibrasi wajib sebelum pengukuran pertama dan setelah alat dipindah.
- Kecepatan suara dihitung otomatis dari suhu ruangan (default 25 °C → `0.03465 cm/µs`). Sesuaikan suhu di Pengaturan bila kondisi ruangan berbeda.
- Sensor ultrasonik memiliki keterbatasan pada permukaan lunak/menyerap suara (rambut tebal, kain) — gunakan papan reflektor datar di atas kepala bila diperlukan.
- **Simulasi pemeriksaan awal. Bukan keputusan kelulusan resmi TNI/Polri.** Selalu verifikasi dengan pengumuman resmi tahun berjalan.

---

## 15. Ringkasan alur pemakaian

```
Rakit kabel (Echo → pembagi tegangan → D6)
   ↓
Install board ESP8266 + LiquidCrystal_I2C
   ↓
Upload SMART_HEIGHT_ESP8266.ino
   ↓
Hubung Wi-Fi SMART-HEIGHT-ESP8266 → buka http://192.168.4.1
   ↓
KALIBRASI SENSOR (D3 / tombol web) — area bawah kosong
   ↓
Isi form peserta → pilih instansi & jalur → cek minimum
   ↓
MULAI PENGUKURAN → peserta berdiri tegak & diam
   ↓
Hasil: LCD + website + buzzer (1×)
   ↓
Cetak / Simpan riwayat CSV / Backup JSON
    ↓
(Opsional) Tambah antrean peserta → aktifkan mode otomatis
    ↓
Peserta berdiri → auto-start → hasil → jeda → peserta berikutnya
    ↓
Analitik, matriks semua jalur, & diagnostik di dashboard
```

Selamat mencoba. Untuk penggunaan resmi, tetap gunakan alat ukur tersertifikasi dan prosedur panitia seleksi yang berlaku.
