#pragma once
#include <pgmspace.h>

// K7 Controller Plus — /update page, embedded in the firmware so it keeps
// working even if the web UI files are missing. Self-contained: no external
// scripts, fonts or images (the lamp network has no internet).
static const char PLUS_UPDATE_PAGE[] PROGMEM = R"HTML(<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="UTF-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>Update · K7 Controller Plus</title>
<style>
  :root { --bg:#0D2B3E; --panel:#123C52; --line:#1C5068; --text:#E9F4F2; --muted:#A3C4C7; --accent:#8E7DFF; --ok:#4BD18A; --bad:#FF8A7A; }
  * { box-sizing: border-box; }
  body { margin:0; background:var(--bg); color:var(--text); font:16px/1.55 system-ui, -apple-system, "Segoe UI", sans-serif; }
  main { max-width: 560px; margin: 0 auto; padding: 28px 18px 48px; }
  h1 { font-size: 1.6rem; margin: 0 0 4px; }
  h1 span { color: var(--accent); }
  p { margin: 0 0 14px; }
  .muted { color: var(--muted); }
  .panel { background: var(--panel); border-radius: 14px; padding: 18px; margin-top: 18px; }
  .row { display:flex; justify-content:space-between; gap:12px; padding: 6px 0; border-bottom: 1px solid var(--line); }
  .row:last-child { border-bottom: 0; }
  .row span:last-child { font-weight: 600; text-align: right; overflow-wrap: anywhere; }
  label.pick { display:block; border: 2px dashed var(--line); border-radius: 12px; padding: 18px; text-align:center; cursor:pointer; }
  label.pick:hover, label.pick:focus-within { border-color: var(--accent); }
  input[type=file] { position:absolute; opacity:0; width:1px; height:1px; }
  button { width:100%; border:0; border-radius:12px; padding:14px; font: 700 1.05rem system-ui, sans-serif; cursor:pointer; background: var(--accent); color:#120B33; margin-top: 14px; }
  button:disabled { opacity: .45; cursor: default; }
  button.secondary { background: transparent; color: var(--text); border: 1px solid var(--line); }
  :focus-visible { outline: 3px solid #A99CFF; outline-offset: 3px; }
  .step { margin-top: 14px; }
  .step-head { display:flex; justify-content:space-between; font-size:.95rem; }
  .bar { height: 8px; background: var(--line); border-radius: 4px; overflow: hidden; margin-top: 6px; }
  .bar i { display:block; height:100%; width:0; background: var(--accent); transition: width .2s; }
  .bar.done i { background: var(--ok); }
  .bar.err i { background: var(--bad); }
  .msg { margin-top: 14px; }
  .msg.bad { color: var(--bad); }
  .msg.good { color: var(--ok); }
  a { color: var(--text); text-decoration-color: var(--accent); text-underline-offset: 3px; }
  [hidden] { display: none !important; }
  @media (prefers-reduced-motion: reduce) { .bar i { transition: none; } }
</style>
</head>
<body>
<main>
  <h1>K7 Controller <span>+</span> update</h1>
  <p class="muted">Install a new firmware from a <strong>.k7plus</strong> file downloaded from the K7 Controller Plus flash page. Your schedules and settings are kept.</p>

  <div class="panel">
    <div class="row" id="nameRow" hidden><span class="muted">Controller</span><span id="cname"></span></div>
    <div class="row"><span class="muted">Installed</span><span id="cur">…</span></div>
    <div class="row"><span class="muted">Board</span><span id="board">…</span></div>
  </div>

  <div class="panel" id="pickPanel">
    <label class="pick" id="pickLabel">
      <input type="file" id="file" accept=".k7plus,application/octet-stream">
      <strong>Choose the update file</strong><br>
      <span class="muted" id="fileName">No file chosen</span>
    </label>
    <div id="pkgInfo" hidden>
      <div class="row"><span class="muted">New version</span><span id="newVer"></span></div>
      <div class="row"><span class="muted">For board</span><span id="newBoard"></span></div>
    </div>
    <button id="install" disabled>Install update</button>
    <div class="msg" id="pickMsg" aria-live="polite"></div>
  </div>

  <div class="panel" id="progressPanel" hidden>
    <p><strong>Keep this page open</strong> and stay on the light's WiFi until the update finishes.</p>
    <div class="step"><div class="step-head"><span>Firmware</span><span id="appPct">0 %</span></div><div class="bar" id="appBar"><i></i></div></div>
    <div class="step"><div class="step-head"><span>Web interface</span><span id="fsPct">0 %</span></div><div class="bar" id="fsBar"><i></i></div></div>
    <div class="step"><div class="step-head"><span>Restart</span><span id="rebootTxt">Waiting</span></div></div>
    <div class="msg" id="progMsg" aria-live="polite"></div>
    <button id="retry" hidden>Send the web interface again</button>
    <button id="home" class="secondary" hidden onclick="location.href='/'">Back to the controller</button>
  </div>
</main>
<script>
(function () {
  'use strict';
  var MAGIC = 'K7PLUS01';
  var info = null, pkg = null;
  var $ = function (id) { return document.getElementById(id); };

  function getJson(url) {
    return fetch(url, { cache: 'no-store' }).then(function (r) { if (!r.ok) throw new Error('HTTP ' + r.status); return r.json(); });
  }

  getJson('/api/update/info').then(function (d) {
    info = d;
    $('cur').textContent = d.firmware;
    $('board').textContent = d.target;
    if (d.name) { $('cname').textContent = d.name; $('nameRow').hidden = false; document.title = 'Update · ' + d.name + ' · K7 Controller Plus'; }
    if (!d.ota_ready) showPickMsg('This controller still uses the original memory layout. Flash it once over USB from the flash page, then updates work here.', true);
  }).catch(function () { $('cur').textContent = 'unknown'; $('board').textContent = 'unknown'; });

  function showPickMsg(text, bad) { var m = $('pickMsg'); m.textContent = text; m.className = 'msg' + (bad ? ' bad' : ''); }

  // .k7plus = "K7PLUS01" + u32 LE header length + JSON header + firmware + web UI image
  function parsePackage(buf) {
    var bytes = new Uint8Array(buf);
    var magic = String.fromCharCode.apply(null, bytes.subarray(0, 8));
    if (magic !== MAGIC) throw new Error('This is not a K7 Controller Plus update file.');
    var hlen = new DataView(buf).getUint32(8, true);
    var header = JSON.parse(new TextDecoder().decode(bytes.subarray(12, 12 + hlen)));
    var appStart = 12 + hlen, fsStart = appStart + header.app_size;
    if (fsStart + header.fs_size !== bytes.length) throw new Error('The update file is incomplete. Download it again.');
    return { header: header, app: new Blob([bytes.subarray(appStart, fsStart)]), fs: new Blob([bytes.subarray(fsStart)]) };
  }

  $('file').addEventListener('change', function (e) {
    var f = e.target.files[0];
    pkg = null; $('install').disabled = true; $('pkgInfo').hidden = true; showPickMsg('');
    if (!f) { $('fileName').textContent = 'No file chosen'; return; }
    $('fileName').textContent = f.name;
    f.arrayBuffer().then(function (buf) {
      var p = parsePackage(buf);
      $('newVer').textContent = p.header.version;
      $('newBoard').textContent = p.header.target;
      $('pkgInfo').hidden = false;
      if (info && p.header.target !== info.target) { showPickMsg('This file is for the ' + p.header.target + ' board, this controller is a ' + info.target + '. Download the file for your board.', true); return; }
      if (info && !info.ota_ready) { showPickMsg('Flash this controller once over USB from the flash page first.', true); return; }
      if (info && p.header.app_size > info.app_slot_size) { showPickMsg('This firmware does not fit the update slot. Flash it over USB from the flash page.', true); return; }
      if (info && p.header.version === info.firmware) showPickMsg('This version is already installed. You can install it again if needed.');
      pkg = p; $('install').disabled = false;
    }).catch(function (err) { showPickMsg(err.message, true); });
  });

  function upload(url, blob, pctEl, barEl) {
    return new Promise(function (resolve, reject) {
      var fd = new FormData();
      fd.append('file', blob, 'part.bin');
      var xhr = new XMLHttpRequest();
      xhr.open('POST', url);
      xhr.upload.onprogress = function (e) {
        if (!e.lengthComputable) return;
        var p = Math.min(99, Math.round(e.loaded / e.total * 100));
        $(pctEl).textContent = p + ' %'; $(barEl).firstChild.style.width = p + '%';
      };
      xhr.onload = function () {
        var d = {}; try { d = JSON.parse(xhr.responseText); } catch (_) {}
        if (xhr.status === 200 && d.ok) {
          $(pctEl).textContent = 'Done'; $(barEl).firstChild.style.width = '100%'; $(barEl).className = 'bar done';
          resolve();
        } else {
          $(pctEl).textContent = 'Failed'; $(barEl).className = 'bar err';
          reject(new Error(d.error || ('HTTP ' + xhr.status)));
        }
      };
      xhr.onerror = function () { $(pctEl).textContent = 'Failed'; $(barEl).className = 'bar err'; reject(new Error('Connection lost. Check you are still on the light\'s WiFi.')); };
      xhr.send(fd);
    });
  }

  function progMsg(text, kind) { var m = $('progMsg'); m.textContent = text; m.className = 'msg' + (kind ? ' ' + kind : ''); }

  function sendUi(attempt) {
    var h = pkg.header;
    $('fsBar').className = 'bar'; $('fsBar').firstChild.style.width = '0';
    return upload('/api/update/fs?size=' + h.fs_size + '&md5=' + h.fs_md5, pkg.fs, 'fsPct', 'fsBar')
      .catch(function (err) {
        if (attempt < 3) { progMsg('Web interface: ' + err.message + ' Trying again…'); return sendUi(attempt + 1); }
        throw err;
      });
  }

  function rebootAndWait() {
    $('rebootTxt').textContent = 'Restarting…';
    return fetch('/api/update/reboot', { method: 'POST' }).catch(function () {}).then(function () {
      var started = Date.now();
      return new Promise(function (resolve, reject) {
        (function poll() {
          setTimeout(function () {
            getJson('/api/update/info').then(function (d) {
              if (d.firmware === pkg.header.version) resolve(d); else if (Date.now() - started > 90000) reject(new Error('The controller restarted with version ' + d.firmware + '.')); else poll();
            }).catch(function () { if (Date.now() - started > 90000) reject(new Error('The controller has not come back yet. Reconnect to the light\'s WiFi and reload this page.')); else poll(); });
          }, 3000);
        })();
      });
    });
  }

  $('install').addEventListener('click', function () {
    if (!pkg) return;
    var h = pkg.header;
    $('pickPanel').hidden = true; $('progressPanel').hidden = false;
    progMsg('');
    upload('/api/update/app?size=' + h.app_size + '&md5=' + h.app_md5 + '&target=' + encodeURIComponent(h.target), pkg.app, 'appPct', 'appBar')
      .then(function () { return sendUi(1); })
      .then(rebootAndWait)
      .then(function (d) {
        $('rebootTxt').textContent = 'Done';
        $('cur').textContent = d.firmware;
        progMsg('Update installed: version ' + d.firmware + '.', 'good');
        $('home').hidden = false;
      })
      .catch(function (err) {
        var appDone = $('appBar').className.indexOf('done') >= 0;
        var uiFailed = appDone && $('fsBar').className.indexOf('err') >= 0;
        if (uiFailed) {
          progMsg('The firmware is installed but the web interface was not: ' + err.message + ' Stay on this page and send it again.', 'bad');
          $('retry').hidden = false;
        } else if (!appDone) {
          progMsg('Nothing was changed: ' + err.message, 'bad');
          $('home').hidden = false;
        } else {
          progMsg(err.message, 'bad');
          $('home').hidden = false;
        }
      });
  });

  $('retry').addEventListener('click', function () {
    $('retry').hidden = true; progMsg('');
    sendUi(1).then(rebootAndWait).then(function (d) {
      $('rebootTxt').textContent = 'Done'; $('cur').textContent = d.firmware;
      progMsg('Update installed: version ' + d.firmware + '.', 'good'); $('home').hidden = false;
    }).catch(function (err) { progMsg('Web interface: ' + err.message, 'bad'); $('retry').hidden = false; });
  });
})();
</script>
</body>
</html>
)HTML";
