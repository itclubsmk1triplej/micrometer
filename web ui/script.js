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
