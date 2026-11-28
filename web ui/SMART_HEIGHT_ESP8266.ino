/*
 * =====================================================================
 *  SMART HEIGHT SYSTEM — Pengukur Tinggi Badan Otomatis IoT
 *  ESP8266 NodeMCU + HC-SR04 + LCD I2C QAPASS 16x2 + Buzzer
 * ---------------------------------------------------------------------
 *  Version : 2.0.0 (ADVANCED)
 *  Fitur   : Auto mode + antrean, kompensasi suhu, analitik & grafik,
 *            matriks kelulusan semua jalur, diagnostik + event log,
 *            pola buzzer, mDNS, filter adaptif.
 *  Catatan : Website (HTML/CSS/JS) tertanam di PROGMEM sehingga cukup
 *            upload satu sketch. File index.html / style.css / script.js
 *            di folder yang sama adalah sumber yang disinkronkan ke sini.
 *            Jalankan tools/sync_progmem.py setelah mengubah file web.
 * =====================================================================
 */

#include <Arduino.h>
#include <ESP8266WiFi.h>
#include <ESP8266WebServer.h>
#include <Wire.h>
#include <LiquidCrystal_I2C.h>
#include <EEPROM.h>
#include <LittleFS.h>
#include <ESP8266mDNS.h>

/* =====================================================================
 * 1. KONFIGURASI PIN — SEMUA BISA DIUBAH DI SINI
 * ===================================================================== */
#ifndef D0
#define D0 16
#endif
#ifndef D1
#define D1 5
#endif
#ifndef D2
#define D2 4
#endif
#ifndef D3
#define D3 0
#endif
#ifndef D4
#define D4 2
#endif
#ifndef D5
#define D5 14
#endif
#ifndef D6
#define D6 12
#endif
#ifndef D7
#define D7 13
#endif
#ifndef D8
#define D8 15
#endif
#ifndef LED_BUILTIN
#define LED_BUILTIN 2
#endif

#define PIN_TRIG          D5   // HC-SR04 Trig
#define PIN_ECHO          D6   // HC-SR04 Echo (WAJIB via pembagi tegangan!)
#define PIN_LCD_SDA       D2   // LCD I2C SDA
#define PIN_LCD_SCL       D1   // LCD I2C SCL
#define PIN_BUZZER        D7   // Buzzer aktif
#define PIN_BTN_CALIB     D3   // Tombol kalibrasi (aktif LOW, INPUT_PULLUP)
#define PIN_BTN_START     D4   // Tombol mulai pengukuran (aktif LOW)

#define LCD_ADDRESS       0x27 // Coba 0x3F jika LCD tidak tampil
#define BUZZER_ACTIVE_HIGH true // false untuk modul buzzer aktif-LOW

/* =====================================================================
 * 2. KONSTANTA PEMROGRAMAN
 * ===================================================================== */
#define FIRMWARE_VERSION   "2.0.0"
#define EEPROM_SIZE        2048
#define CFG_MAGIC          0x53484531UL   // "SHE1" (kompatibel dengan v1)
#define CFG_VERSION        2
#define MAX_STANDARDS      12
#define HISTORY_FILE       "/history.csv"
#define HISTORY_TMP        "/history.tmp"

#define SAMPLE_COUNT       7
#define CAL_SAMPLE_COUNT   9
#define SAMPLE_INTERVAL_MS 70
#define MEASURE_TIMEOUT_MS 6000
#define ECHO_TIMEOUT_US    30000UL
#define MIN_ECHO_CM        2.0f
#define MAX_ECHO_CM        400.0f
#define MAX_SPREAD_CM      3.5f
#define CAL_SPREAD_CM      2.5f
#define MIN_PERSON_CM      40.0f
#define MAX_PERSON_CM      220.0f

// Fitur advanced
#define QUEUE_MAX          8
#define LOG_MAX            24
#define AUTO_STABLE_MS     700     // kehadiran stabil sebelum auto-start
#define AUTO_COOLDOWN_MS   2500    // jeda setelah hasil sebelum peserta berikutnya
#define AUTO_SAMPLE_MS     80

/* =====================================================================
 * 3. STRUKTUR DATA
 * ===================================================================== */
struct Standard {
  char id[28];
  char label[48];
  char instansi[16];
  float minPria;    // 0 = belum tersedia -> input manual
  float minWanita;  // 0 = belum tersedia -> input manual
};

struct Settings {
  uint32_t magic;
  uint16_t version;
  bool     calibrated;
  uint8_t  stdCount;
  float    soundSpeed;     // cm/mikrodetik
  float    referenceCm;    // jarak sensor ke lantai
  char     apSsid[32];
  char     apPass[64];
  char     wifiSsid[32];
  char     wifiPass[64];
  uint8_t  wifiMode;       // 0 = AP, 1 = STA
  Standard stds[MAX_STANDARDS];

  // --- Field v2.0 (ditaruh di akhir agar EEPROM v1 bisa dimigrasi) ---
  bool     autoMode;       // mode pengukuran tanpa tombol
  float    ambientTempC;   // suhu ruangan untuk kompensasi kecepatan suara
  uint8_t  filterMode;     // 0 = median, 1 = rata-rata 3 tengah
  bool     mdnsEnabled;    // http://smart-height.local saat mode STA
};

enum LcdMode { LCD_IDLE, LCD_MEASURE, LCD_RESULT, LCD_CALIB, LCD_ERROR };

struct QueueItem {
  char nama[40];
  char jenis[8];
  char instansi[16];
  char jalurId[28];
  char kategori[12];
  float minimumManual;
  char waktu[32];
};

struct LogItem {
  unsigned long uptimeMs;
  char level[8];
  char text[64];
};

/* =====================================================================
 * 4. VARIABEL GLOBAL
 * ===================================================================== */
Settings cfg;
ESP8266WebServer server(80);
LiquidCrystal_I2C lcd(LCD_ADDRESS, 16, 2);

bool  lcdReady      = false;
bool  apFallback    = false;
bool  measuring     = false;
bool  calibrating   = false;
uint8_t sampleCount = 0;
uint8_t errorCount  = 0;
unsigned long lastSampleMs = 0;
unsigned long phaseStartMs = 0;
float samples[SAMPLE_COUNT];
float liveDistance  = -1;
float progress      = 0;

String sensorStatus = "Siap";
String activity     = "Sistem siap";
String activityKind = "info";
uint32_t activitySeq = 0;
uint32_t resultSeq   = 0;
String lastResultJson = "null";
uint32_t historyCount = 0;

// Data peserta pengukuran berjalan
String curNama     = "PESERTA";
String curJenis    = "pria";
String curInstansi = "TNI";
String curJalur    = "TNI Akademi (Taruna/Taruni)";
String curKategori = "umum";
String curWaktu    = "";
float  curMinimum  = 163;
float  curReference = 0;

// Buzzer (pola non-blocking, satu kali per hasil)
bool buzzActive   = false;
uint16_t buzzOn[6]  = {0};
uint16_t buzzOff[6] = {0};
uint8_t buzzSteps = 0;
uint8_t buzzIndex = 0;
bool buzzInOn = false;
unsigned long buzzStepStart = 0;

// LCD
LcdMode lcdMode = LCD_IDLE;
uint8_t lcdPage = 0;
unsigned long lcdPageMs = 0;
unsigned long lcdModeMs = 0;
bool lcdForce = true;
String lcdR1, lcdR2, lcdX1, lcdX2;

// Fitur advanced
QueueItem queue[QUEUE_MAX];
uint8_t queueCount = 0;
uint8_t queueHead = 0;
LogItem eventLog[LOG_MAX];
uint8_t logCount = 0;
uint8_t logHead = 0;
float lastSamples[CAL_SAMPLE_COUNT];
uint8_t lastSampleTotal = 0;
float lastSpread = 0;
unsigned long lastEchoUs = 0;
unsigned long lastAutoSampleMs = 0;
uint8_t autoPhase = 0;   // 0=idle, 1=stabil, 2=cooldown
unsigned long autoPhaseMs = 0;
bool autoPerson = false;

// Prototipe helper (kompatibel dengan berbagai IDE)
void sensStatus(const String& s);
void measError(const String& message);
void addLog(const String& level, const String& text);
float soundSpeedFromTemp(float celsius);
float applyFilter(uint8_t n);
void saveSettings();

// === BEGIN EMBEDDED WEB ASSETS ===
const char PAGE_HTML[] PROGMEM = R"HTMLASSET(
<!DOCTYPE html>
<html lang="id">
<head>
  <meta charset="UTF-8">
  <meta name="viewport" content="width=device-width, initial-scale=1.0, viewport-fit=cover">
  <meta name="theme-color" content="#071426">
  <meta name="description" content="Dashboard IoT pengukur tinggi badan otomatis berbasis ESP8266 dan sensor ultrasonik HC-SR04.">
  <title>SMART HEIGHT — Sistem Pengukur Tinggi Badan Otomatis</title>
  <link rel="stylesheet" href="/style.css">
