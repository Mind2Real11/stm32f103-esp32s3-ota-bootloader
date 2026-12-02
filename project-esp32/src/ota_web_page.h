#pragma once

static const char acOtaWebPage[] PROGMEM = R"OTAHTML(
<!DOCTYPE html>
<html lang="zh-CN">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>STM32 固件升级</title>
<style>
:root{color-scheme:light;font:16px/1.5 system-ui,"Microsoft YaHei",sans-serif;color:#17263b;background:#f1f5f9}
*{box-sizing:border-box}body{margin:0}main{max-width:760px;margin:auto;padding:32px 18px 52px}
header{display:flex;align-items:center;justify-content:space-between;flex-wrap:wrap;gap:8px 18px;margin-bottom:20px}
h1{font-size:1.8rem;margin:0;letter-spacing:-.04em}h2{font-size:1.08rem;margin:0 0 14px}
section,details{background:#fff;border:1px solid #dbe4ef;border-radius:14px;padding:20px;margin-bottom:14px}
#wifi{color:#405a72;font-size:.9rem}#phase{color:#125545;font-weight:700}
dl{display:grid;grid-template-columns:auto 1fr;gap:9px 18px;margin:0 0 14px}
dt,.hint{color:#50637b}dd{margin:0;overflow-wrap:anywhere;font-variant-numeric:tabular-nums}
.controls{display:flex;gap:10px;flex-wrap:wrap;align-items:center;margin-top:12px}
button,input,textarea{font:inherit;border:1px solid #bccbdd;border-radius:8px}
button{min-height:45px;padding:9px 16px;background:#164875;color:#fff;cursor:pointer;font-weight:600}
button.secondary{color:#164875;background:#fff}button:disabled{opacity:.55;cursor:default}
button:focus-visible,input:focus-visible,textarea:focus-visible,summary:focus-visible{outline:2px solid #136cbe;outline-offset:2px}
input,textarea{background:#fff;color:inherit;padding:8px 10px;width:100%;min-width:0}
input::file-selector-button{font:inherit;border:0;background:#e8f0f8;color:#173a60;padding:5px 11px;border-radius:5px;margin-right:10px}
.hint{font-size:.88rem;margin:8px 0 0}progress{display:block;width:100%;height:12px;accent-color:#15866d}
progress[hidden]{display:none}.result{margin:10px 0 0;color:#285676;overflow-wrap:anywhere}
.result:empty{display:none}.error{color:#a22121}
summary{font-weight:600;cursor:pointer}form.settings{display:grid;grid-template-columns:1fr 1fr;gap:12px;margin-top:15px}
label{display:grid;gap:4px;color:#334b65}.wide{grid-column:1/-1}textarea{min-height:95px;resize:vertical}
@media(max-width:460px){main{padding-top:20px}section,details{padding:15px}form.settings{grid-template-columns:1fr}}
</style>
</head>
<body>
<main>
  <header><h1>STM32 固件升级</h1><span id="wifi">读取联网状态…</span></header>
  <section aria-labelledby="status-title">
    <h2 id="status-title">设备状态</h2>
    <dl>
      <dt>升级状态</dt><dd id="phase" aria-live="polite">正在连接 ESP32…</dd>
      <dt>恢复用缓存</dt><dd id="active">—</dd>
      <dt>待升级固件</dt><dd id="candidate">—</dd>
      <dt id="uart-label" hidden>串口传输</dt><dd id="sent" hidden></dd>
    </dl>
    <progress id="transfer" max="1" value="0" aria-label="串口传输进度" hidden></progress>
    <div class="controls"><button type="button" id="start" disabled>开始升级</button></div>
    <p id="start-result" class="result" role="status"></p>
  </section>
  <section aria-labelledby="upload-title">
    <h2 id="upload-title">本地固件</h2>
    <form id="upload">
      <label for="firmware">选择 STM32 App 固件</label>
      <input id="firmware" type="file" accept=".bin,application/octet-stream" required>
      <p class="hint">选择原始 App.bin，大小上限 47 KB。上传通过校验后可开始升级。</p>
      <div class="controls"><button type="submit" id="upload-button" disabled>上传固件</button></div>
    </form>
    <progress id="upload-progress" max="100" value="0" aria-label="上传进度" hidden></progress>
    <p id="upload-result" class="result" role="status"></p>
  </section>
  <section aria-labelledby="download-title">
    <h2 id="download-title">从 HTTPS 下载</h2>
    <details>
      <summary>配置 Wi-Fi 和固件源</summary>
      <form id="config" class="settings">
        <label>Wi-Fi 名称<input name="ssid" required maxlength="32" autocomplete="off"></label>
        <label>Wi-Fi 密码<input name="password" type="password" maxlength="64" autocomplete="new-password"></label>
        <label class="wide">清单 HTTPS 地址<input name="url" type="url" maxlength="255" placeholder="https://example.com/ota/manifest.json"></label>
        <label class="wide">根 CA 证书（PEM）<textarea name="ca" maxlength="4095" spellcheck="false"></textarea></label>
        <div class="wide controls"><button class="secondary" type="submit">保存配置</button></div>
      </form>
    </details>
    <div class="controls"><button type="button" id="download" disabled>检查并下载</button></div>
    <p id="download-result" class="result" role="status"></p>
  </section>
</main>
<script>
const el = (id) => document.getElementById(id);
const phases = {
  idle:'等待操作', staging:'写入并校验缓存', stage_error:'固件缓存失败', candidate_ready:'固件校验通过，可升级',
  checking_stm32:'确认 STM32 当前固件', notifying:'正在通知 STM32', need_update:'STM32 已记录升级请求',
  bootloader:'STM32 已进入 Bootloader', transferring:'正在发送固件', app_valid:'STM32 已确认 APP_VALID',
  notify_timeout:'STM32 响应超时，可继续升级', stm32_error:'STM32 刷写失败，可继续升级',
  state_error:'保存 OTA 状态失败', pinned_cache_error:'本次升级的缓存校验失败', cache_read_error:'读取固件缓存失败'
};
let state, busy = false;
function result(id, message, error = false) {
  el(id).classList.toggle('error', error);
  el(id).textContent = message;
}
function buttons() {
  const blocked = busy || !state || state.busy;
  el('firmware').disabled = blocked || state.pending;
  el('upload-button').disabled = blocked || state.pending || !el('firmware').files.length;
  el('download').disabled = blocked || state.pending || !state.staIp || !state.httpsConfigured;
  el('start').disabled = blocked || (state.pending ? !state.transferSize : !state.candidateSize);
  el('start').textContent = state && state.pending ? '继续升级' : '开始升级';
}
function firmware(size, crc) {
  return size ? size.toLocaleString('zh-CN') + ' 字节 · CRC32 ' + crc : '—';
}
async function refresh() {
  try {
    const response = await fetch('/api/status', {cache:'no-store'});
    if (!response.ok) throw Error();
    state = await response.json();
    el('wifi').textContent = state.staIp ? 'Wi-Fi 已连接 · ' + state.staIp : 'Wi-Fi 未联网';
    el('phase').textContent = (state.downloading && state.phase === 'staging' ?
      '正在通过 HTTPS 获取固件' : (phases[state.phase] || state.phase)) + (state.error ? ' (' + state.error + ')' : '');
    el('active').textContent = firmware(state.activeSize, state.activeCrc);
    el('candidate').textContent = (state.version && state.version !== 'upload' ? state.version + ' · ' : '') +
      firmware(state.candidateSize, state.candidateCrc);
    el('transfer').hidden = el('uart-label').hidden = el('sent').hidden = !state.transferSize;
    el('sent').textContent = state.sent + ' / ' + state.transferSize + ' 字节';
    el('transfer').max = state.transferSize || 1;
    el('transfer').value = state.sent;
  } catch {
    state = null;
    el('phase').textContent = '连接已断开，正在重试';
  }
  buttons();
}
async function post(path, id, success, body) {
  if (busy) return;
  busy = true;
  buttons();
  try {
    const response = await fetch('/api/' + path, {method:'POST', body});
    const data = await response.json();
    if (!response.ok) throw Error(data.error);
    result(id, success);
    if (path === 'config') el('config').reset();
  } catch (error) {
    result(id, '操作失败：' + error.message, true);
  } finally {
    busy = false;
    await refresh();
  }
}
function crc32(bytes) {
  let crc = -1;
  for (const byte of bytes) {
    crc ^= byte;
    for (let bit = 0; bit < 8; bit++) crc = (crc >>> 1) ^ (-(crc & 1) & 0xEDB88320);
  }
  return ((~crc) >>> 0).toString(16).padStart(8, '0');
}
function uploadFile(file, crc) {
  return new Promise((resolve, reject) => {
    const xhr = new XMLHttpRequest();
    xhr.open('POST', '/api/upload');
    xhr.timeout = 90000;
    xhr.setRequestHeader('X-OTA-Size', String(file.size));
    xhr.setRequestHeader('X-OTA-CRC32', crc);
    xhr.upload.onprogress = (event) => {
      if (event.lengthComputable) el('upload-progress').value = 100 * event.loaded / event.total;
    };
    xhr.onload = () => {
      if (xhr.status === 200) resolve();
      else {
        let error = 'HTTP ' + xhr.status;
        try { error = JSON.parse(xhr.responseText).error || error; } catch {}
        reject(Error(error));
      }
    };
    xhr.onerror = xhr.ontimeout = () => reject(Error('与 ESP32 的连接中断或超时'));
    const body = new FormData();
    body.append('firmware', file);
    xhr.send(body);
  });
}
el('upload').addEventListener('submit', async (event) => {
  event.preventDefault();
  const file = el('firmware').files[0];
  if (!file || busy) return;
  if (!/\.bin$/i.test(file.name) || file.size < 10 || file.size > 47 * 1024) {
    result('upload-result', '请选择大小为 10 至 48128 字节的 App.bin。', true);
    return;
  }
  busy = true;
  buttons();
  el('upload-progress').hidden = false;
  el('upload-progress').value = 0;
  result('upload-result', '正在上传，等待 ESP32 校验…');
  try {
    await uploadFile(file, crc32(new Uint8Array(await file.arrayBuffer())));
    el('upload-progress').value = 100;
    result('upload-result', '上传和回读校验通过。');
  } catch (error) {
    result('upload-result', '上传失败：' + error.message, true);
  } finally {
    busy = false;
    await refresh();
  }
});
el('firmware').addEventListener('change', buttons);
el('start').addEventListener('click', () => post('start', 'start-result', '升级指令已提交。'));
el('download').addEventListener('click', () => post('download', 'download-result', '已提交下载，进度见设备状态。'));
el('config').addEventListener('submit', (event) => {
  event.preventDefault();
  post('config', 'download-result', '配置已保存，ESP32 正在连接 Wi-Fi。',
    new URLSearchParams(new FormData(event.currentTarget)));
});
async function poll() {
  if (!busy) await refresh();
  setTimeout(poll, 1100);
}
poll();
</script>
</body>
</html>
)OTAHTML";