</head>
<body>
  <!-- ============ ICON SPRITE (offline, tanpa CDN) ============ -->
  <svg class="svg-sprite" aria-hidden="true" focusable="false">
    <symbol id="i-chip" viewBox="0 0 24 24"><rect x="6" y="6" width="12" height="12" rx="2"/><path d="M9 1v3M15 1v3M9 20v3M15 20v3M1 9h3M1 15h3M20 9h3M20 15h3"/></symbol>
    <symbol id="i-wave" viewBox="0 0 24 24"><path d="M3 8c3-3 6-3 9 0s6 3 9 0M3 13c3-3 6-3 9 0s6 3 9 0M3 18c3-3 6-3 9 0s6 3 9 0"/></symbol>
    <symbol id="i-screen" viewBox="0 0 24 24"><rect x="2" y="4" width="20" height="14" rx="2"/><path d="M8 21h8M12 18v3"/></symbol>
    <symbol id="i-bell" viewBox="0 0 24 24"><path d="M18 8a6 6 0 0 0-12 0c0 7-3 7-3 9h18c0-2-3-2-3-9M10 21h4"/></symbol>
    <symbol id="i-wifi" viewBox="0 0 24 24"><path d="M2 8.5a15 15 0 0 1 20 0M5 12a10 10 0 0 1 14 0M8.5 15.5a5 5 0 0 1 7 0"/><circle cx="12" cy="19" r="1"/></symbol>
    <symbol id="i-globe" viewBox="0 0 24 24"><circle cx="12" cy="12" r="9"/><path d="M3 12h18M12 3a15 15 0 0 1 0 18M12 3a15 15 0 0 0 0 18"/></symbol>
    <symbol id="i-user" viewBox="0 0 24 24"><circle cx="12" cy="8" r="4"/><path d="M4 21a8 8 0 0 1 16 0"/></symbol>
    <symbol id="i-check" viewBox="0 0 24 24"><path d="m4 12 5 5L20 6"/></symbol>
    <symbol id="i-x" viewBox="0 0 24 24"><path d="M6 6l12 12M18 6 6 18"/></symbol>
    <symbol id="i-play" viewBox="0 0 24 24"><path d="m7 4 13 8-13 8z"/></symbol>
    <symbol id="i-stop" viewBox="0 0 24 24"><rect x="5" y="5" width="14" height="14" rx="2"/></symbol>
    <symbol id="i-calib" viewBox="0 0 24 24"><path d="M4 20V9m8 11V4m8 16v-7"/><path d="M2 20h20"/></symbol>
    <symbol id="i-reset" viewBox="0 0 24 24"><path d="M3 12a9 9 0 1 0 3-6.7L3 8"/><path d="M3 3v5h5"/></symbol>
    <symbol id="i-print" viewBox="0 0 24 24"><path d="M6 9V3h12v6M6 18H4a2 2 0 0 1-2-2v-5a2 2 0 0 1 2-2h16a2 2 0 0 1 2 2v5a2 2 0 0 1-2 2h-2"/><path d="M6 14h12v7H6z"/></symbol>
    <symbol id="i-save" viewBox="0 0 24 24"><path d="M5 3h12l4 4v14H3V3z"/><path d="M7 3v6h10M7 21v-7h10v7"/></symbol>
    <symbol id="i-search" viewBox="0 0 24 24"><circle cx="11" cy="11" r="7"/><path d="m16 16 5 5"/></symbol>
    <symbol id="i-trash" viewBox="0 0 24 24"><path d="M4 7h16M9 7V4h6v3M6 7l1 14h10l1-14M10 11v6M14 11v6"/></symbol>
    <symbol id="i-gear" viewBox="0 0 24 24"><circle cx="12" cy="12" r="3"/><path d="M19.4 15a1.7 1.7 0 0 0 .3 1.9l.1.1-2 2-.1-.1a1.7 1.7 0 0 0-1.9-.3 1.7 1.7 0 0 0-1 1.5V21h-3v-.1A1.7 1.7 0 0 0 11 19.4a1.7 1.7 0 0 0-1.9.3l-.1.1-2-2 .1-.1a1.7 1.7 0 0 0 .3-1.9 1.7 1.7 0 0 0-1.5-1H5v-3h.1A1.7 1.7 0 0 0 6.6 11a1.7 1.7 0 0 0-.3-1.9l-.1-.1 2-2 .1.1a1.7 1.7 0 0 0 1.9.3A1.7 1.7 0 0 0 11 5.9V6h3v-.1a1.7 1.7 0 0 0 1-1.5 1.7 1.7 0 0 0 1.9.3l.1-.1 2 2-.1.1a1.7 1.7 0 0 0-.3 1.9 1.7 1.7 0 0 0 1.5 1H21v3h-.1a1.7 1.7 0 0 0-1.5 1z"/></symbol>
    <symbol id="i-clock" viewBox="0 0 24 24"><circle cx="12" cy="12" r="9"/><path d="M12 7v5l3 2"/></symbol>
    <symbol id="i-download" viewBox="0 0 24 24"><path d="M12 3v12m0 0 4-4m-4 4-4-4M4 17v4h16v-4"/></symbol>
    <symbol id="i-alert" viewBox="0 0 24 24"><path d="M12 3 2 20h20L12 3z"/><path d="M12 9v5M12 17h.01"/></symbol>
    <symbol id="i-arrow" viewBox="0 0 24 24"><path d="M5 12h14m-6-6 6 6-6 6"/></symbol>
    <symbol id="i-ruler" viewBox="0 0 24 24"><path d="m3 17 14-14 4 4L7 21z"/><path d="m10 10 2 2m2-6 2 2M6 14l2 2"/></symbol>
  </svg>

  <div class="ambient" aria-hidden="true"><span></span><span></span><span></span></div>

  <!-- ============ HEADER ============ -->
  <header class="topbar">
    <div class="wrap topbar-inner">
      <div class="brand">
        <div class="brand-mark"><svg><use href="#i-ruler"/></svg></div>
        <div class="brand-text">
          <h1>SISTEM PENGUKUR TINGGI BADAN OTOMATIS</h1>
          <p>SMART HEIGHT MEASUREMENT SYSTEM — IoT ESP8266</p>
        </div>
      </div>
      <div class="topbar-actions">
        <div class="clock"><svg><use href="#i-clock"/></svg><span id="clock">--:--:--</span></div>
        <span class="conn-badge" id="connBadge"><i></i><span>Menghubungkan…</span></span>
        <span class="chip chip-gold top-version">ADVANCED v2.0</span>
        <button class="icon-btn" id="btnSettings" type="button" title="Pengaturan standar & Wi-Fi" aria-label="Pengaturan"><svg><use href="#i-gear"/></svg></button>
      </div>
    </div>
  </header>

  <main class="wrap main">
    <!-- ============ STATUS PERANGKAT ============ -->
    <section class="section" aria-labelledby="statusTitle">
      <div class="section-head">
        <div><span class="eyebrow">MONITORING</span><h2 id="statusTitle">Status Perangkat</h2></div>
        <span class="section-meta"><svg><use href="#i-chip"/></svg> ESP8266 · <span id="uptime">00:00:00</span></span>
      </div>
      <div class="status-grid">
        <article class="status-card"><div class="status-icon"><svg><use href="#i-chip"/></svg></div><div class="status-copy"><span>ESP8266</span><strong id="stEsp">Menunggu</strong></div><i class="dot dot-wait" id="dotEsp"></i></article>
        <article class="status-card"><div class="status-icon"><svg><use href="#i-wave"/></svg></div><div class="status-copy"><span>Sensor Ultrasonik</span><strong id="stSensor">Menunggu</strong></div><i class="dot dot-wait" id="dotSensor"></i></article>
        <article class="status-card"><div class="status-icon"><svg><use href="#i-screen"/></svg></div><div class="status-copy"><span>LCD I2C 16x2</span><strong id="stLcd">Menunggu</strong></div><i class="dot dot-wait" id="dotLcd"></i></article>
        <article class="status-card"><div class="status-icon"><svg><use href="#i-bell"/></svg></div><div class="status-copy"><span>Buzzer</span><strong id="stBuzzer">Menunggu</strong></div><i class="dot dot-wait" id="dotBuzzer"></i></article>
        <article class="status-card"><div class="status-icon"><svg><use href="#i-wifi"/></svg></div><div class="status-copy"><span>Wi-Fi</span><strong id="stWifi">Menunggu</strong></div><i class="dot dot-wait" id="dotWifi"></i></article>
        <article class="status-card"><div class="status-icon"><svg><use href="#i-globe"/></svg></div><div class="status-copy"><span>Alamat IP Perangkat</span><strong id="stIp">—</strong></div><i class="dot dot-wait" id="dotIp"></i></article>
      </div>
    </section>

    <!-- ============ FORM + PENGUKURAN ============ -->
    <section class="section two-col">
      <!-- Form -->
      <article class="panel">
        <div class="panel-head">
          <div><span class="eyebrow">DATA PESERTA</span><h2>Form Pemeriksaan</h2></div>
          <span class="chip chip-gold"><svg><use href="#i-user"/></svg> Calon Anggota</span>
        </div>
        <div class="panel-body form-grid">
          <label class="field field-full">
            <span>Nama Peserta</span>
            <input id="nama" type="text" maxlength="40" placeholder="Contoh: ANDI PRASETYO" autocomplete="off">
          </label>

          <div class="field field-full">
            <span>Jenis Kelamin</span>
            <div class="segmented" id="genderGroup">
              <button type="button" class="seg active" data-value="pria"><svg><use href="#i-user"/></svg> Laki-laki</button>
              <button type="button" class="seg" data-value="wanita"><svg><use href="#i-user"/></svg> Perempuan</button>
            </div>
          </div>

          <label class="field">
            <span>Instansi</span>
            <select id="instansi">
              <option value="TNI">TNI</option>
              <option value="Polri">Polri</option>
              <option value="Manual">Lainnya / Manual</option>
            </select>
          </label>

          <label class="field">
            <span>Jalur Seleksi</span>
            <select id="jalur"></select>
          </label>

          <label class="field">
            <span>Kategori Wilayah / Penerimaan</span>
            <select id="kategori">
              <option value="umum">Umum (sesuai pengumuman)</option>
              <option value="wilayah">Kategori wilayah tertentu</option>
              <option value="lainnya">Jalur khusus lainnya</option>
            </select>
          </label>

          <label class="field">
            <span>Tinggi Minimum (cm) <em id="minMode" class="mode-badge">OTOMATIS</em></span>
            <div class="input-wrap">
              <input id="minimum" type="number" min="50" max="250" step="0.1" value="163" readonly>
              <span class="unit">CM</span>
            </div>
          </label>

          <div class="field field-full notice" id="standarNote">
            <svg><use href="#i-alert"/></svg>
            <p><strong>Standar awal TA 2026.</strong> Nilai untuk jalur/wilayah yang belum tersedia harus diisi manual dan diverifikasi dari pengumuman resmi. Gunakan menu <b>Pengaturan</b> untuk memperbarui semua nilai.</p>
          </div>
        </div>
      </article>

      <!-- Measurement -->
      <article class="panel panel-measure">
        <div class="panel-head">
          <div><span class="eyebrow">PEMBACAAN LANGSUNG</span><h2>Panel Pengukuran</h2></div>
          <span class="chip" id="measureState"><i></i> Siap</span>
        </div>
        <div class="panel-body">
          <div class="reading">
            <span class="reading-label">TINGGI BADAN</span>
            <div class="reading-value"><span id="tinggiAngka">0.00</span><small>CM</small></div>
            <div class="reading-rule"><i></i><span id="readingHint">Menunggu pengukuran pertama</span><i></i></div>
            <div class="progress"><div class="progress-fill" id="progressFill"></div></div>
            <canvas id="liveChart" class="live-chart" height="46" aria-label="Grafik jarak sensor langsung"></canvas>
          </div>

          <div class="metrics">
            <div class="metric"><span>Jarak ke Kepala</span><strong><span id="jarakKepala">—</span> <small>cm</small></strong></div>
            <div class="metric"><span>Tinggi Referensi</span><strong><span id="refTinggi">—</span> <small>cm</small></strong></div>
            <div class="metric"><span>Batas Minimum</span><strong><span id="minTinggi">—</span> <small>cm</small></strong></div>
            <div class="metric"><span>Selisih</span><strong><span id="selisih">—</span> <small>cm</small></strong></div>
          </div>

          <div class="result-panel" id="resultPanel" data-state="idle">
            <div class="result-icon"><svg><use href="#i-check" id="resultIconUse"/></svg></div>
            <div class="result-copy">
              <strong id="resultTitle">BELUM ADA HASIL</strong>
              <p id="resultDesc">Isi data peserta lalu tekan <b>MULAI PENGUKURAN</b>.</p>
            </div>
            <span class="result-badge" id="resultBadge">SIAP</span>
          </div>
        </div>
      </article>
    </section>

    <!-- ============ KONTROL ============ -->
    <section class="section" aria-labelledby="controlTitle">
      <div class="section-head">
        <div><span class="eyebrow">EKSEKUSI</span><h2 id="controlTitle">Tombol Kontrol</h2></div>
        <span class="section-meta">Data terkirim langsung ke ESP8266</span>
      </div>
      <div class="controls">
        <button class="btn btn-primary" id="btnStart" type="button"><svg><use href="#i-play"/></svg><span>MULAI PENGUKURAN</span></button>
        <button class="btn btn-danger" id="btnStop" type="button" disabled><svg><use href="#i-stop"/></svg><span>BERHENTI</span></button>
        <button class="btn btn-gold" id="btnCalibrate" type="button"><svg><use href="#i-calib"/></svg><span>KALIBRASI SENSOR</span></button>
        <button class="btn" id="btnReset" type="button"><svg><use href="#i-reset"/></svg><span>RESET</span></button>
        <button class="btn" id="btnPrint" type="button"><svg><use href="#i-print"/></svg><span>CETAK HASIL</span></button>
        <button class="btn" id="btnSave" type="button"><svg><use href="#i-save"/></svg><span>SIMPAN RIWAYAT</span></button>
      </div>
      <p class="control-note"><svg><use href="#i-alert"/></svg> Kalibrasi wajib dilakukan sekali sebelum pemakaian pertama (jarak sensor ke lantai). Tombol fisik D3 = kalibrasi, D4 = mulai pengukuran.</p>
    </section>

    <!-- ============ MODE OTOMATIS & ANTREAN ============ -->
    <section class="section" aria-labelledby="autoTitle">
      <div class="section-head">
        <div><span class="eyebrow">HANDS-FREE MODE</span><h2 id="autoTitle">Mode Otomatis &amp; Antrean</h2></div>
        <label class="switch-wrap">
          <span id="autoLabel">Mode manual</span>
          <button class="switch" id="btnAutoToggle" type="button" role="switch" aria-checked="false"><i></i></button>
        </label>
      </div>
      <div class="two-col auto-grid">
        <article class="panel">
          <div class="panel-head">
            <div><span class="eyebrow">ANTRIAN PESERTA</span><h2>Daftar Peserta</h2></div>
            <span class="chip" id="queueCount"><i></i> 0 dalam antrean</span>
          </div>
          <div class="panel-body">
            <p class="hint">Tambahkan peserta dari form di atas. Saat mode otomatis aktif, sistem mendeteksi kehadiran, mengambil peserta pertama, mengukur, lalu menunggu peserta berikutnya.</p>
            <div class="queue-actions">
              <button class="btn btn-primary btn-sm" id="btnQueueAdd" type="button"><svg><use href="#i-user"/></svg><span>TAMBAHKAN FORM KE ANTREAN</span></button>
              <button class="btn btn-sm btn-danger-ghost" id="btnQueueClear" type="button"><svg><use href="#i-trash"/></svg><span>KOSONGKAN</span></button>
            </div>
            <div class="queue-list" id="queueList"><div class="empty-inline">Belum ada peserta dalam antrean.</div></div>
          </div>
        </article>
        <article class="panel">
          <div class="panel-head">
            <div><span class="eyebrow">SENSOR PRESENCE</span><h2>Status Deteksi Otomatis</h2></div>
            <span class="chip chip-gold" id="autoBadge"><svg><use href="#i-wave"/></svg> NON-AKTIF</span>
          </div>
          <div class="panel-body">
            <div class="presence-card" id="presenceCard" data-state="idle">
              <div class="radar"><i></i><svg><use href="#i-wave"/></svg></div>
              <div class="presence-copy"><strong id="presenceTitle">MENUNGGU PESERTA</strong><p id="presenceDesc">Aktifkan mode otomatis untuk deteksi kehadiran tanpa tombol.</p></div>
            </div>
            <div class="auto-steps">
              <div class="auto-step" data-step="0"><b>1</b><span>Deteksi kehadiran</span></div>
              <div class="auto-step" data-step="1"><b>2</b><span>Konfirmasi stabil</span></div>
              <div class="auto-step" data-step="2"><b>3</b><span>Jeda &amp; peserta berikutnya</span></div>
            </div>
          </div>
        </article>
      </div>
    </section>

    <!-- ============ ANALITIK ============ -->
    <section class="section" aria-labelledby="analyticsTitle">
      <div class="section-head">
        <div><span class="eyebrow">DATA INSIGHT</span><h2 id="analyticsTitle">Analitik &amp; Matriks Kelulusan</h2></div>
        <button class="btn btn-sm" id="btnBackup" type="button"><svg><use href="#i-download"/></svg><span>Backup JSON</span></button>
      </div>
      <div class="stats-grid">
        <article class="stat-card"><span>Total Pengukuran</span><strong id="statTotal">0</strong><i class="stat-line gold"></i></article>
        <article class="stat-card"><span>Lulus</span><strong id="statPass" class="green">0</strong><i class="stat-line green"></i></article>
        <article class="stat-card"><span>Tidak Lulus</span><strong id="statFail" class="red">0</strong><i class="stat-line red"></i></article>
        <article class="stat-card"><span>Tingkat Lulus</span><strong id="statRate">0%</strong><i class="stat-line gold"></i></article>
        <article class="stat-card"><span>Rata-rata</span><strong id="statAvg">0.00</strong><i class="stat-line blue"></i></article>
        <article class="stat-card"><span>Tertinggi</span><strong id="statMax">0.00</strong><i class="stat-line blue"></i></article>
        <article class="stat-card"><span>Terendah</span><strong id="statMin">0.00</strong><i class="stat-line blue"></i></article>
      </div>
      <div class="two-col">
        <article class="panel">
          <div class="panel-head"><div><span class="eyebrow">TREN</span><h2>10 Pengukuran Terakhir</h2></div><span class="chip"><svg><use href="#i-calib"/></svg> cm</span></div>
          <div class="panel-body"><canvas id="historyChart" height="190" aria-label="Grafik 10 pengukuran terakhir"></canvas></div>
        </article>
        <article class="panel">
          <div class="panel-head"><div><span class="eyebrow">CROSS-CHECK</span><h2>Matriks Kelulusan Jalur</h2></div><span class="chip chip-gold" id="matrixGender">—</span></div>
          <div class="panel-body">
            <p class="hint">Dihitung dari <b>hasil terakhir</b> dibandingkan seluruh standar untuk jenis kelamin terpilih. Nilai kosong = standar belum tersedia.</p>
            <div class="matrix-list" id="trackMatrix"><div class="empty-inline">Belum ada hasil pengukuran.</div></div>
          </div>
        </article>
      </div>
    </section>

    <!-- ============ RIWAYAT ============ -->
    <section class="section" aria-labelledby="historyTitle">
      <div class="section-head">
        <div><span class="eyebrow">LOG PEMERIKSAAN</span><h2 id="historyTitle">Riwayat Pengukuran</h2></div>
        <div class="history-tools">
          <label class="search"><svg><use href="#i-search"/></svg><input id="historySearch" type="search" placeholder="Cari nama / jalur…" autocomplete="off"></label>
          <select class="filter-select" id="historyFilter"><option value="">Semua status</option><option value="pass">Lulus</option><option value="fail">Tidak lulus</option></select>
          <button class="btn btn-sm" id="btnExport" type="button"><svg><use href="#i-download"/></svg><span>Export CSV</span></button>
          <button class="btn btn-sm btn-danger-ghost" id="btnClearHistory" type="button"><svg><use href="#i-trash"/></svg><span>Hapus Semua</span></button>
        </div>
      </div>
      <div class="panel table-panel">
        <div class="table-scroll">
          <table>
            <thead><tr><th>No</th><th>Nama Peserta</th><th>JK</th><th>Instansi</th><th>Jalur Seleksi</th><th>Tinggi</th><th>Min.</th><th>Status</th><th>Waktu</th><th></th></tr></thead>
            <tbody id="historyBody"><tr><td colspan="10" class="empty">Belum ada riwayat pengukuran.</td></tr></tbody>
          </table>
        </div>
        <div class="table-foot"><span id="historyCount">0 data tersimpan</span><span>Berikutnya: <b id="nextNo">1</b></span></div>
      </div>
    </section>
  </main>

  <footer class="footer">
    <div class="wrap footer-inner">
      <div><strong>SMART HEIGHT SYSTEM v1.0</strong><span>ESP8266 · HC-SR04 · LCD I2C 16x2 · Buzzer</span></div>
      <p><svg><use href="#i-alert"/></svg> Hasil merupakan <b>simulasi pemeriksaan awal</b>, bukan keputusan kelulusan resmi TNI/Polri. Ketentuan tinggi badan mengikuti pengumuman penerimaan resmi pada tahun dan jalur seleksi yang dipilih.</p>
    </div>
  </footer>

  <!-- ============ MODAL PENGATURAN ============ -->
  <div class="modal" id="settingsModal" hidden>
    <div class="modal-backdrop" data-close></div>
    <div class="modal-card" role="dialog" aria-modal="true" aria-labelledby="settingsTitle">
      <div class="modal-head">
        <div><span class="eyebrow">KONFIGURASI PERANGKAT</span><h2 id="settingsTitle">Pengaturan Standar & Wi-Fi</h2></div>
        <button class="icon-btn" id="btnCloseSettings" type="button" aria-label="Tutup"><svg><use href="#i-x"/></svg></button>
      </div>
      <div class="modal-body">
        <div class="settings-tabs">
          <button type="button" class="tab active" data-tab="standards">Standar Tinggi</button>
          <button type="button" class="tab" data-tab="system">Sistem &amp; Sensor</button>
          <button type="button" class="tab" data-tab="network">Wi-Fi</button>
          <button type="button" class="tab" data-tab="diagnostics">Diagnostik</button>
        </div>

        <div class="tab-pane active" id="tab-standards">
          <p class="hint">Ubah nilai minimum sesuai pengumuman resmi. Kolom kosong / <b>0</b> berarti <b>belum tersedia → input manual</b> pada form. Baris kosong dapat dipakai untuk menambah jalur baru (maks. 12).</p>
          <div class="standard-table-wrap">
            <table class="standard-table">
              <thead><tr><th>ID Jalur</th><th>Nama Tampilan</th><th>Instansi</th><th>Pria</th><th>Wanita</th></tr></thead>
              <tbody id="settingsBody"></tbody>
            </table>
          </div>
        </div>

        <div class="tab-pane" id="tab-system">
          <div class="form-grid">
            <label class="field"><span>Mode Pengukuran</span><select id="autoMode"><option value="0">Manual (tombol)</option><option value="1">Otomatis (deteksi kehadiran)</option></select></label>
            <label class="field"><span>Algoritma Filter</span><select id="filterMode"><option value="0">Median (disarankan)</option><option value="1">Rata-rata 3 nilai tengah</option></select></label>
            <label class="field"><span>Suhu Ruangan (°C)</span><input id="ambientTemp" type="number" step="0.5" min="-20" max="80" value="25"></label>
            <label class="field"><span>Kecepatan Suara (dihitung)</span><input id="soundSpeed" type="text" readonly value="0.03465"></label>
            <label class="field"><span>mDNS <code>smart-height.local</code></span><select id="mdnsEnabled"><option value="1">Aktif (saat mode STA)</option><option value="0">Nonaktif</option></select></label>
          </div>
          <p class="hint">Kecepatan suara dihitung otomatis dari suhu: <b>c = 331,3 + 0,606·T</b> m/s. Suhu memengaruhi akurasi jarak ultrasonik. Mode otomatis memakai antrean peserta dan jeda 2,5 detik antar pengukuran.</p>
          <button class="btn btn-sm btn-gold" id="btnBuzzerTest2" type="button"><svg><use href="#i-bell"/></svg><span>Uji Pola Buzzer</span></button>
        </div>

        <div class="tab-pane" id="tab-network">
          <div class="form-grid">
            <label class="field"><span>Mode Wi-Fi</span><select id="wifiMode"><option value="0">Access Point (langsung)</option><option value="1">Terhubung ke Router (STA)</option></select></label>
            <label class="field"><span>SSID Router (STA)</span><input id="wifiSsid" type="text" maxlength="31" placeholder="Nama Wi-Fi router"></label>
            <label class="field"><span>Password Router</span><input id="wifiPass" type="password" maxlength="63" placeholder="Kosong = tidak diubah"></label>
            <label class="field"><span>Nama Wi-Fi AP</span><input id="apSsid" type="text" maxlength="31" value="SMART-HEIGHT-ESP8266"></label>
            <label class="field"><span>Password AP</span><input id="apPass" type="password" maxlength="63" placeholder="Kosong = tidak diubah"></label>
          </div>
          <p class="hint">Kolom password dikosongkan untuk menjaga nilai lama. Ketik <b>-</b> untuk menghapus password (AP terbuka). Perubahan Wi-Fi berlaku setelah perangkat di-restart. Jika STA gagal terhubung, perangkat otomatis kembali ke mode Access Point.</p>
          <button class="btn btn-sm btn-gold" id="btnBuzzerTest" type="button"><svg><use href="#i-bell"/></svg><span>Uji Buzzer</span></button>
        </div>

        <div class="tab-pane" id="tab-diagnostics">
          <div class="diag-head">
            <p class="hint">Data langsung dari perangkat: memori, flash, Wi-Fi, sampel sensor mentah, dan log sistem 24 kejadian terakhir.</p>
            <button class="btn btn-sm" id="btnRefreshDiag" type="button"><svg><use href="#i-reset"/></svg><span>Muat Ulang</span></button>
          </div>
          <div class="diag-grid" id="diagGrid"><div class="empty-inline">Memuat diagnostik…</div></div>
          <h3 class="diag-sub">Sampel Sensor Terakhir</h3>
          <div class="sample-strip" id="diagSamples">—</div>
          <h3 class="diag-sub">Event Log</h3>
          <div class="log-list" id="diagLog"></div>
        </div>
      </div>
      <div class="modal-foot">
        <span class="save-hint">Perubahan standar langsung tersimpan di EEPROM ESP8266.</span>
        <button class="btn btn-primary" id="btnSaveSettings" type="button"><svg><use href="#i-save"/></svg><span>SIMPAN PENGATURAN</span></button>
      </div>
    </div>
  </div>

  <div class="toast" id="toast" hidden><svg><use href="#i-check"/></svg><span id="toastText"></span></div>

  <script src="/script.js"></script>
</body>
</html>
)HTMLASSET";

const char PAGE_CSS[] PROGMEM = R"CSSASSET(
/* =========================================================
   SMART HEIGHT SYSTEM — Dashboard Style
   Tema: Navy + Putih + Aksen Emas. Full offline (tanpa CDN).
   ========================================================= */

:root {
  --navy-950: #050e1d;
  --navy-900: #071426;
  --navy-850: #0a1b32;
  --navy-800: #0d2440;
  --navy-700: #123354;
  --line: rgba(255, 255, 255, 0.09);
  --line-gold: rgba(212, 175, 55, 0.35);
  --gold: #d4af37;
  --gold-light: #f4d06f;
  --gold-deep: #a8842a;
  --white: #f4f8ff;
  --muted: #8ea4c2;
  --muted-2: #647f9f;
  --green: #34d399;
  --green-bg: rgba(52, 211, 153, 0.12);
  --red: #ff6b7a;
  --red-bg: rgba(255, 107, 122, 0.12);
  --amber: #fbbf24;
  --radius: 16px;
  --radius-sm: 10px;
  --shadow: 0 18px 45px rgba(0, 0, 0, 0.35);
  --font: "Segoe UI", Inter, Roboto, "Helvetica Neue", Arial, system-ui, -apple-system, sans-serif;
}

* { box-sizing: border-box; }

html { scroll-behavior: smooth; }

body {
  margin: 0;
  min-height: 100vh;
  font-family: var(--font);
  color: var(--white);
  background:
    radial-gradient(900px 520px at 12% -8%, rgba(19, 67, 120, 0.55), transparent 62%),
    radial-gradient(700px 420px at 92% 4%, rgba(212, 175, 55, 0.11), transparent 60%),
    linear-gradient(160deg, var(--navy-950) 0%, var(--navy-900) 45%, #061226 100%);
  background-attachment: fixed;
  overflow-x: hidden;
  -webkit-font-smoothing: antialiased;
}

body::before {
  content: "";
  position: fixed;
  inset: 0;
  pointer-events: none;
  z-index: 0;
  background-image:
    linear-gradient(rgba(255, 255, 255, 0.022) 1px, transparent 1px),
    linear-gradient(90deg, rgba(255, 255, 255, 0.022) 1px, transparent 1px);
  background-size: 44px 44px;
  mask-image: linear-gradient(to bottom, #000 0%, transparent 85%);
}

.svg-sprite { position: absolute; width: 0; height: 0; overflow: hidden; }

svg {
  width: 18px;
  height: 18px;
  fill: none;
  stroke: currentColor;
  stroke-width: 1.8;
  stroke-linecap: round;
  stroke-linejoin: round;
  flex: none;
}

.ambient { position: fixed; inset: 0; z-index: 0; pointer-events: none; overflow: hidden; }
.ambient span { position: absolute; border-radius: 50%; filter: blur(90px); opacity: 0.25; }
.ambient span:nth-child(1) { width: 420px; height: 420px; background: #1d6fd4; top: -180px; left: 8%; animation: drift 18s ease-in-out infinite alternate; }
.ambient span:nth-child(2) { width: 340px; height: 340px; background: #d4af37; bottom: -180px; right: 6%; opacity: 0.12; animation: drift 22s ease-in-out infinite alternate-reverse; }
.ambient span:nth-child(3) { width: 300px; height: 300px; background: #2dd4bf; top: 42%; left: -180px; opacity: 0.10; animation: drift 26s ease-in-out infinite alternate; }
@keyframes drift { to { transform: translate3d(70px, 50px, 0) scale(1.15); } }

.wrap { width: min(1320px, 100% - 48px); margin: 0 auto; position: relative; z-index: 1; }

/* ---------------- Header ---------------- */
.topbar {
  position: sticky;
  top: 0;
  z-index: 40;
  background: rgba(5, 14, 29, 0.82);
  backdrop-filter: blur(18px);
  -webkit-backdrop-filter: blur(18px);
  border-bottom: 1px solid var(--line);
}
.topbar-inner { display: flex; align-items: center; justify-content: space-between; gap: 20px; padding: 15px 0; }
.brand { display: flex; align-items: center; gap: 14px; min-width: 0; }
.brand-mark {
  width: 46px; height: 46px; flex: none;
  display: grid; place-items: center;
  border-radius: 13px;
  color: var(--navy-950);
  background: linear-gradient(145deg, var(--gold-light), var(--gold) 55%, var(--gold-deep));
  box-shadow: 0 0 0 1px rgba(244, 208, 111, 0.35), 0 8px 24px rgba(212, 175, 55, 0.22);
}
.brand-mark svg { width: 25px; height: 25px; stroke-width: 2; }
.brand-text { min-width: 0; }
.brand-text h1 {
  margin: 0; font-size: clamp(13px, 1.6vw, 19px); font-weight: 800; letter-spacing: 0.055em;
  line-height: 1.25; white-space: nowrap; overflow: hidden; text-overflow: ellipsis;
  background: linear-gradient(90deg, #fff, var(--gold-light));
  -webkit-background-clip: text; background-clip: text; color: transparent;
}
.brand-text p { margin: 4px 0 0; font-size: 10.5px; letter-spacing: 0.19em; color: var(--muted); font-weight: 600; }
.topbar-actions { display: flex; align-items: center; gap: 10px; flex: none; }
.clock { display: flex; align-items: center; gap: 8px; color: var(--muted); font-variant-numeric: tabular-nums; font-size: 13px; font-weight: 600; }
.clock svg { width: 15px; height: 15px; color: var(--gold); }
.conn-badge {
  display: inline-flex; align-items: center; gap: 8px;
  padding: 7px 12px; border-radius: 999px;
  border: 1px solid var(--line); background: rgba(255,255,255,0.04);
  font-size: 11px; font-weight: 700; letter-spacing: 0.06em; color: var(--muted); white-space: nowrap;
}
.conn-badge i, .dot { width: 8px; height: 8px; border-radius: 50%; background: var(--amber); box-shadow: 0 0 0 4px rgba(251,191,36,0.12); }
.conn-badge.online { color: var(--green); border-color: rgba(52,211,153,0.3); background: var(--green-bg); }
.conn-badge.online i, .dot.dot-on { background: var(--green); box-shadow: 0 0 0 4px rgba(52,211,153,0.14); animation: pulse 1.9s ease-in-out infinite; }
.conn-badge.offline { color: var(--red); border-color: rgba(255,107,122,0.3); background: var(--red-bg); }
.conn-badge.offline i, .dot.dot-off { background: var(--red); box-shadow: 0 0 0 4px rgba(255,107,122,0.12); }
@keyframes pulse { 50% { box-shadow: 0 0 0 8px rgba(52,211,153,0); } }
.icon-btn {
  width: 38px; height: 38px; display: grid; place-items: center;
  border-radius: 10px; border: 1px solid var(--line);
  background: rgba(255,255,255,0.04); color: var(--gold-light); cursor: pointer;
  transition: 0.22s ease;
}
.icon-btn:hover { background: rgba(212,175,55,0.14); border-color: var(--line-gold); transform: rotate(25deg); }

/* ---------------- Sections ---------------- */
.main { padding: 30px 0 60px; display: flex; flex-direction: column; gap: 30px; }
.section { display: flex; flex-direction: column; gap: 15px; }
.section-head { display: flex; align-items: flex-end; justify-content: space-between; gap: 16px; flex-wrap: wrap; }
.eyebrow { display: block; font-size: 10px; letter-spacing: 0.22em; font-weight: 800; color: var(--gold); margin-bottom: 5px; }
.section-head h2 { margin: 0; font-size: 19px; font-weight: 750; letter-spacing: 0.01em; }
.section-meta { display: inline-flex; align-items: center; gap: 7px; font-size: 11px; color: var(--muted); font-weight: 600; }
.section-meta svg { width: 14px; height: 14px; color: var(--muted-2); }

/* ---------------- Status cards ---------------- */
.status-grid { display: grid; grid-template-columns: repeat(6, minmax(0, 1fr)); gap: 12px; }
.status-card {
  position: relative; display: flex; align-items: center; gap: 11px;
  padding: 14px 13px; border-radius: var(--radius-sm);
  background: linear-gradient(150deg, rgba(255,255,255,0.055), rgba(255,255,255,0.018));
  border: 1px solid var(--line);
  box-shadow: inset 0 1px 0 rgba(255,255,255,0.045);
  transition: 0.25s ease;
  overflow: hidden;
}
.status-card::after { content: ""; position: absolute; left: 0; top: 0; bottom: 0; width: 2px; background: var(--gold); opacity: 0.5; }
.status-card:hover { transform: translateY(-3px); border-color: var(--line-gold); }
.status-icon {
  width: 34px; height: 34px; flex: none; border-radius: 9px;
  display: grid; place-items: center; color: var(--gold-light);
  background: rgba(212,175,55,0.10); border: 1px solid rgba(212,175,55,0.18);
}
.status-icon svg { width: 17px; height: 17px; }
.status-copy { display: flex; flex-direction: column; gap: 3px; min-width: 0; }
.status-copy span { font-size: 10px; color: var(--muted); font-weight: 600; white-space: nowrap; }
.status-copy strong { font-size: 12px; font-weight: 700; white-space: nowrap; overflow: hidden; text-overflow: ellipsis; }
.status-card .dot { position: absolute; top: 12px; right: 12px; width: 7px; height: 7px; }

/* ---------------- Panels ---------------- */
.two-col { display: grid; grid-template-columns: minmax(0, 0.95fr) minmax(0, 1.05fr); gap: 18px; align-items: stretch; }
.panel {
  border-radius: var(--radius);
  border: 1px solid var(--line);
  background: linear-gradient(160deg, rgba(13, 36, 64, 0.92), rgba(7, 20, 38, 0.92));
  box-shadow: var(--shadow), inset 0 1px 0 rgba(255,255,255,0.05);
  overflow: hidden;
  position: relative;
}
.panel::before {
  content: ""; position: absolute; top: 0; left: 0; right: 0; height: 1px;
  background: linear-gradient(90deg, transparent, var(--gold), transparent); opacity: 0.55;
}
.panel-head {
  display: flex; align-items: center; justify-content: space-between; gap: 12px;
  padding: 20px 22px 15px; border-bottom: 1px solid var(--line);
}
.panel-head h2 { margin: 0; font-size: 17px; font-weight: 750; }
.panel-body { padding: 22px; }
.chip {
  display: inline-flex; align-items: center; gap: 7px;
  padding: 6px 11px; border-radius: 999px; font-size: 10px; font-weight: 750; letter-spacing: 0.07em;
  border: 1px solid var(--line); background: rgba(255,255,255,0.04); color: var(--muted); white-space: nowrap;
}
.chip svg { width: 13px; height: 13px; }
.chip i { width: 6px; height: 6px; border-radius: 50%; background: var(--amber); }
.chip-gold { color: var(--gold-light); border-color: var(--line-gold); background: rgba(212,175,55,0.10); }
.chip.running { color: var(--amber); border-color: rgba(251,191,36,0.4); background: rgba(251,191,36,0.1); }
.chip.running i { background: var(--amber); animation: pulse 1s infinite; }

/* ---------------- Form ---------------- */
.form-grid { display: grid; grid-template-columns: repeat(2, minmax(0, 1fr)); gap: 16px; }
.field { display: flex; flex-direction: column; gap: 8px; min-width: 0; }
.field-full { grid-column: 1 / -1; }
.field > span { font-size: 11px; font-weight: 700; color: var(--muted); letter-spacing: 0.04em; display: flex; align-items: center; gap: 8px; }
.field input, .field select {
  width: 100%; height: 43px; padding: 0 13px;
  color: var(--white); font-family: var(--font); font-size: 13px; font-weight: 600; letter-spacing: 0.02em;
  background: rgba(4, 13, 27, 0.72);
  border: 1px solid var(--line); border-radius: 9px; outline: none;
  transition: 0.2s ease;
}
.field input::placeholder { color: #55708f; font-weight: 500; }
.field input:hover, .field select:hover { border-color: rgba(212,175,55,0.35); }
.field input:focus, .field select:focus { border-color: var(--gold); box-shadow: 0 0 0 3px rgba(212,175,55,0.12); }
.field input[readonly] { color: var(--gold-light); cursor: not-allowed; background: rgba(212,175,55,0.06); }
.field select { appearance: none; cursor: pointer; padding-right: 34px;
  background-image: url("data:image/svg+xml,%3Csvg xmlns='http://www.w3.org/2000/svg' width='12' height='12' viewBox='0 0 24 24' fill='none' stroke='%23d4af37' stroke-width='2.5' stroke-linecap='round'%3E%3Cpath d='m6 9 6 6 6-6'/%3E%3C/svg%3E");
  background-repeat: no-repeat; background-position: right 12px center;
}
.field select option { background: var(--navy-850); color: var(--white); }
.mode-badge { font-size: 8px; padding: 3px 7px; border-radius: 999px; font-style: normal; letter-spacing: 0.1em; background: rgba(52,211,153,0.14); color: var(--green); border: 1px solid rgba(52,211,153,0.3); }
.mode-badge.manual { background: rgba(251,191,36,0.14); color: var(--amber); border-color: rgba(251,191,36,0.3); }
.input-wrap { position: relative; }
.input-wrap .unit { position: absolute; right: 13px; top: 50%; transform: translateY(-50%); font-size: 10px; font-weight: 800; color: var(--muted-2); pointer-events: none; letter-spacing: 0.1em; }
.input-wrap input { padding-right: 46px; }
.segmented { display: grid; grid-template-columns: 1fr 1fr; gap: 8px; }
.seg {
  height: 43px; display: flex; align-items: center; justify-content: center; gap: 8px;
  border-radius: 9px; border: 1px solid var(--line); background: rgba(4,13,27,0.72);
  color: var(--muted); font-family: var(--font); font-size: 12px; font-weight: 700; cursor: pointer; transition: 0.2s ease;
}
.seg svg { width: 15px; height: 15px; }
.seg:hover { border-color: var(--line-gold); color: var(--white); }
.seg.active { color: var(--navy-950); background: linear-gradient(140deg, var(--gold-light), var(--gold)); border-color: var(--gold); box-shadow: 0 6px 18px rgba(212,175,55,0.2); }
.notice {
  display: flex; gap: 10px; align-items: flex-start;
  padding: 12px 13px; border-radius: 10px;
  background: rgba(212,175,55,0.07); border: 1px solid rgba(212,175,55,0.2);
}
.notice svg { width: 16px; height: 16px; color: var(--gold); margin-top: 1px; }
.notice p { margin: 0; font-size: 10.5px; line-height: 1.6; color: #b9c8dc; }
.notice strong { color: var(--gold-light); }

/* ---------------- Measurement ---------------- */
.panel-measure { background: linear-gradient(165deg, rgba(15, 42, 74, 0.95), rgba(6, 18, 34, 0.96)); }
.reading { text-align: center; padding: 6px 0 18px; position: relative; }
.reading-label { font-size: 11px; font-weight: 800; letter-spacing: 0.3em; color: var(--muted); }
.reading-value {
  display: flex; align-items: baseline; justify-content: center; gap: 9px; margin: 8px 0 6px;
  font-variant-numeric: tabular-nums;
}
.reading-value span {
  font-size: clamp(52px, 8vw, 86px); line-height: 1; font-weight: 800; letter-spacing: -0.04em;
  background: linear-gradient(180deg, #ffffff 10%, var(--gold-light) 62%, var(--gold) 100%);
  -webkit-background-clip: text; background-clip: text; color: transparent;
  text-shadow: 0 0 42px rgba(212,175,55,0.16);
}
.reading-value small { font-size: 16px; font-weight: 800; color: var(--gold); letter-spacing: 0.1em; }
.reading-value.live span { animation: valueIn 0.45s cubic-bezier(.2,.9,.3,1); }
@keyframes valueIn { from { opacity: 0.3; transform: translateY(8px) scale(0.97); filter: blur(3px); } to { opacity: 1; transform: none; filter: none; } }
.reading-rule { display: flex; align-items: center; justify-content: center; gap: 10px; color: var(--muted-2); font-size: 10px; letter-spacing: 0.05em; }
.reading-rule i { width: 34px; height: 1px; background: linear-gradient(90deg, transparent, var(--line-gold)); }
.reading-rule i:last-child { transform: scaleX(-1); }
.progress { height: 4px; border-radius: 99px; background: rgba(255,255,255,0.07); margin: 18px auto 0; max-width: 420px; overflow: hidden; }
.progress-fill { height: 100%; width: 0%; border-radius: 99px; background: linear-gradient(90deg, var(--gold-deep), var(--gold-light)); box-shadow: 0 0 14px rgba(212,175,55,0.5); transition: width 0.3s ease; }
.progress-fill.active { animation: shimmer 1.3s linear infinite; background-size: 200% 100%; }
@keyframes shimmer { to { background-position: -200% 0; } }
.metrics { display: grid; grid-template-columns: repeat(4, minmax(0,1fr)); gap: 9px; margin-bottom: 18px; }
.metric { padding: 12px 11px; border-radius: 10px; background: rgba(255,255,255,0.035); border: 1px solid var(--line); }
.metric span { display: block; font-size: 9.5px; color: var(--muted); font-weight: 600; margin-bottom: 6px; white-space: nowrap; }
.metric strong { font-size: 17px; font-weight: 750; font-variant-numeric: tabular-nums; color: var(--white); }
.metric strong small { font-size: 10px; color: var(--muted-2); font-weight: 600; }
.result-panel {
  display: flex; align-items: center; gap: 13px;
  padding: 14px; border-radius: 12px;
  border: 1px solid var(--line); background: rgba(255,255,255,0.035);
  transition: 0.3s ease;
}
.result-icon { width: 40px; height: 40px; flex: none; border-radius: 10px; display: grid; place-items: center; background: rgba(255,255,255,0.06); color: var(--muted); }
.result-icon svg { width: 22px; height: 22px; stroke-width: 2.4; }
.result-copy { flex: 1; min-width: 0; }
.result-copy strong { display: block; font-size: 13px; font-weight: 800; letter-spacing: 0.04em; }
.result-copy p { margin: 4px 0 0; font-size: 10.5px; color: var(--muted); line-height: 1.5; }
.result-badge { font-size: 9px; font-weight: 800; letter-spacing: 0.1em; padding: 6px 9px; border-radius: 7px; background: rgba(255,255,255,0.07); color: var(--muted); white-space: nowrap; }
.result-panel[data-state="pass"] { border-color: rgba(52,211,153,0.4); background: var(--green-bg); }
.result-panel[data-state="pass"] .result-icon { background: rgba(52,211,153,0.18); color: var(--green); }
.result-panel[data-state="pass"] .result-copy strong { color: var(--green); }
.result-panel[data-state="fail"] { border-color: rgba(255,107,122,0.4); background: var(--red-bg); }
.result-panel[data-state="fail"] .result-icon { background: rgba(255,107,122,0.18); color: var(--red); }
.result-panel[data-state="fail"] .result-copy strong { color: var(--red); }
.result-panel[data-state="pass"] .result-badge { background: rgba(52,211,153,0.2); color: var(--green); }
.result-panel[data-state="fail"] .result-badge { background: rgba(255,107,122,0.2); color: var(--red); }
.result-panel.flash { animation: resultFlash 0.6s ease; }
@keyframes resultFlash { 0% { transform: scale(0.97); opacity: 0.4; } 60% { transform: scale(1.015); } 100% { transform: none; opacity: 1; } }

/* ---------------- Controls ---------------- */
.controls { display: grid; grid-template-columns: repeat(6, minmax(0, 1fr)); gap: 11px; }
.btn {
  min-height: 48px; display: inline-flex; align-items: center; justify-content: center; gap: 9px;
  padding: 0 14px; border-radius: 10px; cursor: pointer;
  border: 1px solid var(--line); background: rgba(255,255,255,0.045); color: #cbd9ea;
  font-family: var(--font); font-size: 11px; font-weight: 800; letter-spacing: 0.06em;
  transition: 0.2s ease; white-space: nowrap;
}
.btn svg { width: 16px; height: 16px; }
.btn:hover:not(:disabled) { transform: translateY(-2px); border-color: var(--line-gold); color: #fff; background: rgba(255,255,255,0.085); box-shadow: 0 8px 22px rgba(0,0,0,0.25); }
.btn:active:not(:disabled) { transform: translateY(0); }
.btn:disabled { opacity: 0.36; cursor: not-allowed; }
.btn-primary { color: var(--navy-950); border-color: var(--gold); background: linear-gradient(140deg, var(--gold-light), var(--gold) 60%, var(--gold-deep)); box-shadow: 0 8px 24px rgba(212,175,55,0.22); }
.btn-primary:hover:not(:disabled) { color: var(--navy-950); background: linear-gradient(140deg, #ffe4a0, var(--gold-light)); }
.btn-gold { color: var(--gold-light); border-color: var(--line-gold); background: rgba(212,175,55,0.1); }
.btn-danger { color: var(--red); border-color: rgba(255,107,122,0.32); background: rgba(255,107,122,0.09); }
.btn-danger-ghost { color: #d8a1a8; }
.btn-sm { min-height: 36px; padding: 0 11px; font-size: 10px; }
.control-note { display: flex; align-items: flex-start; gap: 8px; margin: 2px 0 0; font-size: 10.5px; color: var(--muted-2); line-height: 1.5; }
.control-note svg { width: 14px; height: 14px; color: var(--gold); margin-top: 1px; }

/* ---------------- History ---------------- */
.history-tools { display: flex; align-items: center; gap: 8px; flex-wrap: wrap; }
.search { display: flex; align-items: center; gap: 8px; height: 36px; padding: 0 11px; border-radius: 9px; border: 1px solid var(--line); background: rgba(4,13,27,0.7); }
.search svg { width: 14px; height: 14px; color: var(--muted-2); }
.search input { width: 180px; border: 0; outline: 0; background: transparent; color: var(--white); font-family: var(--font); font-size: 11px; }
.search input::placeholder { color: var(--muted-2); }
.table-panel { border-radius: var(--radius); }
.table-scroll { overflow-x: auto; }
table { width: 100%; border-collapse: collapse; font-size: 11px; }
thead th {
  text-align: left; padding: 13px 14px; white-space: nowrap;
  font-size: 9px; letter-spacing: 0.12em; font-weight: 800; color: var(--gold);
  background: rgba(212,175,55,0.055); border-bottom: 1px solid var(--line);
}
tbody td { padding: 12px 14px; border-bottom: 1px solid rgba(255,255,255,0.045); color: #c8d6e8; white-space: nowrap; }
tbody tr:last-child td { border-bottom: 0; }
tbody tr:hover td { background: rgba(255,255,255,0.028); }
tbody td:nth-child(1) { color: var(--muted-2); font-variant-numeric: tabular-nums; }
tbody td:nth-child(6) { color: var(--white); font-weight: 750; font-variant-numeric: tabular-nums; }
tbody td.empty { text-align: center; color: var(--muted-2); padding: 28px; }
.pill { display: inline-block; padding: 4px 9px; border-radius: 999px; font-size: 9px; font-weight: 800; letter-spacing: 0.05em; }
.pill.pass { color: var(--green); background: var(--green-bg); border: 1px solid rgba(52,211,153,0.28); }
.pill.fail { color: var(--red); background: var(--red-bg); border: 1px solid rgba(255,107,122,0.28); }
.row-del { width: 26px; height: 26px; border-radius: 7px; border: 1px solid transparent; background: transparent; color: var(--muted-2); cursor: pointer; display: grid; place-items: center; }
.row-del:hover { color: var(--red); border-color: rgba(255,107,122,0.3); background: var(--red-bg); }
.row-del svg { width: 14px; height: 14px; }
.table-foot { display: flex; justify-content: space-between; padding: 12px 14px; border-top: 1px solid var(--line); font-size: 10px; color: var(--muted); }
.table-foot b { color: var(--gold-light); }

/* ---------------- Footer ---------------- */
.footer { border-top: 1px solid var(--line); background: rgba(4,11,22,0.72); position: relative; z-index: 1; }
.footer-inner { display: flex; align-items: center; justify-content: space-between; gap: 24px; padding: 22px 0 30px; flex-wrap: wrap; }
.footer-inner > div { display: flex; flex-direction: column; gap: 4px; }
.footer-inner strong { font-size: 11px; letter-spacing: 0.16em; color: var(--gold-light); }
.footer-inner span { font-size: 10px; color: var(--muted-2); }
.footer-inner p { display: flex; align-items: flex-start; gap: 8px; max-width: 720px; margin: 0; font-size: 10px; line-height: 1.6; color: var(--muted-2); }
.footer-inner p svg { width: 15px; height: 15px; color: var(--gold); margin-top: 1px; }
.footer-inner p b { color: #c8d6e8; }

/* ---------------- Modal ---------------- */
.modal { position: fixed; inset: 0; z-index: 80; display: grid; place-items: center; padding: 20px; }
.modal[hidden] { display: none; }
.modal-backdrop { position: absolute; inset: 0; background: rgba(2,7,15,0.78); backdrop-filter: blur(6px); }
.modal-card {
  position: relative; width: min(900px, 100%); max-height: min(86vh, 800px);
  display: flex; flex-direction: column;
  border-radius: 18px; border: 1px solid var(--line-gold);
  background: linear-gradient(160deg, #0d2440, #071426);
  box-shadow: 0 30px 80px rgba(0,0,0,0.6);
  animation: modalIn 0.25s ease;
}
@keyframes modalIn { from { opacity: 0; transform: translateY(14px) scale(0.98); } to { opacity: 1; transform: none; } }
.modal-head { display: flex; align-items: center; justify-content: space-between; padding: 20px 22px; border-bottom: 1px solid var(--line); }
.modal-head h2 { margin: 0; font-size: 17px; }
.modal-body { padding: 20px 22px; overflow-y: auto; }
.modal-foot { display: flex; align-items: center; justify-content: space-between; gap: 12px; padding: 15px 22px; border-top: 1px solid var(--line); flex-wrap: wrap; }
.save-hint { font-size: 10px; color: var(--muted-2); }
.settings-tabs { display: flex; gap: 8px; margin-bottom: 16px; }
.tab { padding: 9px 14px; border-radius: 8px; border: 1px solid var(--line); background: rgba(255,255,255,0.03); color: var(--muted); font-family: var(--font); font-size: 11px; font-weight: 750; cursor: pointer; }
.tab.active { color: var(--navy-950); background: var(--gold); border-color: var(--gold); }
.tab-pane { display: none; }
.tab-pane.active { display: block; }
.hint { font-size: 10.5px; line-height: 1.6; color: var(--muted); margin: 0 0 14px; }
.hint b { color: var(--gold-light); }
.standard-table-wrap { max-height: 46vh; overflow: auto; border: 1px solid var(--line); border-radius: 10px; }
.standard-table { font-size: 11px; }
.standard-table thead th { position: sticky; top: 0; z-index: 2; }
.standard-table input { width: 100%; height: 32px; padding: 0 8px; font-size: 11px; background: rgba(4,13,27,0.8); border: 1px solid var(--line); border-radius: 6px; color: var(--white); outline: none; }
.standard-table input:focus { border-color: var(--gold); }
.standard-table input[type="number"] { width: 78px; text-align: center; }
.standard-table td { padding: 7px 9px; }
.standard-table td:first-child { font-family: ui-monospace, Consolas, monospace; font-size: 10px; color: var(--gold-light); }
#tab-network { margin-top: 4px; }
#tab-network .btn { margin-top: 6px; }

/* ---------------- Toast ---------------- */
.toast {
  position: fixed; right: 22px; bottom: 22px; z-index: 100;
  display: flex; align-items: center; gap: 10px; max-width: min(380px, calc(100vw - 44px));
  padding: 13px 16px; border-radius: 11px;
  background: #0f2a44; border: 1px solid var(--line-gold); box-shadow: var(--shadow);
  font-size: 12px; font-weight: 650; color: var(--white);
  animation: toastIn 0.28s ease;
}
.toast[hidden] { display: none; }
.toast svg { color: var(--green); }
.toast.error { border-color: rgba(255,107,122,0.45); }
.toast.error svg { color: var(--red); }
.toast.info svg { color: var(--gold); }
@keyframes toastIn { from { opacity: 0; transform: translateY(12px); } to { opacity: 1; transform: none; } }

/* ---------------- v2.0 Advanced ---------------- */
.top-version { font-size: 9px; padding: 6px 10px; }
.live-chart { display: block; width: 100%; max-width: 420px; height: 46px; margin: 10px auto 0; opacity: 0.9; }

.switch-wrap { display: inline-flex; align-items: center; gap: 10px; font-size: 11px; font-weight: 700; color: var(--muted); }
.switch {
  width: 48px; height: 26px; border-radius: 99px; border: 1px solid var(--line);
  background: rgba(255,255,255,0.07); position: relative; cursor: pointer; transition: 0.25s ease; padding: 0;
}
.switch i {
  position: absolute; top: 3px; left: 3px; width: 18px; height: 18px; border-radius: 50%;
  background: var(--muted); transition: 0.25s ease;
}
.switch[aria-checked="true"] { background: linear-gradient(90deg, var(--gold-deep), var(--gold)); border-color: var(--gold); }
.switch[aria-checked="true"] i { left: 25px; background: var(--navy-950); }
.auto-grid { grid-template-columns: minmax(0, 1.1fr) minmax(0, 0.9fr); }
.queue-actions { display: flex; gap: 8px; flex-wrap: wrap; margin-bottom: 14px; }
.queue-list { display: flex; flex-direction: column; gap: 7px; max-height: 230px; overflow-y: auto; }
.queue-row {
  display: flex; align-items: center; gap: 10px; padding: 9px 11px; border-radius: 9px;
  background: rgba(255,255,255,0.035); border: 1px solid var(--line);
}
.queue-row .qno { width: 24px; height: 24px; flex: none; display: grid; place-items: center; border-radius: 7px; background: rgba(212,175,55,0.14); color: var(--gold-light); font-size: 10px; font-weight: 800; }
.queue-row .qmain { flex: 1; min-width: 0; }
.queue-row .qmain strong { display: block; font-size: 11px; white-space: nowrap; overflow: hidden; text-overflow: ellipsis; }
.queue-row .qmain span { font-size: 9px; color: var(--muted); }
.empty-inline { padding: 18px; text-align: center; font-size: 10.5px; color: var(--muted-2); border: 1px dashed var(--line); border-radius: 9px; }

.presence-card {
  display: flex; align-items: center; gap: 14px; padding: 14px; border-radius: 12px;
  border: 1px solid var(--line); background: rgba(255,255,255,0.035); margin-bottom: 14px;
}
.presence-card[data-state="on"] { border-color: rgba(52,211,153,0.4); background: var(--green-bg); }
.presence-card[data-state="wait"] { border-color: rgba(251,191,36,0.4); background: rgba(251,191,36,0.09); }
.radar {
  width: 54px; height: 54px; flex: none; border-radius: 50%; display: grid; place-items: center;
  border: 1px solid var(--line-gold); color: var(--gold); position: relative;
}
.radar svg { width: 24px; height: 24px; }
.radar i { position: absolute; inset: 6px; border-radius: 50%; border: 1px solid rgba(212,175,55,0.25); animation: radar 1.8s ease-out infinite; }
@keyframes radar { 0% { transform: scale(0.5); opacity: 0.9; } 100% { transform: scale(1.25); opacity: 0; } }
.presence-copy strong { display: block; font-size: 12px; letter-spacing: 0.05em; }
.presence-copy p { margin: 4px 0 0; font-size: 10px; color: var(--muted); line-height: 1.5; }
.auto-steps { display: flex; flex-direction: column; gap: 7px; }
.auto-step { display: flex; align-items: center; gap: 10px; padding: 8px 10px; border-radius: 8px; background: rgba(255,255,255,0.025); border: 1px solid var(--line); font-size: 10.5px; color: var(--muted); transition: 0.25s ease; }
.auto-step b { width: 20px; height: 20px; flex: none; display: grid; place-items: center; border-radius: 6px; background: rgba(255,255,255,0.06); font-size: 9px; color: var(--muted); }
.auto-step.active { color: var(--gold-light); border-color: var(--line-gold); background: rgba(212,175,55,0.1); }
.auto-step.active b { background: var(--gold); color: var(--navy-950); }

.stats-grid { display: grid; grid-template-columns: repeat(7, minmax(0,1fr)); gap: 10px; }
.stat-card {
  position: relative; padding: 14px 13px 16px; border-radius: 12px; overflow: hidden;
  background: linear-gradient(150deg, rgba(255,255,255,0.06), rgba(255,255,255,0.02));
  border: 1px solid var(--line);
}
.stat-card span { display: block; font-size: 9.5px; color: var(--muted); font-weight: 650; margin-bottom: 7px; white-space: nowrap; }
.stat-card strong { font-size: 23px; font-weight: 800; font-variant-numeric: tabular-nums; letter-spacing: -0.02em; }
.stat-card strong.green { color: var(--green); }
.stat-card strong.red { color: var(--red); }
.stat-line { position: absolute; bottom: 0; left: 0; right: 0; height: 2px; }
.stat-line.gold { background: linear-gradient(90deg, var(--gold-deep), var(--gold-light)); }
.stat-line.green { background: var(--green); }
.stat-line.red { background: var(--red); }
.stat-line.blue { background: #3b82f6; }

.matrix-list, .log-list { display: flex; flex-direction: column; gap: 6px; max-height: 250px; overflow-y: auto; }
.matrix-row { display: flex; align-items: center; gap: 10px; padding: 8px 10px; border-radius: 8px; background: rgba(255,255,255,0.03); border: 1px solid var(--line); font-size: 10.5px; }
.matrix-row .mname { flex: 1; min-width: 0; white-space: nowrap; overflow: hidden; text-overflow: ellipsis; }
.matrix-row .mmin { color: var(--muted); font-variant-numeric: tabular-nums; }
.matrix-row .mpill { padding: 3px 8px; border-radius: 999px; font-size: 8.5px; font-weight: 800; letter-spacing: 0.06em; }
.matrix-row .mpill.ok { color: var(--green); background: var(--green-bg); }
.matrix-row .mpill.no { color: var(--red); background: var(--red-bg); }
.matrix-row .mpill.na { color: var(--muted); background: rgba(255,255,255,0.06); }
.filter-select { height: 36px; padding: 0 10px; border-radius: 9px; border: 1px solid var(--line); background: rgba(4,13,27,0.7); color: var(--muted); font-family: var(--font); font-size: 10px; font-weight: 700; cursor: pointer; }

.diag-head { display: flex; align-items: flex-start; justify-content: space-between; gap: 12px; }
.diag-grid { display: grid; grid-template-columns: repeat(4, minmax(0,1fr)); gap: 8px; margin: 12px 0 16px; }
.diag-item { padding: 10px; border-radius: 9px; background: rgba(255,255,255,0.035); border: 1px solid var(--line); }
.diag-item span { display: block; font-size: 8.5px; color: var(--muted); margin-bottom: 5px; }
.diag-item strong { font-size: 14px; font-variant-numeric: tabular-nums; color: var(--gold-light); }
.diag-sub { margin: 16px 0 8px; font-size: 11px; letter-spacing: 0.1em; color: var(--muted); }
.sample-strip { display: flex; flex-wrap: wrap; gap: 6px; }
.sample-chip { padding: 5px 9px; border-radius: 7px; font-size: 10px; font-variant-numeric: tabular-nums; background: rgba(212,175,55,0.09); border: 1px solid var(--line-gold); color: var(--gold-light); }
.log-row { display: flex; gap: 10px; align-items: baseline; padding: 7px 9px; border-radius: 7px; background: rgba(255,255,255,0.025); font-size: 10px; }
.log-row time { color: var(--muted-2); font-variant-numeric: tabular-nums; flex: none; }
.log-row b { font-size: 8px; letter-spacing: 0.08em; padding: 2px 6px; border-radius: 5px; background: rgba(255,255,255,0.06); color: var(--muted); }
.log-row b.PASS, .log-row b.NET, .log-row b.SYS { color: var(--green); background: var(--green-bg); }
.log-row b.FAIL, .log-row b.ERROR { color: var(--red); background: var(--red-bg); }
.log-row b.AUTO, .log-row b.QUEUE, .log-row b.CFG { color: var(--gold); background: rgba(212,175,55,0.12); }
.log-row span { color: #c3d2e5; }

/* ---------------- Responsive ---------------- */
@media (max-width: 1180px) {
  .status-grid { grid-template-columns: repeat(3, minmax(0, 1fr)); }
  .controls { grid-template-columns: repeat(3, minmax(0, 1fr)); }
}
@media (max-width: 920px) {
  .wrap { width: min(100% - 32px, 1320px); }
  .two-col { grid-template-columns: 1fr; }
  .brand-text h1 { white-space: normal; font-size: 14px; }
  .brand-text p { font-size: 9px; }
  .clock { display: none; }
}
@media (max-width: 640px) {
  .topbar-inner { padding: 11px 0; }
  .brand-mark { width: 38px; height: 38px; border-radius: 10px; }
  .brand-mark svg { width: 21px; height: 21px; }
  .conn-badge { padding: 6px 9px; font-size: 9px; }
  .main { padding: 22px 0 44px; gap: 24px; }
  .status-grid { grid-template-columns: repeat(2, minmax(0, 1fr)); gap: 9px; }
  .status-card { padding: 11px; }
  .status-copy span { font-size: 9px; }
  .status-copy strong { font-size: 11px; }
  .panel-head, .panel-body { padding: 16px; }
  .form-grid { grid-template-columns: 1fr; gap: 13px; }
  .field-full { grid-column: auto; }
  .metrics { grid-template-columns: repeat(2, minmax(0,1fr)); }
  .controls { grid-template-columns: repeat(2, minmax(0,1fr)); gap: 9px; }
  .btn { font-size: 10px; min-height: 46px; padding: 0 9px; }
  .section-head { align-items: flex-start; }
  .history-tools { width: 100%; }
  .search { flex: 1; }
  .search input { width: 100%; }
  .result-panel { flex-wrap: wrap; }
  .result-badge { margin-left: 53px; }
  .footer-inner { flex-direction: column; align-items: flex-start; gap: 14px; }
  .modal { padding: 8px; }
  .modal-card { max-height: 94vh; }
  .modal-head, .modal-body, .modal-foot { padding: 15px; }
  .toast { right: 12px; bottom: 12px; }
}

@media (max-width: 1180px) {
  .stats-grid { grid-template-columns: repeat(4, minmax(0,1fr)); }
}
@media (max-width: 920px) {
  .auto-grid { grid-template-columns: 1fr; }
  .stats-grid { grid-template-columns: repeat(3, minmax(0,1fr)); }
}
@media (max-width: 640px) {
  .stats-grid { grid-template-columns: repeat(2, minmax(0,1fr)); gap: 8px; }
  .stat-card strong { font-size: 19px; }
  .diag-grid { grid-template-columns: repeat(2, minmax(0,1fr)); }
  .top-version { display: none; }
  .history-tools .filter-select { width: 100%; }
  .queue-actions .btn { flex: 1; }
}

/* ---------------- Print ---------------- */
@media print {
  body { background: #fff !important; color: #111 !important; }
  body::before, .ambient, .topbar, .controls, .history-tools, .footer, .modal, .toast, .notice { display: none !important; }
  .wrap { width: 100%; }
  .panel, .status-card, .table-panel { border-color: #bbb !important; background: #fff !important; box-shadow: none !important; }
  .brand-text h1, .section-head h2, .panel-head h2, .reading-value span, .metric strong, .result-copy strong, .status-copy strong, tbody td { color: #111 !important; -webkit-text-fill-color: #111 !important; }
  .eyebrow, .reading-label, .field > span, .metric span, thead th, .status-copy span, .brand-text p, .section-meta { color: #555 !important; }
  .result-panel { border: 1px solid #999 !important; background: #fff !important; }
  .result-panel[data-state="pass"] .result-copy strong { color: #087a4b !important; }
  .result-panel[data-state="fail"] .result-copy strong { color: #b12033 !important; }
}
)CSSASSET";

const char PAGE_JS[] PROGMEM = R"JSASSET(
/* =========================================================
   SMART HEIGHT SYSTEM — Dashboard Logic
   Berkomunikasi dengan ESP8266 melalui Fetch API (tanpa reload).
   ========================================================= */

'use strict';

const $ = (id) => document.getElementById(id);

const state = {
  status: null,
  standards: [],
  settings: null,
  history: [],
  queue: [],
  stats: null,
  diagnostics: null,
  liveDistances: [],
  gender: 'pria',
  lastSeq: -1,
  lastNoticeSeq: -1,
  pollCount: 0
};

/* ------------------ HTTP helpers ------------------ */
async function request(path, options = {}) {
  try {
    const res = await fetch(path, Object.assign({ cache: 'no-store' }, options));
    if (!res.ok) throw new Error('HTTP ' + res.status);
    const type = res.headers.get('content-type') || '';
    return type.indexOf('json') !== -1 ? await res.json() : await res.text();
  } catch (err) {
    setConnection(false, err.message);
    return null;
  }
}

async function post(path, data = {}) {
  const result = await request(path, {
    method: 'POST',
    headers: { 'Content-Type': 'application/x-www-form-urlencoded;charset=UTF-8' },
    body: new URLSearchParams(data)
  });
  if (result === null) throw new Error('Tidak dapat terhubung ke ESP8266');
  if (result.ok === false) throw new Error(result.error || 'Permintaan gagal');
  return result;
}

function setConnection(online, detail) {
  const badge = $('connBadge');
  badge.classList.toggle('online', !!online);
  badge.classList.toggle('offline', !online);
  badge.querySelector('span').textContent = online ? 'Terhubung' : (detail ? 'Terputus · ' + detail : 'Terputus');
}

function toast(message, kind = 'ok') {
  const el = $('toast');
  $('toastText').textContent = message;
  el.className = 'toast' + (kind === 'error' ? ' error' : kind === 'info' ? ' info' : '');
  el.hidden = false;
  clearTimeout(toast._timer);
  toast._timer = setTimeout(() => { el.hidden = true; }, 3600);
}

const num = (value, digits = 2) => (isFinite(Number(value)) ? Number(value).toFixed(digits) : '—');

function formPayload() {
  return {
    nama: $('nama').value.trim(),
    jenis: state.gender,
    instansi: $('instansi').value,
    jalur: $('jalur').value,
    kategori: $('kategori').value,
    minimumManual: $('minimum').value,
    waktu: new Date().toLocaleString('id-ID', { hour12: false })
  };
}

/* ------------------ Status ------------------ */
function setDot(id, kind) {
  const el = $(id);
  el.className = 'dot ' + (kind === 'on' ? 'dot-on' : kind === 'off' ? 'dot-off' : 'dot-wait');
}

function applyStatus(s) {
  if (!s) return;
  state.status = s;
  setConnection(true);

  $('uptime').textContent = s.uptimeText || '00:00:00';

  $('stEsp').textContent = 'Online · v' + (s.firmware || '1.0');
  setDot('dotEsp', 'on');

  const sensorText = String(s.components?.sensor || 'siap');
  $('stSensor').textContent = sensorText;
  setDot('dotSensor', sensorText.indexOf('error') !== -1 ? 'off' : sensorText.indexOf('mengukur') !== -1 ? 'wait' : 'on');

  $('stLcd').textContent = s.components?.lcd === 'online' ? 'Aktif 16x2' : 'Error';
  setDot('dotLcd', s.components?.lcd === 'online' ? 'on' : 'off');

  $('stBuzzer').textContent = s.buzzerActive ? 'Berbunyi…' : 'Siap';
  setDot('dotBuzzer', s.buzzerActive ? 'wait' : 'on');

  const wifi = s.wifi || {};
  $('stWifi').textContent = (wifi.mode || 'AP') + ' · ' + (wifi.connected ? 'Terhubung' : 'Menunggu');
  setDot('dotWifi', wifi.connected ? 'on' : 'off');

  $('stIp').textContent = s.ip || '—';
  setDot('dotIp', s.ip ? 'on' : 'off');

  // Chip status pengukuran
  const chip = $('measureState');
  chip.classList.toggle('running', !!(s.measuring || s.calibrating));
  chip.innerHTML = '<i></i><span></span>';
  chip.querySelector('span').textContent = s.measuring ? 'Mengukur…' : s.calibrating ? 'Kalibrasi…' : 'Siap';

  // Tombol
  $('btnStart').disabled = !!(s.measuring || s.calibrating);
  $('btnStop').disabled = !s.measuring;
  $('btnCalibrate').disabled = !!(s.measuring || s.calibrating);

  // Progress
  const progress = Number(s.progress || 0);
  $('progressFill').style.width = Math.max(0, Math.min(100, progress)) + '%';
  $('progressFill').classList.toggle('active', !!(s.measuring || s.calibrating));

  // Angka langsung
  const live = s.measuring || s.calibrating;
  const shown = live ? s.liveHeight : (s.lastResult ? s.lastResult.tinggi : 0);
  $('tinggiAngka').textContent = isFinite(Number(shown)) ? Number(shown).toFixed(2) : '0.00';
  if (live && state.pollCount % 2 === 0) {
    const box = $('tinggiAngka').parentElement;
    box.classList.remove('live'); void box.offsetWidth; box.classList.add('live');
  }

  $('jarakKepala').textContent = live && s.liveDistance > 0 ? num(s.liveDistance, 1) : (s.lastResult ? num(s.lastResult.jarakKepala, 1) : '—');
  $('refTinggi').textContent = s.calibrated ? num(s.referenceCm, 1) : '—';
  $('minTinggi').textContent = s.lastResult ? num(s.lastResult.minimum, 1) : ($('minimum').value || '—');
  $('selisih').textContent = s.lastResult ? num(Math.abs(s.lastResult.selisih), 2) : '—';

  $('readingHint').textContent = !s.calibrated
    ? 'Kalibrasi sensor terlebih dahulu'
    : live ? 'Membaca ' + (s.sampleCount || 0) + '/' + (s.sampleTotal || 0) + ' sampel…'
    : s.lastResult ? 'Hasil terakhir · ' + (s.lastResult.waktu || '') : 'Menunggu pengukuran pertama';

  // Grafik jarak langsung
  if (s.liveDistance > 0) {
    state.liveDistances.push(Number(s.liveDistance));
    if (state.liveDistances.length > 40) state.liveDistances.shift();
    drawLiveChart();
  }

  // Mode otomatis & antrean
  const autoOn = !!s.autoMode;
  $('btnAutoToggle').setAttribute('aria-checked', autoOn ? 'true' : 'false');
  $('autoLabel').textContent = autoOn ? 'Mode otomatis' : 'Mode manual';
  $('autoBadge').innerHTML = '<svg><use href="#i-wave"/></svg> ' + (autoOn ? 'AKTIF' : 'NON-AKTIF');
  $('autoBadge').classList.toggle('chip-gold', !autoOn);
  $('queueCount').innerHTML = '<i></i> ' + (s.queueCount || 0) + ' dalam antrean';

  const phase = Number(s.autoPhase || 0);
  $('presenceCard').dataset.state = autoOn ? (s.autoPerson ? 'on' : 'wait') : 'idle';
  $('presenceTitle').textContent = autoOn
    ? (s.autoPerson ? 'PESERTA TERDETEKSI' : 'MENUNGGU PESERTA')
    : 'MODE OTOMATIS NON-AKTIF';
  $('presenceDesc').textContent = autoOn
    ? (phase === 1 ? 'Sedang mengonfirmasi kestabilan posisi…' : phase === 2 ? 'Jeda sebelum peserta berikutnya.' : 'Silakan peserta berdiri tepat di bawah sensor.')
    : 'Aktifkan mode otomatis untuk deteksi kehadiran tanpa tombol.';
  document.querySelectorAll('.auto-step').forEach(el => {
    el.classList.toggle('active', autoOn && Number(el.dataset.step) === phase);
  });

  // Hasil pemeriksaan
  if (s.lastResult && Number(s.lastResult.seq) !== state.lastSeq) {
    state.lastSeq = Number(s.lastResult.seq);
    showResult(s.lastResult);
    renderMatrix(s.lastResult);
    refreshStats();
    refreshHistory();
  } else if (s.activity && s.activityKind === 'error' && Number(s.activitySeq) !== state.lastNoticeSeq) {
    state.lastNoticeSeq = Number(s.activitySeq);
    showNotice(s.activity);
  } else if (!s.lastResult && state.lastSeq === -1) {
    showIdleResult();
  }
}

function showResult(r) {
  const panel = $('resultPanel');
  const pass = !!r.lolos;
  panel.dataset.state = pass ? 'pass' : 'fail';
  $('resultIconUse').setAttribute('href', pass ? '#i-check' : '#i-x');
  $('resultTitle').textContent = pass
    ? 'SELAMAT! TINGGI BADAN MEMENUHI SYARAT'
    : 'MAAF, TINGGI BADAN BELUM MEMENUHI SYARAT';
  $('resultDesc').textContent = pass
    ? (r.nama || 'Peserta') + ' · ' + (r.jalur || '') + ' · Tinggi ' + num(r.tinggi) + ' cm, melebihi batas ' + num(r.minimum) + ' cm (' + num(r.selisih) + ' cm).'
    : (r.nama || 'Peserta') + ' · Kekurangan ' + num(Math.abs(r.selisih)) + ' cm dari batas minimum ' + num(r.minimum) + ' cm.';
  $('resultBadge').textContent = pass ? 'MEMENUHI SYARAT' : 'BELUM MEMENUHI';
  panel.classList.remove('flash'); void panel.offsetWidth; panel.classList.add('flash');
}

function showNotice(message) {
  const panel = $('resultPanel');
  panel.dataset.state = 'idle';
  $('resultIconUse').setAttribute('href', '#i-alert');
  $('resultTitle').textContent = 'PENGUKURAN TIDAK VALID';
  $('resultDesc').textContent = message;
  $('resultBadge').textContent = 'PERHATIAN';
}

function showIdleResult() {
  const panel = $('resultPanel');
  panel.dataset.state = 'idle';
  $('resultIconUse').setAttribute('href', '#i-check');
  $('resultTitle').textContent = 'BELUM ADA HASIL';
  $('resultDesc').textContent = 'Isi data peserta lalu tekan MULAI PENGUKURAN.';
  $('resultBadge').textContent = 'SIAP';
}

/* ------------------ Standar & form ------------------ */
function applyStandards(list) {
  state.standards = list || [];
  fillJalur();
  renderSettingsTable();
  updateMinimum();
}

function currentStandard() {
  return state.standards.find(x => x.id === $('jalur').value) || null;
}

function fillJalur() {
  const select = $('jalur');
  const previous = select.value;
  const instansi = $('instansi').value;
  const list = state.standards.filter(x =>
    instansi === 'Manual' ? x.instansi === 'Manual' : x.instansi === instansi
  );
  select.innerHTML = '';
  list.forEach(item => {
    const option = document.createElement('option');
    option.value = item.id;
    option.textContent = item.label;
    select.appendChild(option);
  });
  if (list.some(x => x.id === previous)) select.value = previous;
}

function updateMinimum() {
  const std = currentStandard();
  const input = $('minimum');
  const badge = $('minMode');
  const kategori = $('kategori').value;
  let value = 0;
  if (std) value = state.gender === 'wanita' ? Number(std.minWanita) : Number(std.minPria);

  const manual = kategori !== 'umum' || !value;
  input.readOnly = !manual;
  badge.textContent = manual ? 'MANUAL' : 'OTOMATIS';
  badge.classList.toggle('manual', manual);
  if (manual) {
    if (!input.value || Number(input.value) < 50) input.value = value > 0 ? value.toFixed(1) : '160';
  } else {
    input.value = value.toFixed(1);
  }
}

/* ------------------ Grafik & analitik ------------------ */
function setupCanvas(canvas) {
  if (!canvas) return null;
  const ctx = canvas.getContext('2d');
  if (!ctx) return null;
  const ratio = window.devicePixelRatio || 1;
  const w = canvas.clientWidth || 300;
  const h = Number(canvas.getAttribute('height')) || 46;
  canvas.width = w * ratio;
  canvas.height = h * ratio;
  ctx.setTransform(ratio, 0, 0, ratio, 0, 0);
  ctx.clearRect(0, 0, w, h);
  return { ctx, w, h };
}

function drawLiveChart() {
  const c = setupCanvas($('liveChart'));
  if (!c || state.liveDistances.length < 2) return;
  const { ctx, w, h } = c;
  const values = state.liveDistances;
  const min = Math.min.apply(null, values) - 2;
  const max = Math.max.apply(null, values) + 2;
  const range = Math.max(1, max - min);

  ctx.strokeStyle = 'rgba(212,175,55,0.14)';
  ctx.lineWidth = 1;
  for (let i = 1; i < 4; i++) {
    const y = (h / 4) * i;
    ctx.beginPath(); ctx.moveTo(0, y); ctx.lineTo(w, y); ctx.stroke();
  }

  ctx.beginPath();
  values.forEach((v, i) => {
    const x = (i / (values.length - 1)) * w;
    const y = h - ((v - min) / range) * (h - 6) - 3;
    if (i === 0) ctx.moveTo(x, y); else ctx.lineTo(x, y);
  });
  ctx.strokeStyle = '#f4d06f';
  ctx.lineWidth = 2;
  ctx.shadowBlur = 8;
  ctx.shadowColor = 'rgba(212,175,55,0.6)';
  ctx.stroke();
  ctx.shadowBlur = 0;
}

function drawHistoryChart(stats) {
  const c = setupCanvas($('historyChart'));
  if (!c || !stats || !stats.last || !stats.last.length) {
    if (c) { c.ctx.fillStyle = '#647f9f'; c.ctx.font = '11px sans-serif'; c.ctx.fillText('Belum ada data pengukuran.', 8, 24); }
    return;
  }
  const { ctx, w, h } = c;
  const rows = stats.last;
  const maxV = Math.max(180, Math.max.apply(null, rows.map(r => Number(r.tinggi) || 0)) + 5);
  const barW = Math.max(8, (w - 20) / rows.length - 6);
  const base = h - 26;

  ctx.strokeStyle = 'rgba(255,255,255,0.08)';
  ctx.beginPath(); ctx.moveTo(0, base); ctx.lineTo(w, base); ctx.stroke();

  rows.forEach((r, i) => {
    const value = Number(r.tinggi) || 0;
    const barH = Math.max(3, (value / maxV) * (base - 18));
    const x = 10 + i * ((w - 20) / rows.length);
    ctx.fillStyle = r.lolos ? 'rgba(52,211,153,0.85)' : 'rgba(255,107,122,0.85)';
    ctx.fillRect(x, base - barH, barW, barH);
    ctx.fillStyle = '#8ea4c2';
    ctx.font = '9px sans-serif';
    const name = String(r.nama || '').split(' ')[0].slice(0, 6);
    ctx.fillText(name, x, h - 8);
    ctx.fillStyle = '#f4f8ff';
    ctx.fillText(String(value.toFixed(0)), x, base - barH - 4);
  });
}

function renderQueue(list) {
  state.queue = list || [];
  const box = $('queueList');
  box.innerHTML = '';
  if (!state.queue.length) {
    box.innerHTML = '<div class="empty-inline">Belum ada peserta dalam antrean.</div>';
    return;
  }
  state.queue.forEach((item, index) => {
    const row = document.createElement('div');
    row.className = 'queue-row';
    const no = document.createElement('span');
    no.className = 'qno'; no.textContent = String(index + 1);
    const main = document.createElement('div');
    main.className = 'qmain';
    const strong = document.createElement('strong'); strong.textContent = item.nama || 'PESERTA';
    const sub = document.createElement('span');
    sub.textContent = [item.jenis === 'wanita' ? 'Perempuan' : 'Laki-laki', item.instansi, item.jalur,
      item.minimum > 0 ? 'min ' + num(item.minimum, 1) + ' cm' : 'minimum manual'].join(' · ');
    main.appendChild(strong); main.appendChild(sub);
    const del = document.createElement('button');
    del.type = 'button'; del.className = 'row-del'; del.title = 'Hapus dari antrean';
    del.innerHTML = '<svg><use href="#i-trash"/></svg>';
    del.addEventListener('click', () => removeQueueItem(index));
    row.appendChild(no); row.appendChild(main); row.appendChild(del);
    box.appendChild(row);
  });
}

function renderStats(stats) {
  state.stats = stats;
  if (!stats) return;
  $('statTotal').textContent = stats.total || 0;
  $('statPass').textContent = stats.pass || 0;
  $('statFail').textContent = stats.fail || 0;
  $('statRate').textContent = num(stats.passRate, 1) + '%';
  $('statAvg').textContent = num(stats.average, 2);
  $('statMax').textContent = num(stats.max, 2);
  $('statMin').textContent = num(stats.min, 2);
  drawHistoryChart(stats);
}

function renderMatrix(result) {
  const box = $('trackMatrix');
  box.innerHTML = '';
  if (!result) {
    box.innerHTML = '<div class="empty-inline">Belum ada hasil pengukuran.</div>';
    return;
  }
  const gender = result.jenis || state.gender;
  $('matrixGender').textContent = gender === 'wanita' ? 'PEREMPUAN' : 'LAKI-LAKI';
  state.standards.forEach(std => {
    const min = Number(gender === 'wanita' ? std.minWanita : std.minPria);
    const row = document.createElement('div');
    row.className = 'matrix-row';
    const name = document.createElement('span');
    name.className = 'mname'; name.textContent = std.label;
    const minEl = document.createElement('span');
    minEl.className = 'mmin'; minEl.textContent = min > 0 ? num(min, 1) + ' cm' : '—';
    const pill = document.createElement('span');
    if (min <= 0) { pill.className = 'mpill na'; pill.textContent = 'MANUAL'; }
    else if (Number(result.tinggi) >= min) { pill.className = 'mpill ok'; pill.textContent = 'LULUS'; }
    else { pill.className = 'mpill no'; pill.textContent = 'GAGAL'; }
    row.appendChild(name); row.appendChild(minEl); row.appendChild(pill);
    box.appendChild(row);
  });
}

function renderDiagnostics(diag) {
  state.diagnostics = diag;
  if (!diag) return;
  const items = [
    ['Uptime', diag.uptimeText], ['Free Heap', (diag.freeHeap / 1024).toFixed(1) + ' KB'],
    ['Fragmentasi', diag.heapFrag + '%'], ['Flash', (diag.flashSize / 1048576).toFixed(0) + ' MB'],
    ['Sketch', (diag.sketchSize / 1024).toFixed(0) + ' KB'], ['LittleFS', (diag.fsUsed / 1024).toFixed(0) + '/' + (diag.fsTotal / 1024).toFixed(0) + ' KB'],
    ['RSSI', diag.rssi + ' dBm'], ['IP', diag.ip],
    ['Suhu', num(diag.ambientTempC, 1) + ' °C'], ['Kecepatan', num(diag.soundSpeed, 5)],
    ['Spread', num(diag.spread, 2) + ' cm'], ['Echo', diag.echoUs + ' µs']
  ];
  const grid = $('diagGrid');
  grid.innerHTML = '';
  items.forEach(([label, value]) => {
    const el = document.createElement('div');
    el.className = 'diag-item';
    const s = document.createElement('span'); s.textContent = label;
    const v = document.createElement('strong'); v.textContent = value;
    el.appendChild(s); el.appendChild(v); grid.appendChild(el);
  });

  const samples = $('diagSamples');
  samples.innerHTML = '';
  if (!diag.lastSamples || !diag.lastSamples.length) {
    samples.textContent = 'Belum ada sampel.';
  } else {
    diag.lastSamples.forEach((v, i) => {
      const chip = document.createElement('span');
      chip.className = 'sample-chip';
      chip.textContent = '#' + (i + 1) + ' ' + num(v, 2);
      samples.appendChild(chip);
    });
  }

  const log = $('diagLog');
  log.innerHTML = '';
  (diag.events || []).slice().reverse().forEach(ev => {
    const row = document.createElement('div');
    row.className = 'log-row';
    const t = document.createElement('time');
    t.textContent = 'T+' + (ev.uptimeMs / 1000).toFixed(1) + 's';
    const level = document.createElement('b'); level.textContent = ev.level;
    const text = document.createElement('span'); text.textContent = ev.text;
    row.appendChild(t); row.appendChild(level); row.appendChild(text);
    log.appendChild(row);
  });
  if (!(diag.events || []).length) log.innerHTML = '<div class="empty-inline">Belum ada kejadian tercatat.</div>';
}

/* ------------------ Riwayat ------------------ */
function renderHistory(rows) {
  state.history = rows || [];
  const body = $('historyBody');
  const query = $('historySearch').value.trim().toLowerCase();
  const statusFilter = $('historyFilter').value;
  const shown = state.history.filter(r => {
    const pass = r.lolos === true || r.status === 'MEMENUHI SYARAT';
    const matchStatus = !statusFilter || (statusFilter === 'pass' ? pass : !pass);
    const matchQuery = !query || [r.nama, r.jalur, r.instansi, r.status].some(v => String(v || '').toLowerCase().indexOf(query) !== -1);
    return matchStatus && matchQuery;
  });

  body.innerHTML = '';
  if (!shown.length) {
    const tr = document.createElement('tr');
    const td = document.createElement('td');
    td.colSpan = 10; td.className = 'empty';
    td.textContent = state.history.length ? 'Tidak ada data yang cocok.' : 'Belum ada riwayat pengukuran.';
    tr.appendChild(td); body.appendChild(tr);
  }

  shown.forEach(r => {
    const tr = document.createElement('tr');
    const pass = r.lolos === true || r.status === 'MEMENUHI SYARAT';
    const cells = [
      String(r.no), r.nama, r.jenis === 'wanita' ? 'Perempuan' : 'Laki-laki',
      r.instansi, r.jalur, num(r.tinggi) + ' cm', num(r.minimum, 1) + ' cm', null, r.waktu, null
    ];
    cells.forEach((value, index) => {
      const td = document.createElement('td');
      if (index === 7) {
        const pill = document.createElement('span');
        pill.className = 'pill ' + (pass ? 'pass' : 'fail');
        pill.textContent = pass ? 'LULUS' : 'TIDAK LULUS';
        td.appendChild(pill);
      } else if (index === 9) {
        const button = document.createElement('button');
        button.type = 'button'; button.className = 'row-del'; button.title = 'Hapus data ini';
        button.dataset.no = r.no;
        button.innerHTML = '<svg><use href="#i-trash"/></svg>';
        button.addEventListener('click', () => deleteRow(r.no));
        td.appendChild(button);
      } else {
        td.textContent = value == null ? '' : value;
      }
      tr.appendChild(td);
    });
    body.appendChild(tr);
  });

  $('historyCount').textContent = state.history.length + ' data tersimpan';
  const next = state.history.reduce((max, r) => Math.max(max, Number(r.no) || 0), 0) + 1;
  $('nextNo').textContent = String(next);
}

async function refreshHistory() {
  const rows = await request('/api/history');
  if (Array.isArray(rows)) renderHistory(rows);
}

async function deleteRow(no) {
  if (!confirm('Hapus riwayat nomor ' + no + '?')) return;
  try {
    await post('/api/history/delete', { no: no });
    toast('Riwayat nomor ' + no + ' dihapus.', 'info');
    await refreshHistory();
  } catch (e) { toast(e.message, 'error'); }
}

function downloadCsv() {
  const a = document.createElement('a');
  a.href = '/api/history/export';
  a.download = 'riwayat-tinggi-badan.csv';
  document.body.appendChild(a); a.click(); a.remove();
  toast('Berkas riwayat diunduh.', 'info');
}

/* ------------------ Modal pengaturan ------------------ */
function openSettings() {
  $('settingsModal').hidden = false;
  loadSettings();
}

function closeSettings() { $('settingsModal').hidden = true; }

function renderSettingsTable() {
  const body = $('settingsBody');
  if (!body || !state.standards.length) return;
  body.innerHTML = '';
  state.standards.forEach((std, index) => {
    const tr = document.createElement('tr');
    tr.dataset.index = String(index);
    [['s-id', std.id, 'text'], ['s-label', std.label, 'text'], ['s-instansi', std.instansi, 'text'],
     ['s-pria', std.minPria, 'number'], ['s-wanita', std.minWanita, 'number']].forEach(([cls, value, type]) => {
      const td = document.createElement('td');
      const input = document.createElement('input');
      input.type = type;
      input.className = cls;
      input.value = type === 'number' ? (Number(value) ? Number(value).toFixed(1) : '') : (value || '');
      if (type === 'number') { input.min = '0'; input.max = '250'; input.step = '0.1'; input.placeholder = '0'; }
      td.appendChild(input); tr.appendChild(td);
    });
    body.appendChild(tr);
  });
}

async function loadSettings() {
  const data = await request('/api/settings');
  if (!data) return;
  state.settings = data;
  applyStandards(data.standards || state.standards);
  $('wifiMode').value = String(data.wifiMode || 0);
  $('autoMode').value = String(data.autoMode ? 1 : 0);
  $('filterMode').value = String(data.filterMode || 0);
  $('ambientTemp').value = data.ambientTempC || 25;
  $('soundSpeed').value = Number(data.soundSpeed || 0.0343).toFixed(5);
  $('mdnsEnabled').value = String(data.mdnsEnabled === false ? 0 : 1);
  $('wifiSsid').value = data.wifiSsid || '';
  $('wifiPass').value = '';
  $('apSsid').value = data.apSsid || 'SMART-HEIGHT-ESP8266';
  $('apPass').value = '';
}

async function saveSettings() {
  const data = {};
  document.querySelectorAll('#settingsBody tr').forEach(tr => {
    const i = tr.dataset.index;
    data['std_' + i + '_id'] = tr.querySelector('.s-id').value.trim();
    data['std_' + i + '_label'] = tr.querySelector('.s-label').value.trim();
    data['std_' + i + '_instansi'] = tr.querySelector('.s-instansi').value.trim();
    data['std_' + i + '_minPria'] = tr.querySelector('.s-pria').value || '0';
    data['std_' + i + '_minWanita'] = tr.querySelector('.s-wanita').value || '0';
  });
  data.wifiMode = $('wifiMode').value;
  data.autoMode = $('autoMode').value;
  data.filterMode = $('filterMode').value;
  data.ambientTempC = $('ambientTemp').value;
  data.mdnsEnabled = $('mdnsEnabled').value;
  data.wifiSsid = $('wifiSsid').value.trim();
  data.wifiPass = $('wifiPass').value;
  data.apSsid = $('apSsid').value.trim();
  data.apPass = $('apPass').value;

  try {
    const result = await post('/api/settings', data);
    toast(result && result.rebootRequired ? 'Tersimpan. Restart perangkat untuk menerapkan Wi-Fi.' : 'Pengaturan tersimpan di EEPROM.');
    closeSettings();
    await loadStandards();
    await refreshStatus();
  } catch (e) { toast(e.message, 'error'); }
}

/* ------------------ Aksi tombol ------------------ */
async function startMeasurement() {
  if (state.status && !state.status.calibrated) {
    toast('Kalibrasi sensor terlebih dahulu sebelum mengukur.', 'error');
    return;
  }
  try {
    await post('/api/measure/start', formPayload());
    toast('Pengukuran dimulai. Pastikan peserta berdiri tegak di bawah sensor.', 'info');
    await refreshStatus();
  } catch (e) { toast(e.message, 'error'); }
}

async function stopMeasurement() {
  try { await post('/api/measure/stop'); toast('Pengukuran dihentikan.', 'info'); await refreshStatus(); }
  catch (e) { toast(e.message, 'error'); }
}

async function calibrate() {
  try { await post('/api/calibrate'); toast('Kalibrasi dimulai. Pastikan area di bawah sensor kosong.', 'info'); await refreshStatus(); }
  catch (e) { toast(e.message, 'error'); }
}

async function resetAll() {
  if (!confirm('Reset data pengukuran dan hapus seluruh riwayat? (standar & kalibrasi tetap tersimpan)')) return;
  try { await post('/api/reset'); toast('Data direset.', 'info'); state.lastSeq = -1; showIdleResult(); await Promise.all([refreshStatus(), refreshHistory()]); }
  catch (e) { toast(e.message, 'error'); }
}

async function clearHistory() {
  if (!confirm('Hapus seluruh riwayat pengukuran?')) return;
  try { await post('/api/reset'); toast('Riwayat dihapus.', 'info'); await refreshHistory(); }
  catch (e) { toast(e.message, 'error'); }
}

/* ------------------ Mode otomatis & antrean ------------------ */
async function toggleAuto() {
  const current = !!(state.status && state.status.autoMode);
  try {
    await post('/api/settings', { autoMode: current ? '0' : '1' });
    toast(current ? 'Mode otomatis dimatikan.' : 'Mode otomatis aktif. Tambahkan peserta ke antrean.', 'info');
    await refreshStatus();
  } catch (e) { toast(e.message, 'error'); }
}

async function addToQueue() {
  try {
    const r = await post('/api/queue/add', formPayload());
    toast('Peserta ditambahkan. Antrean: ' + (r ? r.count : '?') + '.', 'ok');
    await Promise.all([refreshQueue(), refreshStatus()]);
  } catch (e) { toast(e.message, 'error'); }
}

async function removeQueueItem(index) {
  try {
    await post('/api/queue/remove', { index: index });
    toast('Peserta dihapus dari antrean.', 'info');
    await Promise.all([refreshQueue(), refreshStatus()]);
  } catch (e) { toast(e.message, 'error'); }
}

async function clearQueue() {
  if (!confirm('Kosongkan seluruh antrean peserta?')) return;
  try {
    await post('/api/queue/clear');
    toast('Antrean dikosongkan.', 'info');
    await Promise.all([refreshQueue(), refreshStatus()]);
  } catch (e) { toast(e.message, 'error'); }
}

async function backupJson() {
  const a = document.createElement('a');
  a.href = '/api/backup';
  a.download = 'smart-height-backup.json';
  document.body.appendChild(a); a.click(); a.remove();
  toast('Backup JSON diunduh.', 'info');
}

async function refreshQueue() {
  const list = await request('/api/queue');
  if (Array.isArray(list)) renderQueue(list);
}

async function refreshStats() {
  const data = await request('/api/stats');
  if (data) renderStats(data);
}

async function refreshDiagnostics() {
  const data = await request('/api/diagnostics');
  if (data) renderDiagnostics(data);
}

/* ------------------ Inisialisasi ------------------ */
async function refreshStatus() {
  applyStatus(await request('/api/status'));
}
async function loadStandards() { applyStandards(await request('/api/standards')); }

function bindEvents() {
  $('genderGroup').addEventListener('click', (event) => {
    const button = event.target.closest('.seg');
    if (!button) return;
    state.gender = button.dataset.value;
    document.querySelectorAll('#genderGroup .seg').forEach(b => b.classList.toggle('active', b === button));
    updateMinimum();
  });

  $('instansi').addEventListener('change', () => { fillJalur(); updateMinimum(); });
  $('jalur').addEventListener('change', updateMinimum);
  $('kategori').addEventListener('change', updateMinimum);

  $('btnStart').addEventListener('click', startMeasurement);
  $('btnStop').addEventListener('click', stopMeasurement);
  $('btnCalibrate').addEventListener('click', calibrate);
  $('btnReset').addEventListener('click', resetAll);
  $('btnPrint').addEventListener('click', () => window.print());
  $('btnSave').addEventListener('click', downloadCsv);
  $('btnExport').addEventListener('click', downloadCsv);
  $('btnClearHistory').addEventListener('click', clearHistory);
  $('historySearch').addEventListener('input', () => renderHistory(state.history));
  $('historyFilter').addEventListener('change', () => renderHistory(state.history));

  $('btnAutoToggle').addEventListener('click', toggleAuto);
  $('btnQueueAdd').addEventListener('click', addToQueue);
  $('btnQueueClear').addEventListener('click', clearQueue);
  $('btnBackup').addEventListener('click', backupJson);
  $('btnRefreshDiag').addEventListener('click', refreshDiagnostics);
  $('ambientTemp').addEventListener('input', () => {
    const t = Number($('ambientTemp').value);
    $('soundSpeed').value = (0.03313 + 0.0000606 * t).toFixed(5);
  });

  $('btnSettings').addEventListener('click', openSettings);
  $('btnCloseSettings').addEventListener('click', closeSettings);
  document.querySelector('.modal-backdrop').addEventListener('click', closeSettings);
  document.addEventListener('keydown', (e) => { if (e.key === 'Escape') closeSettings(); });

  document.querySelectorAll('.tab').forEach(tab => tab.addEventListener('click', () => {
    document.querySelectorAll('.tab').forEach(t => t.classList.toggle('active', t === tab));
    document.querySelectorAll('.tab-pane').forEach(p => p.classList.toggle('active', p.id === 'tab-' + tab.dataset.tab));
    if (tab.dataset.tab === 'diagnostics') refreshDiagnostics();
    if (tab.dataset.tab === 'system' && $('ambientTemp')) {
      $('soundSpeed').value = (0.03313 + 0.0000606 * Number($('ambientTemp').value)).toFixed(5);
    }
  }));

  $('btnSaveSettings').addEventListener('click', saveSettings);
  const buzzerTest = async () => {
    try { await post('/api/buzzer/test'); toast('Tes buzzer dijalankan.', 'info'); }
    catch (e) { toast(e.message, 'error'); }
  };
  $('btnBuzzerTest').addEventListener('click', buzzerTest);
  $('btnBuzzerTest2').addEventListener('click', buzzerTest);
}

function tickClock() {
  $('clock').textContent = new Date().toLocaleTimeString('id-ID', { hour12: false });
}

async function boot() {
  bindEvents();
  tickClock();
  setInterval(tickClock, 1000);

  await Promise.all([loadStandards(), refreshStatus(), refreshHistory(), refreshQueue(), refreshStats()]);
  setInterval(() => { state.pollCount++; refreshStatus(); }, 900);
  setInterval(refreshHistory, 6000);
}

document.addEventListener('DOMContentLoaded', boot);
)JSASSET";
// === END EMBEDDED WEB ASSETS ===

/* =====================================================================
 * 5. UTILITAS
 * ===================================================================== */
String jsonEscape(const String& in) {
  String out;
  out.reserve(in.length() + 12);
  for (unsigned int i = 0; i < in.length(); i++) {
    char c = in[i];
    switch (c) {
      case '"':  out += "\\\""; break;
      case '\\': out += "\\\\"; break;
      case '\n': out += "\\n";  break;
      case '\t': out += "\\t";  break;
      case '\r': break;
      default:
        if ((unsigned char)c < 32) out += ' ';
        else out += c;
    }
  }
  return out;
}

String sanitize(String s, uint8_t maxLen) {
  String out;
  out.reserve(maxLen);
  for (unsigned int i = 0; i < s.length() && out.length() < maxLen; i++) {
    char c = s[i];
    if (c == ';' || c == '\n' || c == '\r' || c == '"' ||
        c == '<' || c == '>' || c == '\\') c = ' ';
    out += c;
  }
  out.trim();
  return out;
}

String uptimeText() {
  unsigned long t = millis() / 1000UL;
  char buf[16];
  snprintf(buf, sizeof(buf), "%02lu:%02lu:%02lu",
           t / 3600UL, (t % 3600UL) / 60UL, t % 60UL);
  return String(buf);
}

void addLog(const String& level, const String& text) {
  LogItem item;
  item.uptimeMs = millis();
  strncpy(item.level, sanitize(level, 8).c_str(), sizeof(item.level) - 1);
  item.level[sizeof(item.level) - 1] = 0;
  strncpy(item.text, sanitize(text, 64).c_str(), sizeof(item.text) - 1);
  item.text[sizeof(item.text) - 1] = 0;
  eventLog[logHead] = item;
  logHead = (logHead + 1) % LOG_MAX;
  if (logCount < LOG_MAX) logCount++;
  Serial.printf("[%s] %s\n", item.level, item.text);
}

// Kecepatan suara udara kering: c = 331,3 + 0,606·T (m/s)
float soundSpeedFromTemp(float celsius) {
  if (celsius < -20 || celsius > 80) celsius = 25;
  return 0.03313f + 0.0000606f * celsius;   // cm/mikrodetik
}

String currentMode() {
  if (cfg.wifiMode == 1 && WiFi.status() == WL_CONNECTED && !apFallback) return "STA";
  return "AP";
}

String currentIP() {
  IPAddress ip = (currentMode() == "STA") ? WiFi.localIP() : WiFi.softAPIP();
  return ip.toString();
}

String currentSsid() {
  if (currentMode() == "STA") return WiFi.SSID();
  return String(cfg.apSsid);
}

void setActivity(const String& message, const String& kind = "info") {
  activity = message;
  activityKind = kind;
  activitySeq++;
}

void sendJson(int code, const String& payload) {
  server.sendHeader("Access-Control-Allow-Origin", "*");
  server.sendHeader("Cache-Control", "no-store");
  server.send(code, "application/json", payload);
}

void sendError(const String& message) {
  sendJson(200, "{\"ok\":false,\"error\":\"" + jsonEscape(message) + "\"}");
}

void sendOk(const String& extra = "") {
  String payload = "{\"ok\":true";
  if (extra.length()) { payload += ","; payload += extra; }
  payload += "}";
  sendJson(200, payload);
}

/* =====================================================================
 * 6. PENGATURAN (EEPROM)
 * ===================================================================== */
void setStd(int i, const char* id, const char* label, const char* inst,
            float pria, float wanita) {
  strncpy(cfg.stds[i].id, id, sizeof(cfg.stds[i].id) - 1);
  cfg.stds[i].id[sizeof(cfg.stds[i].id) - 1] = 0;
  strncpy(cfg.stds[i].label, label, sizeof(cfg.stds[i].label) - 1);
  cfg.stds[i].label[sizeof(cfg.stds[i].label) - 1] = 0;
  strncpy(cfg.stds[i].instansi, inst, sizeof(cfg.stds[i].instansi) - 1);
  cfg.stds[i].instansi[sizeof(cfg.stds[i].instansi) - 1] = 0;
  cfg.stds[i].minPria = pria;
  cfg.stds[i].minWanita = wanita;
}

void initDefaults() {
  memset(&cfg, 0, sizeof(cfg));
  cfg.magic = CFG_MAGIC;
  cfg.version = CFG_VERSION;
  cfg.calibrated = false;
  cfg.stdCount = 10;
  cfg.soundSpeed = 0.0343f;
  cfg.referenceCm = 0;
  cfg.wifiMode = 0;
  strcpy(cfg.apSsid, "SMART-HEIGHT-ESP8266");
  strcpy(cfg.apPass, "");
  strcpy(cfg.wifiSsid, "");
  strcpy(cfg.wifiPass, "");
  cfg.autoMode = false;
  cfg.ambientTempC = 25.0f;
  cfg.soundSpeed = soundSpeedFromTemp(25.0f);
  cfg.filterMode = 0;
  cfg.mdnsEnabled = true;

  /* Data awal TA 2026. Nilai 0 = belum tersedia -> wajib manual.
     TIDAK mengarang persyaratan untuk jalur/gender yang tidak diberikan. */
  setStd(0,  "tni-akademi",           "TNI Akademi (Taruna/Taruni)",  "TNI",    163, 0);
  setStd(1,  "tni-bintara",           "TNI AD Bintara",               "TNI",    163, 0);
  setStd(2,  "tni-tamtama",           "TNI AD Tamtama",               "TNI",    158, 0);
  setStd(3,  "polri-akpol",           "Polri Akpol",                  "Polri",  0,   0);
  setStd(4,  "polri-bintara-ptu",     "Polri Bintara PTU (Umum)",     "Polri",  165, 160);
  setStd(5,  "polri-bintara-bakomsus","Polri Bintara Bakomsus (Umum)", "Polri", 163, 160);
  setStd(6,  "polri-bintara-musik",   "Polri Bintara Musik (Umum)",   "Polri",  160, 158);
  setStd(7,  "polri-sipss",           "Polri SIPSS",                  "Polri",  162, 157);
  setStd(8,  "polri-tamtama",         "Polri Tamtama",                "Polri",  165, 0);
  setStd(9,  "manual",                "Pengaturan Manual",            "Manual", 0,   0);
}

void loadSettings() {
  EEPROM.get(0, cfg);
  if (cfg.magic != CFG_MAGIC) {
    initDefaults();
    saveSettings();
    Serial.println(F("EEPROM: konfigurasi awal dibuat."));
  } else if (cfg.version < CFG_VERSION) {
    // Migrasi v1 -> v2 tanpa menghapus kalibrasi, standar, dan Wi-Fi
    if (cfg.soundSpeed < 0.0300f || cfg.soundSpeed > 0.0400f) cfg.soundSpeed = 0.0343f;
    cfg.ambientTempC = 25.0f;
    cfg.autoMode = false;
    cfg.filterMode = 0;
    cfg.mdnsEnabled = true;
    cfg.version = CFG_VERSION;
    saveSettings();
    Serial.println(F("EEPROM: dimigrasi ke format v2."));
  } else {
    Serial.println(F("EEPROM: konfigurasi dimuat."));
  }
}

void saveSettings() {
  EEPROM.put(0, cfg);
  EEPROM.commit();
}

int findStandard(const String& id) {
  for (int i = 0; i < MAX_STANDARDS; i++) {
    if (cfg.stds[i].label[0] && String(cfg.stds[i].id) == id) return i;
  }
  return -1;
}

String standardsJson() {
  String out = "[";
  for (int i = 0; i < MAX_STANDARDS; i++) {
    if (!cfg.stds[i].label[0]) continue;
    if (out.length() > 1) out += ",";
    out += "{\"id\":\"" + jsonEscape(cfg.stds[i].id) + "\",";
    out += "\"label\":\"" + jsonEscape(cfg.stds[i].label) + "\",";
    out += "\"instansi\":\"" + jsonEscape(cfg.stds[i].instansi) + "\",";
    out += "\"minPria\":" + String(cfg.stds[i].minPria, 1) + ",";
    out += "\"minWanita\":" + String(cfg.stds[i].minWanita, 1) + "}";
  }
  out += "]";
  return out;
}

/* =====================================================================
 * 7. LCD
 * ===================================================================== */
void lcdLine(uint8_t row, const String& text) {
  if (!lcdReady) return;
  char buf[17];
  for (uint8_t i = 0; i < 16; i++) buf[i] = (i < (uint8_t)text.length()) ? text[i] : ' ';
  buf[16] = 0;
  lcd.setCursor(0, row);
  lcd.print(buf);
}

void setLcdMode(LcdMode mode) {
  lcdMode = mode;
  lcdPage = 0;
  lcdPageMs = millis();
  lcdModeMs = millis();
  lcdForce = true;
}

void lcdIdle() {
  setLcdMode(LCD_IDLE);
}

void lcdMeasuring() {
  setLcdMode(LCD_MEASURE);
}

void lcdError(const String& a, const String& b) {
  lcdR1 = a;
  lcdR2 = b;
  setLcdMode(LCD_ERROR);
}

void lcdResult(float height, bool lolos, float selisih) {
  char buf[17];
  snprintf(buf, sizeof(buf), "Tinggi: %.0f cm", height);
  lcdR1 = String(buf);
  lcdR2 = lolos ? "MEMENUHI SYARAT" : "TIDAK LULUS";
  if (lolos) {
    lcdX1 = "SELAMAT!";
    lcdX2 = "MEMENUHI SYARAT";
  } else {
    snprintf(buf, sizeof(buf), "KURANG: %.1f CM", selisih);
    lcdX1 = String(buf);
    lcdX2 = "CEK PENGUMUMAN";
  }
  setLcdMode(LCD_RESULT);
}

void lcdTick() {
  if (!lcdReady) return;
  bool force = lcdForce;

  if (lcdMode == LCD_RESULT && millis() - lcdPageMs > 3000) {
    lcdPage = 1 - lcdPage;
    lcdPageMs = millis();
    force = true;
  }
  if (lcdMode == LCD_CALIB || lcdMode == LCD_ERROR) {
    if (millis() - lcdModeMs > 5000) {
      setLcdMode(LCD_IDLE);
      force = true;
    }
  }
  if (!force) return;
  lcdForce = false;

  switch (lcdMode) {
    case LCD_IDLE:
      if (!cfg.calibrated) {
        lcdLine(0, "KALIBRASI DULU");
        lcdLine(1, "TEKAN TOMBOL D3");
      } else if (cfg.autoMode) {
        lcdLine(0, "AUTO MODE AKTIF");
        lcdLine(1, "SIAP PESERTA");
      } else {
        lcdLine(0, "SMART HEIGHT SYS");
        lcdLine(1, "SIAP MENGUKUR");
      }
      break;
    case LCD_MEASURE:
      lcdLine(0, "Mengukur Tinggi");
      lcdLine(1, "Tunggu Sebentar");
      break;
    case LCD_RESULT:
      if (lcdPage == 0) { lcdLine(0, lcdR1); lcdLine(1, lcdR2); }
      else              { lcdLine(0, lcdX1); lcdLine(1, lcdX2); }
      break;
    case LCD_CALIB:
      lcdLine(0, lcdR1);
      lcdLine(1, lcdR2);
      break;
    case LCD_ERROR:
      lcdLine(0, lcdR1);
      lcdLine(1, lcdR2);
      break;
  }
}

/* =====================================================================
 * 8. BUZZER (satu bunyi per hasil, tidak berulang)
 * ===================================================================== */
void writeBuzzer(bool on) {
  bool level = BUZZER_ACTIVE_HIGH ? on : !on;
  digitalWrite(PIN_BUZZER, level ? HIGH : LOW);
}

// Urutan bunyi: pasangan (ON, OFF). OFF terakhir diabaikan.
void playPattern(const uint16_t* on, const uint16_t* off, uint8_t steps) {
  if (buzzActive || steps == 0) return;   // cegah trigger ganda
  if (steps > 6) steps = 6;
  for (uint8_t i = 0; i < steps; i++) {
    buzzOn[i] = on[i];
    buzzOff[i] = off[i];
  }
  buzzSteps = steps;
  buzzIndex = 0;
  buzzInOn = true;
  buzzActive = true;
  buzzStepStart = millis();
  writeBuzzer(true);
}

void buzz(uint16_t durationMs) {
  uint16_t on[1] = { durationMs };
  uint16_t off[1] = { 0 };
  playPattern(on, off, 1);
}

void buzzPass() { buzz(250); }

void buzzFail() { buzz(2500); }

void buzzNotify() {
  uint16_t on[3]  = { 110, 110, 200 };
  uint16_t off[3] = { 100, 100, 0 };
  playPattern(on, off, 3);
}

void buzzConfirm() {
  uint16_t on[2]  = { 120, 120 };
  uint16_t off[2] = { 120, 0 };
  playPattern(on, off, 2);
}

void updateBuzzer() {
  if (!buzzActive) return;
  unsigned long current = buzzInOn ? buzzOn[buzzIndex] : buzzOff[buzzIndex];
  if (millis() - buzzStepStart < current) return;

  if (buzzInOn) {
    writeBuzzer(false);
    buzzInOn = false;
  } else {
    buzzIndex++;
    if (buzzIndex >= buzzSteps) {
      buzzActive = false;
      buzzSteps = 0;
      return;
    }
    writeBuzzer(true);
    buzzInOn = true;
  }
  buzzStepStart = millis();
}

/* =====================================================================
 * 9. SENSOR HC-SR04
 * ===================================================================== */
float readDistanceCm() {
  digitalWrite(PIN_TRIG, LOW);
  delayMicroseconds(3);
  digitalWrite(PIN_TRIG, HIGH);
  delayMicroseconds(10);
  digitalWrite(PIN_TRIG, LOW);

  unsigned long duration = pulseIn(PIN_ECHO, HIGH, ECHO_TIMEOUT_US);
  if (duration == 0) return -1;                       // tidak ada pantulan

  float cm = (float)duration * cfg.soundSpeed / 2.0f;
  if (cm < MIN_ECHO_CM || cm > MAX_ECHO_CM) return -2; // hasil di luar jangkauan
  return cm;
}

void sortSamples(uint8_t n) {
  for (uint8_t i = 0; i < n; i++) {
    for (uint8_t j = i + 1; j < n; j++) {
      if (samples[j] < samples[i]) {
        float t = samples[i]; samples[i] = samples[j]; samples[j] = t;
      }
    }
  }
}

float medianSample(uint8_t n) {
  sortSamples(n);
  if (n % 2) return samples[n / 2];
  return (samples[n / 2 - 1] + samples[n / 2]) / 2.0f;
}

float spreadSample(uint8_t n) {
  return samples[n - 1] - samples[0];
}

// Median atau rata-rata 3 nilai tengah (lebih tahan outlier)
float applyFilter(uint8_t n) {
  if (n == 0) return 0;
  sortSamples(n);
  lastSampleTotal = n;
  for (uint8_t i = 0; i < n && i < CAL_SAMPLE_COUNT; i++) lastSamples[i] = samples[i];
  lastSpread = spreadSample(n);
  if (cfg.filterMode == 1 && n >= 5) {
    uint8_t mid = n / 2;
    return (samples[mid - 1] + samples[mid] + samples[mid + 1]) / 3.0f;
  }
  if (n % 2) return samples[n / 2];
  return (samples[n / 2 - 1] + samples[n / 2]) / 2.0f;
}

/* =====================================================================
 * 10. RIWAYAT (LittleFS, persisten tanpa upload data terpisah)
 * ===================================================================== */
uint32_t countHistory() {
  File f = LittleFS.open(HISTORY_FILE, "r");
  if (!f) return 0;
  uint32_t n = 0;
  while (f.available()) {
    String line = f.readStringUntil('\n');
    line.trim();
    if (line.length()) n++;
  }
  f.close();
  return n;
}

void appendHistory(float tinggi, float minimum, bool lolos, float jarak) {
  File f = LittleFS.open(HISTORY_FILE, "a");
  if (!f) {
    Serial.println(F("LittleFS: gagal membuka file riwayat."));
    return;
  }
  historyCount++;
  String line = String(historyCount) + ";" + sanitize(curNama, 40) + ";" +
                sanitize(curJenis, 8) + ";" + sanitize(curInstansi, 16) + ";" +
                sanitize(curJalur, 48) + ";" + String(tinggi, 2) + ";" +
                String(minimum, 1) + ";" + (lolos ? "LULUS" : "TIDAK LULUS") + ";" +
                sanitize(curWaktu, 32) + ";" + String(jarak, 2);
  f.println(line);
  f.close();
}

bool deleteHistory(uint32_t target) {
  File src = LittleFS.open(HISTORY_FILE, "r");
  if (!src) return false;
  File dst = LittleFS.open(HISTORY_TMP, "w");
  if (!dst) { src.close(); return false; }

  bool found = false;
  while (src.available()) {
    String line = src.readStringUntil('\n');
    line.trim();
    if (!line.length()) continue;
    int semi = line.indexOf(';');
    String no = (semi < 0) ? line : line.substring(0, semi);
    if (no == String(target)) { found = true; continue; }
    dst.println(line);
  }
  src.close();
  dst.close();
  LittleFS.remove(HISTORY_FILE);
  LittleFS.rename(HISTORY_TMP, HISTORY_FILE);
  historyCount = countHistory();
  return found;
}

String historyJson() {
  String out = "[";
  File f = LittleFS.open(HISTORY_FILE, "r");
  if (f) {
    bool first = true;
    while (f.available()) {
      String line = f.readStringUntil('\n');
      line.trim();
      if (!line.length()) continue;

      String part[10];
      uint8_t idx = 0;
      unsigned int start = 0;
      for (unsigned int i = 0; i <= line.length() && idx < 10; i++) {
        if (i == line.length() || line[i] == ';') {
          part[idx++] = line.substring(start, i);
          start = i + 1;
        }
      }
      if (idx < 9) continue;

      bool lolos = part[7] == "LULUS";
      float tinggi = part[5].toFloat();
      float minimum = part[6].toFloat();
      if (!first) out += ",";
      first = false;
      out += "{\"no\":" + part[0] +
             ",\"nama\":\"" + jsonEscape(part[1]) + "\"" +
             ",\"jenis\":\"" + jsonEscape(part[2]) + "\"" +
             ",\"instansi\":\"" + jsonEscape(part[3]) + "\"" +
             ",\"jalur\":\"" + jsonEscape(part[4]) + "\"" +
             ",\"tinggi\":" + String(tinggi, 2) +
             ",\"minimum\":" + String(minimum, 1) +
             ",\"selisih\":" + String(tinggi - minimum, 2) +
             ",\"lolos\":" + String(lolos ? "true" : "false") +
             ",\"status\":\"" + (lolos ? "MEMENUHI SYARAT" : "BELUM MEMENUHI SYARAT") + "\"" +
             ",\"waktu\":\"" + jsonEscape(part[8]) + "\"}";
    }
    f.close();
  }
  out += "]";
  return out;
}

/* =====================================================================
 * 11. PEMROSESAN PENGUKURAN & KALIBRASI (state machine, non-blocking)
 * ===================================================================== */
void finishMeasurement(float height, float jarakKepala) {
  measuring = false;
  bool lolos = height >= curMinimum;
  float selisih = lolos ? (height - curMinimum) : (curMinimum - height);
  if (curWaktu.length() == 0) curWaktu = "BOOT " + uptimeText();

  resultSeq++;
  lastResultJson =
    "{\"seq\":" + String(resultSeq) +
    ",\"nama\":\"" + jsonEscape(curNama) + "\"" +
    ",\"jenis\":\"" + curJenis + "\"" +
    ",\"instansi\":\"" + jsonEscape(curInstansi) + "\"" +
    ",\"jalur\":\"" + jsonEscape(curJalur) + "\"" +
    ",\"tinggi\":" + String(height, 2) +
    ",\"minimum\":" + String(curMinimum, 1) +
    ",\"selisih\":" + String(selisih, 2) +
    ",\"lolos\":" + String(lolos ? "true" : "false") +
    ",\"jarakKepala\":" + String(jarakKepala, 2) +
    ",\"reference\":" + String(curReference, 2) +
    ",\"waktu\":\"" + jsonEscape(curWaktu) + "\"}";

  sensStatus("Siap");
  setActivity(lolos ? "Pengukuran selesai: memenuhi syarat." : "Pengukuran selesai: belum memenuhi syarat.", "info");
  if (lolos) buzzPass(); else buzzFail();   // satu kali per hasil
  addLog(lolos ? "PASS" : "FAIL", curNama + " " + String(height, 1) + " cm (min " + String(curMinimum, 1) + " cm)");
  if (cfg.autoMode) { autoPhase = 2; autoPhaseMs = millis(); }
  lcdResult(height, lolos, selisih);
  appendHistory(height, curMinimum, lolos, jarakKepala);
  progress = 100;
}

void sensStatus(const String& s) { sensorStatus = s; }

void measError(const String& message) {
  measuring = false;
  calibrating = false;
  progress = 0;
  sensStatus("Error");
  setActivity(message, "error");
  lcdError(message.substring(0, 16), "CEK POSISI");
  Serial.println("ERROR: " + message);
}

void finishMeasurementPhase() {
  if (sampleCount < 3) {
    measError("Sensor tidak mendapat pantulan. Cek posisi peserta.");
    return;
  }
  float median = applyFilter(sampleCount);
  float spread = lastSpread;
  lastEchoUs = (unsigned long)(median * 2.0f / cfg.soundSpeed);
  if (spread > MAX_SPREAD_CM) {
    measError("Pembacaan tidak stabil. Peserta harus diam dan tegak.");
    return;
  }
  float height = curReference - median;
  if (height < MIN_PERSON_CM) {
    measError("Peserta belum berada tepat di bawah sensor.");
    return;
  }
  if (height > MAX_PERSON_CM) {
    measError("Hasil tidak wajar. Ulangi kalibrasi sensor.");
    return;
  }
  finishMeasurement(height, median);
}

void runMeasurement() {
  if (!measuring) return;
  unsigned long now = millis();

  if (lastSampleMs == 0 || now - lastSampleMs >= SAMPLE_INTERVAL_MS) {
    lastSampleMs = now;
    float d = readDistanceCm();
    if (d > 0 && sampleCount < SAMPLE_COUNT) {
      samples[sampleCount++] = d;
      liveDistance = d;
    } else {
      errorCount++;
    }
    progress = 100.0f * sampleCount / SAMPLE_COUNT;
  }
  if (sampleCount >= SAMPLE_COUNT || now - phaseStartMs > MEASURE_TIMEOUT_MS) {
    finishMeasurementPhase();
  }
}

void finishCalibrationPhase() {
  calibrating = false;
  progress = 0;
  if (sampleCount < 3) {
    measError("Kalibrasi gagal: sensor tidak mendapat pantulan lantai.");
    return;
  }
  float median = applyFilter(sampleCount);
  lastEchoUs = (unsigned long)(median * 2.0f / cfg.soundSpeed);
  if (lastSpread > CAL_SPREAD_CM) {
    measError("Kalibrasi gagal: pembacaan lantai tidak stabil.");
    return;
  }
  if (median < MIN_ECHO_CM || median > MAX_ECHO_CM) {
    measError("Kalibrasi gagal: jarak di luar jangkauan sensor.");
    return;
  }
  cfg.referenceCm = median;
  cfg.calibrated = true;
  saveSettings();
  sensStatus("Siap");
  setActivity("Kalibrasi berhasil. Jarak referensi " + String(median, 1) + " cm.", "info");
  char buf[17];
  snprintf(buf, sizeof(buf), "REF: %.1f CM", median);
  lcdR1 = "KALIBRASI OK";
  lcdR2 = String(buf);
  setLcdMode(LCD_CALIB);
}

void runCalibration() {
  if (!calibrating) return;
  unsigned long now = millis();
  if (lastSampleMs == 0 || now - lastSampleMs >= SAMPLE_INTERVAL_MS) {
    lastSampleMs = now;
    float d = readDistanceCm();
    if (d > 0 && sampleCount < CAL_SAMPLE_COUNT) {
      samples[sampleCount++] = d;
      liveDistance = d;
    } else {
      errorCount++;
    }
    progress = 100.0f * sampleCount / CAL_SAMPLE_COUNT;
  }
  if (sampleCount >= CAL_SAMPLE_COUNT || now - phaseStartMs > MEASURE_TIMEOUT_MS) {
    finishCalibrationPhase();
  }
}

void beginMeasurement() {
  if (measuring || calibrating) return;
  if (!cfg.calibrated) {
    measError("Kalibrasi sensor terlebih dahulu sebelum mengukur.");
    return;
  }
  curReference = cfg.referenceCm;
  measuring = true;
  sampleCount = 0;
  errorCount = 0;
  lastSampleMs = 0;
  phaseStartMs = millis();
  progress = 0;
  sensStatus("Mengukur");
  setActivity("Mengukur tinggi badan. Pastikan peserta diam di bawah sensor.", "info");
  lcdMeasuring();
}

void beginCalibration() {
  if (measuring || calibrating) return;
  calibrating = true;
  sampleCount = 0;
  errorCount = 0;
  lastSampleMs = 0;
  phaseStartMs = millis();
  progress = 0;
  sensStatus("Kalibrasi");
  setActivity("Kalibrasi sensor: mengukur jarak ke lantai.", "info");
  lcdR1 = "Kalibrasi Sensor";
  lcdR2 = "Jangan Berdiri!";
  setLcdMode(LCD_CALIB);
}

void stopMeasurement() {
  if (!measuring && !calibrating) return;
  measuring = false;
  calibrating = false;
  progress = 0;
  sensStatus("Siap");
  setActivity("Pengukuran dihentikan oleh pengguna.", "info");
  addLog("STOP", "Pengukuran dihentikan pengguna");
  lcdIdle();
}

/* ---------------------------------------------------------------------
 * 11b. ANTREAN PESERTA & MODE OTOMATIS
 * ------------------------------------------------------------------- */
bool resolveStandard(const String& jenis, const String& jalurId,
                     const String& kategori, float manual,
                     String& label, float& minimum) {
  int idx = findStandard(jalurId);
  float stdMin = 0;
  label = "Pengaturan Manual";
  if (idx >= 0) {
    stdMin = (jenis == "wanita") ? cfg.stds[idx].minWanita : cfg.stds[idx].minPria;
    label = String(cfg.stds[idx].label);
  }
  if (manual < 50 || manual > 250) manual = 0;
  if (kategori != "umum" && manual > 0) {
    minimum = manual;
    label += " · kategori " + kategori;
  } else if (stdMin > 0) {
    minimum = stdMin;
  } else {
    minimum = manual;
    if (manual > 0) label += " · manual";
  }
  return minimum >= 50 && minimum <= 250;
}

void queueClear() {
  queueCount = 0;
  queueHead = 0;
}

bool queueAddFromArgs() {
  if (queueCount >= QUEUE_MAX) return false;
  QueueItem it;
  memset(&it, 0, sizeof(it));

  String nama = sanitize(server.arg("nama"), 39);
  if (!nama.length()) nama = "PESERTA";
  strncpy(it.nama, nama.c_str(), sizeof(it.nama) - 1);
  strncpy(it.jenis, (server.arg("jenis") == "wanita" ? "wanita" : "pria"), sizeof(it.jenis) - 1);
  strncpy(it.instansi, sanitize(server.arg("instansi"), 15).c_str(), sizeof(it.instansi) - 1);
  strncpy(it.jalurId, sanitize(server.arg("jalur"), 27).c_str(), sizeof(it.jalurId) - 1);
  strncpy(it.kategori, sanitize(server.arg("kategori"), 11).c_str(), sizeof(it.kategori) - 1);
  it.minimumManual = server.arg("minimumManual").toFloat();
  strncpy(it.waktu, sanitize(server.arg("waktu"), 31).c_str(), sizeof(it.waktu) - 1);

  queue[(queueHead + queueCount) % QUEUE_MAX] = it;
  queueCount++;
  addLog("QUEUE", "Tambah peserta: " + String(it.nama));
  return true;
}

void queueApplyNext() {
  if (!queueCount) return;
  QueueItem it = queue[queueHead];
  queueHead = (queueHead + 1) % QUEUE_MAX;
  queueCount--;

  curNama = String(it.nama);
  curJenis = String(it.jenis);
  curInstansi = String(it.instansi);
  curKategori = String(it.kategori);
  curWaktu = String(it.waktu);
  String label;
  float minimum = 0;
  if (resolveStandard(curJenis, String(it.jalurId), curKategori, it.minimumManual, label, minimum)) {
    curJalur = label;
    curMinimum = minimum;
  } else {
    curJalur = "Pengaturan Manual";
    curMinimum = 0;
  }
}

String queueJson() {
  String out = "[";
  for (uint8_t i = 0; i < queueCount; i++) {
    QueueItem& it = queue[(queueHead + i) % QUEUE_MAX];
    String label;
    float minimum = 0;
    resolveStandard(String(it.jenis), String(it.jalurId), String(it.kategori), it.minimumManual, label, minimum);
    if (out.length() > 1) out += ",";
    out += "{\"index\":" + String(i) +
           ",\"nama\":\"" + jsonEscape(it.nama) + "\"" +
           ",\"jenis\":\"" + jsonEscape(it.jenis) + "\"" +
           ",\"instansi\":\"" + jsonEscape(it.instansi) + "\"" +
           ",\"jalur\":\"" + jsonEscape(label) + "\"" +
           ",\"minimum\":" + String(minimum, 1) + "}";
  }
  out += "]";
  return out;
}

void runAutoMode() {
  if (!cfg.autoMode || measuring || calibrating || !cfg.calibrated) return;
  unsigned long now = millis();

  if (lastAutoSampleMs == 0 || now - lastAutoSampleMs >= AUTO_SAMPLE_MS) {
    lastAutoSampleMs = now;
    float d = readDistanceCm();
    if (d > 0) {
      liveDistance = d;
      lastEchoUs = (unsigned long)(d * 2.0f / cfg.soundSpeed);
      float h = cfg.referenceCm - d;
      bool present = (h >= MIN_PERSON_CM && h <= MAX_PERSON_CM);
      if (present != autoPerson) {
        autoPerson = present;
        addLog("AUTO", present ? "Peserta terdeteksi" : "Area kembali kosong");
      }
    }
  }

  if (autoPhase == 0) {                       // menunggu kehadiran
    if (autoPerson) { autoPhase = 1; autoPhaseMs = now; }
  } else if (autoPhase == 1) {                // konfirmasi stabil
    if (!autoPerson) {
      autoPhase = 0;
    } else if (now - autoPhaseMs >= AUTO_STABLE_MS) {
      autoPhase = 2;                          // cooldown, cegah trigger berulang
      autoPhaseMs = now;
      if (!queueCount) {
        setActivity("Antrean kosong. Tambahkan peserta terlebih dahulu.", "error");
        addLog("AUTO", "Antrean kosong - pengukuran dilewati");
        buzzNotify();
      } else {
        queueApplyNext();
        if (curMinimum < 50 || curMinimum > 250) {
          setActivity("Minimum " + curNama + " belum tersedia. Isi manual.", "error");
          addLog("AUTO", "Minimum tidak valid untuk " + curNama);
          buzzNotify();
        } else {
          addLog("AUTO", "Auto-start: " + curNama);
          beginMeasurement();
        }
      }
    }
  } else if (autoPhase == 2) {                // jeda setelah hasil/error
    if (!autoPerson && now - autoPhaseMs >= AUTO_COOLDOWN_MS) autoPhase = 0;
  }
}

/* =====================================================================
 * 12. JSON STATUS
 * ===================================================================== */
String buildStatusJson() {
  String s;
  s.reserve(1900);

  String sensorState = "siap";
  if (sensorStatus.indexOf("Error") >= 0 || sensorStatus.indexOf("error") >= 0) sensorState = "error";
  else if (measuring || calibrating) sensorState = "mengukur";

  float liveHeight = 0;
  if (liveDistance > 0 && cfg.calibrated) {
    liveHeight = cfg.referenceCm - liveDistance;
    if (liveHeight < 0) liveHeight = 0;
  }

  s += "{\"device\":\"ESP8266 NodeMCU\",\"firmware\":\"" FIRMWARE_VERSION "\",";
  s += "\"uptimeMs\":" + String(millis()) + ",\"uptimeText\":\"" + uptimeText() + "\",";
  s += "\"ip\":\"" + currentIP() + "\",";
  s += "\"calibrated\":" + String(cfg.calibrated ? "true" : "false") + ",";
  s += "\"referenceCm\":" + String(cfg.referenceCm, 2) + ",";
  s += "\"soundSpeed\":" + String(cfg.soundSpeed, 4) + ",";
  s += "\"measuring\":" + String(measuring ? "true" : "false") + ",";
  s += "\"calibrating\":" + String(calibrating ? "true" : "false") + ",";
  s += "\"buzzerActive\":" + String(buzzActive ? "true" : "false") + ",";
  s += "\"sampleCount\":" + String(sampleCount) + ",\"sampleTotal\":" + String(SAMPLE_COUNT) + ",";
  s += "\"progress\":" + String(progress, 1) + ",";
  s += "\"liveDistance\":" + String(liveDistance, 2) + ",\"liveHeight\":" + String(liveHeight, 2) + ",";
  s += "\"sensorStatus\":\"" + jsonEscape(sensorStatus) + "\",";
  s += "\"activity\":\"" + jsonEscape(activity) + "\",\"activityKind\":\"" + activityKind + "\",\"activitySeq\":" + String(activitySeq) + ",";
  s += "\"lastResult\":" + lastResultJson + ",";
  s += "\"historyCount\":" + String(historyCount) + ",";
  s += "\"autoMode\":" + String(cfg.autoMode ? "true" : "false") +
       ",\"queueCount\":" + String(queueCount) +
       ",\"autoPerson\":" + String(autoPerson ? "true" : "false") +
       ",\"autoPhase\":" + String(autoPhase) + ",";
  s += "\"ambientTempC\":" + String(cfg.ambientTempC, 1) +
       ",\"filterMode\":" + String(cfg.filterMode) +
       ",\"mdnsEnabled\":" + String(cfg.mdnsEnabled ? "true" : "false") + ",";
  s += "\"components\":{\"esp8266\":\"online\",\"sensor\":\"" + sensorState +
       "\",\"lcd\":\"" + (lcdReady ? "online" : "error") +
       "\",\"buzzer\":\"" + (buzzActive ? "active" : "ready") + "\"},";
  s += "\"wifi\":{\"mode\":\"" + currentMode() +
       "\",\"ssid\":\"" + jsonEscape(currentSsid()) +
       "\",\"ip\":\"" + currentIP() +
       "\",\"connected\":" + String((WiFi.status() == WL_CONNECTED || currentMode() == "AP") ? "true" : "false") +
       ",\"rssi\":" + String((currentMode() == "STA") ? WiFi.RSSI() : 0) + "}}";
  return s;
}

/* =====================================================================
 * 13. ENDPOINT WEB
 * ===================================================================== */
void handleRoot()         { server.send_P(200, "text/html", PAGE_HTML); }
void handleCss()          { server.send_P(200, "text/css", PAGE_CSS); }
void handleJs()           { server.send_P(200, "application/javascript", PAGE_JS); }
void handleStatus()       { sendJson(200, buildStatusJson()); }
void handleStandards()    { sendJson(200, standardsJson()); }
void handleHistory()      { sendJson(200, historyJson()); }

void handleSettingsGet() {
  String out = "{\"standards\":" + standardsJson() +
               ",\"soundSpeed\":" + String(cfg.soundSpeed, 4) +
               ",\"wifiMode\":" + String(cfg.wifiMode) +
               ",\"wifiSsid\":\"" + jsonEscape(cfg.wifiSsid) + "\"" +
               ",\"wifiPass\":\"" + jsonEscape(cfg.wifiPass) + "\"" +
               ",\"apSsid\":\"" + jsonEscape(cfg.apSsid) + "\"" +
               ",\"apPass\":\"" + jsonEscape(cfg.apPass) + "\"" +
               ",\"autoMode\":" + String(cfg.autoMode ? "true" : "false") +
               ",\"ambientTempC\":" + String(cfg.ambientTempC, 1) +
               ",\"filterMode\":" + String(cfg.filterMode) +
               ",\"mdnsEnabled\":" + String(cfg.mdnsEnabled ? "true" : "false") + "}";
  sendJson(200, out);
}

void handleSettingsPost() {
  bool wifiChanged = false;
  for (int i = 0; i < MAX_STANDARDS; i++) {
    String prefix = "std_" + String(i) + "_";
    if (!server.hasArg(prefix + "id")) continue;
    strncpy(cfg.stds[i].id, sanitize(server.arg(prefix + "id"), 28).c_str(), sizeof(cfg.stds[i].id) - 1);
    cfg.stds[i].id[sizeof(cfg.stds[i].id) - 1] = 0;
    strncpy(cfg.stds[i].label, sanitize(server.arg(prefix + "label"), 48).c_str(), sizeof(cfg.stds[i].label) - 1);
    cfg.stds[i].label[sizeof(cfg.stds[i].label) - 1] = 0;
    strncpy(cfg.stds[i].instansi, sanitize(server.arg(prefix + "instansi"), 16).c_str(), sizeof(cfg.stds[i].instansi) - 1);
    cfg.stds[i].instansi[sizeof(cfg.stds[i].instansi) - 1] = 0;
    float p = server.arg(prefix + "minPria").toFloat();
    float w = server.arg(prefix + "minWanita").toFloat();
    cfg.stds[i].minPria = (p >= 0 && p <= 250) ? p : 0;
    cfg.stds[i].minWanita = (w >= 0 && w <= 250) ? w : 0;
  }
  if (server.hasArg("soundSpeed")) {
    float v = server.arg("soundSpeed").toFloat();
    if (v >= 0.0300f && v <= 0.0400f) cfg.soundSpeed = v;
  }
  if (server.hasArg("wifiMode")) {
    uint8_t m = (uint8_t)server.arg("wifiMode").toInt();
    if (m != cfg.wifiMode) wifiChanged = true;
    cfg.wifiMode = m ? 1 : 0;
  }
  if (server.hasArg("wifiSsid")) {
    String v = sanitize(server.arg("wifiSsid"), 31);
    if (v != String(cfg.wifiSsid)) wifiChanged = true;
    strncpy(cfg.wifiSsid, v.c_str(), sizeof(cfg.wifiSsid) - 1); cfg.wifiSsid[sizeof(cfg.wifiSsid) - 1] = 0;
  }
  if (server.hasArg("wifiPass")) {
    String v = server.arg("wifiPass");
    if (v == "-") {
      if (cfg.wifiPass[0]) wifiChanged = true;
      cfg.wifiPass[0] = 0;
    } else if (v.length() && v.length() < 64 && v != String(cfg.wifiPass)) {
      wifiChanged = true;
      strncpy(cfg.wifiPass, v.c_str(), sizeof(cfg.wifiPass) - 1);
      cfg.wifiPass[sizeof(cfg.wifiPass) - 1] = 0;
    }
  }
  if (server.hasArg("apSsid")) {
    String v = sanitize(server.arg("apSsid"), 31);
    if (v != String(cfg.apSsid)) wifiChanged = true;
    if (v.length()) { strncpy(cfg.apSsid, v.c_str(), sizeof(cfg.apSsid) - 1); cfg.apSsid[sizeof(cfg.apSsid) - 1] = 0; }
  }
  if (server.hasArg("apPass")) {
    String v = server.arg("apPass");
    if (v == "-") {
      if (cfg.apPass[0]) wifiChanged = true;
      cfg.apPass[0] = 0;
    } else if (v.length() && v != String(cfg.apPass)) {
      wifiChanged = true;
      strncpy(cfg.apPass, v.c_str(), sizeof(cfg.apPass) - 1);
      cfg.apPass[sizeof(cfg.apPass) - 1] = 0;
    }
  }

  bool autoBefore = cfg.autoMode;
  if (server.hasArg("autoMode")) {
    cfg.autoMode = (server.arg("autoMode") == "1" || server.arg("autoMode") == "true");
    if (cfg.autoMode != autoBefore) {
      addLog("CFG", cfg.autoMode ? "Mode otomatis diaktifkan" : "Mode otomatis dimatikan");
      autoPhase = 0;
      autoPerson = false;
      if (!cfg.autoMode) lcdIdle();
    }
  }
  if (server.hasArg("filterMode")) {
    uint8_t f = (uint8_t)server.arg("filterMode").toInt();
    cfg.filterMode = f ? 1 : 0;
  }
  if (server.hasArg("mdnsEnabled")) cfg.mdnsEnabled = (server.arg("mdnsEnabled") == "1");
  if (server.hasArg("ambientTempC")) {
    float t = server.arg("ambientTempC").toFloat();
    if (t >= -20 && t <= 80) {
      cfg.ambientTempC = t;
      cfg.soundSpeed = soundSpeedFromTemp(t);
    }
  }

  cfg.stdCount = 0;
  for (int i = 0; i < MAX_STANDARDS; i++) if (cfg.stds[i].label[0]) cfg.stdCount++;
  saveSettings();
  sendOk("\"rebootRequired\":" + String(wifiChanged ? "true" : "false"));
}

void handleMeasureStart() {
  if (measuring || calibrating) { sendError("Pengukuran atau kalibrasi sedang berjalan."); return; }
  if (!cfg.calibrated) { measError("Kalibrasi sensor terlebih dahulu sebelum mengukur."); sendError("Kalibrasi sensor terlebih dahulu."); return; }

  curNama = sanitize(server.arg("nama"), 40);
  if (!curNama.length()) curNama = "PESERTA";
  curJenis = (server.arg("jenis") == "wanita") ? "wanita" : "pria";
  curInstansi = sanitize(server.arg("instansi"), 16);
  if (!curInstansi.length()) curInstansi = "Manual";
  String jalurId = sanitize(server.arg("jalur"), 28);
  curKategori = sanitize(server.arg("kategori"), 12);
  if (!curKategori.length()) curKategori = "umum";
  curWaktu = sanitize(server.arg("waktu"), 32);

  // Kategori wilayah/jalur khusus memakai nilai manual bila diisi,
  // karena ketentuan resminya dapat berbeda dan tidak diasumsikan.
  if (!resolveStandard(curJenis, jalurId, curKategori,
                       server.arg("minimumManual").toFloat(), curJalur, curMinimum)) {
    measError("Batas minimum tidak valid. Isi manual 50–250 cm.");
    sendError("Batas minimum belum tersedia. Isi nilai manual pada form.");
    return;
  }

  beginMeasurement();
  sendOk();
}

void handleMeasureStop() { stopMeasurement(); sendOk(); }
void handleCalibrate() {
  if (measuring) { sendError("Selesaikan pengukuran terlebih dahulu."); return; }
  beginCalibration();
  sendOk();
}

void handleReset() {
  measuring = false;
  calibrating = false;
  progress = 0;
  buzzActive = false;
  writeBuzzer(false);
  lastResultJson = "null";
  resultSeq = 0;
  LittleFS.remove(HISTORY_FILE);
  historyCount = 0;
  sensStatus("Siap");
  setActivity("Data pengukuran dan riwayat direset.", "info");
  lcdIdle();
  sendOk();
}

void handleHistoryDelete() {
  uint32_t target = server.arg("no").toInt();
  if (target == 0 || !deleteHistory(target)) { sendError("Data riwayat tidak ditemukan."); return; }
  sendOk();
}

void handleBuzzerTest() {
  buzz(300);
  sendOk();
}

void handleHistoryExport() {
  server.sendHeader("Content-Disposition", "attachment; filename=\"riwayat-tinggi-badan.csv\"");
  server.sendHeader("Cache-Control", "no-store");
  server.setContentLength(CONTENT_LENGTH_UNKNOWN);
  server.send(200, "text/csv", "");
  File f = LittleFS.open(HISTORY_FILE, "r");
  if (f) {
    while (f.available()) {
      String line = f.readStringUntil('\n');
      server.sendContent(line + "\n");
    }
    f.close();
  }
  server.sendContent("");
}

void handleQueueGet()  { sendJson(200, queueJson()); }

void handleQueueAdd() {
  if (!queueAddFromArgs()) { sendError("Antrean penuh (maksimal " String(QUEUE_MAX) + " peserta)."); return; }
  sendOk("\"count\":" + String(queueCount));
}

void handleQueueClear() {
  queueClear();
  addLog("QUEUE", "Antrean dikosongkan");
  sendOk();
}

void handleQueueRemove() {
  int idx = server.arg("index").toInt();
  if (idx < 0 || idx >= queueCount) { sendError("Indeks antrean tidak valid."); return; }
  for (int i = idx; i < queueCount - 1; i++) {
    queue[(queueHead + i) % QUEUE_MAX] = queue[(queueHead + i + 1) % QUEUE_MAX];
  }
  queueCount--;
  addLog("QUEUE", "Peserta dihapus dari antrean #" + String(idx + 1));
  sendOk();
}

void handleStats() {
  uint32_t total = 0, pass = 0;
  double sum = 0;
  float minH = 1e9f, maxH = 0;
  String labels[10];
  float vals[10];
  bool pass10[10];
  uint8_t ring = 0, ringCount = 0;

  File f = LittleFS.open(HISTORY_FILE, "r");
  if (f) {
    while (f.available()) {
      String line = f.readStringUntil('\n');
      line.trim();
      if (!line.length()) continue;
      int s1 = line.indexOf(';');
      int s2 = line.indexOf(';', s1 + 1);
      int s3 = line.indexOf(';', s2 + 1);
      int s4 = line.indexOf(';', s3 + 1);
      int s5 = line.indexOf(';', s4 + 1);
      int s6 = line.indexOf(';', s5 + 1);
      int s7 = line.indexOf(';', s6 + 1);
      if (s1 < 0 || s5 < 0 || s6 < 0 || s7 < 0) continue;
      float h = line.substring(s5 + 1, s6).toFloat();
      bool lolos = line.substring(s7 + 1, line.indexOf(';', s7 + 1)) == "LULUS";
      total++;
      if (lolos) pass++;
      sum += h;
      if (h < minH) minH = h;
      if (h > maxH) maxH = h;
      labels[ring] = line.substring(s1 + 1, s2);
      vals[ring] = h;
      pass10[ring] = lolos;
      ring = (ring + 1) % 10;
      if (ringCount < 10) ringCount++;
    }
    f.close();
  }

  String out = "{\"total\":" + String(total) +
               ",\"pass\":" + String(pass) +
               ",\"fail\":" + String(total - pass) +
               ",\"passRate\":" + String(total ? (100.0 * pass / total) : 0, 1) +
               ",\"average\":" + String(total ? (sum / total) : 0, 2) +
               ",\"min\":" + String(total ? minH : 0, 2) +
               ",\"max\":" + String(maxH, 2) + ",\"last\":[";
  for (uint8_t i = 0; i < ringCount; i++) {
    uint8_t idx = (ring - ringCount + i + 10) % 10;
    if (i) out += ",";
    out += "{\"nama\":\"" + jsonEscape(labels[idx]) + "\",\"tinggi\":" + String(vals[idx], 2) +
           ",\"lolos\":" + String(pass10[idx] ? "true" : "false") + "}";
  }
  out += "]}";
  sendJson(200, out);
}

String eventLogJson() {
  String out = "[";
  for (uint8_t i = 0; i < logCount; i++) {
    uint8_t idx = (uint8_t)((logHead - logCount + i + LOG_MAX) % LOG_MAX);
    if (i) out += ",";
    LogItem& it = eventLog[idx];
    out += "{\"uptimeMs\":" + String(it.uptimeMs) +
           ",\"level\":\"" + jsonEscape(it.level) + "\"" +
           ",\"text\":\"" + jsonEscape(it.text) + "\"}";
  }
  out += "]";
  return out;
}

void handleDiagnostics() {
  FSInfo fs;
  uint32_t fsTotal = 0, fsUsed = 0;
  if (LittleFS.info(fs)) { fsTotal = fs.totalBytes; fsUsed = fs.usedBytes; }

  String out = "{\"uptimeMs\":" + String(millis()) +
               ",\"uptimeText\":\"" + uptimeText() + "\"" +
               ",\"freeHeap\":" + String(ESP.getFreeHeap()) +
               ",\"heapFrag\":" + String(ESP.getHeapFragmentation()) +
               ",\"flashSize\":" + String(ESP.getFlashChipRealSize()) +
               ",\"sketchSize\":" + String(ESP.getSketchSize()) +
               ",\"fsTotal\":" + String(fsTotal) + ",\"fsUsed\":" + String(fsUsed) +
               ",\"rssi\":" + String(currentMode() == "STA" ? WiFi.RSSI() : 0) +
               ",\"ip\":\"" + currentIP() + "\"" +
               ",\"soundSpeed\":" + String(cfg.soundSpeed, 5) +
               ",\"ambientTempC\":" + String(cfg.ambientTempC, 1) +
               ",\"filterMode\":" + String(cfg.filterMode) +
               ",\"spread\":" + String(lastSpread, 2) +
               ",\"echoUs\":" + String(lastEchoUs) +
               ",\"lastSamples\":[";
  for (uint8_t i = 0; i < lastSampleTotal; i++) {
    if (i) out += ",";
    out += String(lastSamples[i], 2);
  }
  out += "],\"autoPerson\":" + String(autoPerson ? "true" : "false") +
         ",\"autoPhase\":" + String(autoPhase) +
         ",\"events\":" + eventLogJson() + "}";
  sendJson(200, out);
}

void handleBackup() {
  String out = "{\"backupVersion\":2,\"firmware\":\"" FIRMWARE_VERSION "\",";
  out += "\"uptimeText\":\"" + uptimeText() + "\",";
  out += "\"settings\":{\"calibrated\":" + String(cfg.calibrated ? "true" : "false") +
         ",\"referenceCm\":" + String(cfg.referenceCm, 2) +
         ",\"soundSpeed\":" + String(cfg.soundSpeed, 5) +
         ",\"ambientTempC\":" + String(cfg.ambientTempC, 1) +
         ",\"filterMode\":" + String(cfg.filterMode) +
         ",\"autoMode\":" + String(cfg.autoMode ? "true" : "false") +
         ",\"standards\":" + standardsJson() + "},";
  out += "\"history\":" + historyJson() + "}";
  server.sendHeader("Content-Disposition", "attachment; filename=\"smart-height-backup.json\"");
  sendJson(200, out);
}

void handleNotFound() {
  if (server.uri() == "/favicon.ico") { server.send(204); return; }
  sendJson(404, "{\"ok\":false,\"error\":\"Endpoint tidak ditemukan\"}");
}

/* =====================================================================
 * 14. WI-FI & TOMBOL FISIK
 * ===================================================================== */
void wifiSetup() {
  WiFi.persistent(false);
  WiFi.setSleepMode(WIFI_NONE_SLEEP);

  if (cfg.wifiMode == 1 && cfg.wifiSsid[0]) {
    Serial.print(F("Menghubungkan ke Wi-Fi: "));
    Serial.println(cfg.wifiSsid);
    WiFi.mode(WIFI_STA);
    WiFi.setAutoReconnect(true);
    WiFi.begin(cfg.wifiSsid, cfg.wifiPass);
    unsigned long started = millis();
    while (WiFi.status() != WL_CONNECTED && millis() - started < 15000) {
      delay(200);
      Serial.print('.');
    }
    Serial.println();
    if (WiFi.status() == WL_CONNECTED) {
      Serial.print(F("STA IP: "));
      Serial.println(WiFi.localIP());
      return;
    }
    Serial.println(F("Gagal terhubung. Fallback ke mode Access Point."));
  }

  apFallback = true;
  WiFi.mode(WIFI_AP);
  WiFi.softAPConfig(IPAddress(192, 168, 4, 1), IPAddress(192, 168, 4, 1), IPAddress(255, 255, 255, 0));
  const char* pass = cfg.apPass[0] ? cfg.apPass : NULL;
  WiFi.softAP(cfg.apSsid, pass);
  Serial.print(F("AP SSID: ")); Serial.println(cfg.apSsid);
  Serial.print(F("AP IP  : ")); Serial.println(WiFi.softAPIP());
}

unsigned long lastCalibBtn = 0;
unsigned long lastStartBtn = 0;

void checkButtons() {
  unsigned long now = millis();
  if (digitalRead(PIN_BTN_CALIB) == LOW && now - lastCalibBtn > 500) {
    lastCalibBtn = now;
    if (!measuring && !calibrating) beginCalibration();
  }
  if (digitalRead(PIN_BTN_START) == LOW && now - lastStartBtn > 500) {
    lastStartBtn = now;
    beginMeasurement();
  }
}

/* =====================================================================
 * 15. SETUP & LOOP
 * ===================================================================== */
// Kompatibel dengan dua library umum:
// - LiquidCrystal_I2C (fdebrabander) memakai begin()
// - LiquidCrystal_I2C (johnrickman)  memakai init()
template <typename T>
auto lcdBegin(T& dev, int) -> decltype(dev.begin(), void()) { dev.begin(); }

template <typename T>
void lcdBegin(T& dev, long) { dev.init(); }

void setup() {
  Serial.begin(115200);
  delay(50);
  Serial.println(F("\n=== SMART HEIGHT SYSTEM v" FIRMWARE_VERSION " ==="));

  pinMode(PIN_TRIG, OUTPUT);
  digitalWrite(PIN_TRIG, LOW);
  pinMode(PIN_ECHO, INPUT);
  pinMode(PIN_BUZZER, OUTPUT);
  writeBuzzer(false);
  pinMode(PIN_BTN_CALIB, INPUT_PULLUP);
  pinMode(PIN_BTN_START, INPUT_PULLUP);

  Wire.begin(PIN_LCD_SDA, PIN_LCD_SCL);
  lcdBegin(lcd, 0);
  Wire.begin(PIN_LCD_SDA, PIN_LCD_SCL); // pastikan pin sesuai konfigurasi
  lcd.backlight();
  lcdReady = true;
  lcd.clear();
  lcdLine(0, "SMART HEIGHT SYS");
  lcdLine(1, "MENYIAPKAN...");

  EEPROM.begin(EEPROM_SIZE);
  loadSettings();

  if (LittleFS.begin(true)) {
    historyCount = countHistory();
    Serial.printf("LittleFS: %u riwayat dimuat.\n", (unsigned)historyCount);
  } else {
    Serial.println(F("LittleFS gagal diinisialisasi."));
  }

  wifiSetup();

  if (currentMode() == "STA" && cfg.mdnsEnabled) {
    if (MDNS.begin("smart-height")) {
      MDNS.addService("http", "tcp", 80);
      addLog("NET", "mDNS: http://smart-height.local");
    }
  }

  addLog("SYS", "Boot SMART HEIGHT v" FIRMWARE_VERSION);
  addLog("CFG", cfg.autoMode ? "Mode otomatis aktif" : "Mode manual aktif");

  // Nilai default untuk tombol fisik D4 (sebelum ada input dari website)
  int defIdx = findStandard("tni-akademi");
  if (defIdx >= 0) {
    curJalur = String(cfg.stds[defIdx].label);
    curMinimum = cfg.stds[defIdx].minPria;
  }

  server.enableCORS(true);
  server.on("/", HTTP_GET, handleRoot);
  server.on("/index.html", HTTP_GET, handleRoot);
  server.on("/style.css", HTTP_GET, handleCss);
  server.on("/script.js", HTTP_GET, handleJs);
  server.on("/api/status", HTTP_GET, handleStatus);
  server.on("/api/standards", HTTP_GET, handleStandards);
  server.on("/api/settings", HTTP_GET, handleSettingsGet);
  server.on("/api/settings", HTTP_POST, handleSettingsPost);
  server.on("/api/measure/start", HTTP_POST, handleMeasureStart);
  server.on("/api/measure/stop", HTTP_POST, handleMeasureStop);
  server.on("/api/calibrate", HTTP_POST, handleCalibrate);
  server.on("/api/reset", HTTP_POST, handleReset);
  server.on("/api/history", HTTP_GET, handleHistory);
  server.on("/api/history/export", HTTP_GET, handleHistoryExport);
  server.on("/api/history/delete", HTTP_POST, handleHistoryDelete);
  server.on("/api/buzzer/test", HTTP_POST, handleBuzzerTest);
  server.on("/api/queue", HTTP_GET, handleQueueGet);
  server.on("/api/queue/add", HTTP_POST, handleQueueAdd);
  server.on("/api/queue/clear", HTTP_POST, handleQueueClear);
  server.on("/api/queue/remove", HTTP_POST, handleQueueRemove);
  server.on("/api/stats", HTTP_GET, handleStats);
  server.on("/api/diagnostics", HTTP_GET, handleDiagnostics);
  server.on("/api/backup", HTTP_GET, handleBackup);
  server.onNotFound(handleNotFound);
  server.begin();
  Serial.println(F("Web server aktif di port 80."));

  lcdIdle();
}

void loop() {
  server.handleClient();   // prioritas: komunikasi web tetap responsif
  if (currentMode() == "STA" && cfg.mdnsEnabled) MDNS.update();
  updateBuzzer();
  runMeasurement();
  runCalibration();
  runAutoMode();
  checkButtons();
  lcdTick();

  // Heartbeat LED (opsional, tidak memblokir)
  static unsigned long ledMs = 0;
  static bool ledState = false;
  unsigned long interval = (measuring || calibrating) ? 200 : 1000;
  if (millis() - ledMs > interval) {
    ledMs = millis();
    ledState = !ledState;
    digitalWrite(LED_BUILTIN, ledState ? LOW : HIGH);
  }
}
