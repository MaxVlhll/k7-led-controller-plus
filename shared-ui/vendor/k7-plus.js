/* K7 Controller Plus — UI additions shared by index.html (desktop) and mobile.html.
 *
 *  - Clouds effect card (needs firmware capability "clouds")
 *  - "Update" link next to the version (opens the firmware's /update page)
 *  - Controller name (page title and header) and lamp refresh setting
 *  - Daily light dose under the schedule chart, with an optional PAR calibration
 *    (stored on the controller when it reports "plus_dli", otherwise in this browser)
 *
 * Kept in its own file and injected at runtime so the upstream pages stay close
 * to bitbarista's originals and remain easy to merge.
 */
(function () {
  'use strict';

  const isDesktop = typeof chartEffectiveValueAtMins === 'function';
  const isMobile  = !isDesktop && typeof interpNow === 'function';
  if (!isDesktop && !isMobile) return;

  const FREQ_LABELS = { 1: 'Rare', 2: 'Normal', 3: 'Frequent' };
  const DLI_LOCAL_KEY = 'k7plus-dli';

  let cloudsState = null;
  let dliCal = null;           // { par, ref_sum, measured_at }
  let lastDoseKey = '';

  // ── Small helpers ──────────────────────────────────────────────────────────
  const caps = () => (typeof platformInfo !== 'undefined' && platformInfo?.capabilities) || {};
  const hasCap = name => caps()[name] === true;
  const channels = () => isDesktop ? (DEVICES[cfg.device]?.channels || []) : chs();
  const fmt = (n, d = 1) => Number(n).toLocaleString('en-GB', { minimumFractionDigits: d, maximumFractionDigits: d });
  const el = (html) => { const t = document.createElement('template'); t.innerHTML = html.trim(); return t.content.firstElementChild; };

  // ── Effective output at a given minute of the day (all channels, %) ────────
  function valuesAtMins(mins) {
    const list = channels();
    if (isDesktop) {
      // `schedule` already carries channel caps and master brightness on desktop
      return list.map((_, ci) => chartEffectiveValueAtMins(mins, ci));
    }
    // Mobile: same maths as interpNow(), for any minute
    const shifted = ((mins - seasonalShiftNow() - scheduleShiftMinutes) % 1440 + 1440) % 1440;
    const lo = schedule[Math.floor(shifted / 60)];
    const hi = schedule[(Math.floor(shifted / 60) + 1) % 24];
    const frac = (shifted % 60) / 60;
    let lunarFloor = 0, lunarWin = null;
    if (lunarState && (lunarState.enabled || lunarState.active) && lunarState.max_intensity > 0) {
      lunarFloor = lunarState.max_intensity * lunarState.illumination / 100;
      lunarWin = lunarWindow(lunarState);
    }
    const inLunar = lunarWin && lunarFloor > 0 && _minsInWindow(mins, lunarWin.start, lunarWin.end);
    const peaks = capPeaks();
    return list.map((ch, i) => {
      const cap = channelBrightness[ch] ?? 100;
      const raw = ((lo[2 + i] || 0) + frac * ((hi[2 + i] || 0) - (lo[2 + i] || 0))) * cap / peaks[i];
      let v = Math.min(100, Math.round(raw * acclimationPercentNow() / 100 * siestaFactorAt(mins) * masterBrightness / 100));
      if (inLunar) {
        if (ch === 'royal_blue') v = Math.max(v, Math.round(lunarFloor));
        else if (ch === 'cyan') v = Math.max(v, Math.round(lunarFloor * 0.7));
      }
      return v;
    });
  }

  // Output the lamp is showing right now (sum of channels, %)
  function currentOutputSum() {
    const st = typeof outputStatusState !== 'undefined' ? outputStatusState : null;
    const arr = st?.has_sent && Array.isArray(st.sent) ? st.sent
              : st?.has_target && Array.isArray(st.target) ? st.target : null;
    const n = channels().length;
    if (arr) return arr.slice(0, n).reduce((a, v) => a + (parseInt(v) || 0), 0);
    const now = new Date();
    return valuesAtMins(now.getHours() * 60 + now.getMinutes()).reduce((a, v) => a + v, 0);
  }

  // Expected share of light removed by clouds over the bright part of the day
  function cloudsLossFraction() {
    if (!cloudsState?.enabled) return 0;
    const gapMin = { 1: 45, 2: 20, 3: 8 }[cloudsState.frequency] || 20;
    const avgDurationMin = 95 / 60;
    const avgDepth = (cloudsState.depth || 30) / 100 * 0.8;
    return avgDepth * 0.5 * avgDurationMin / (gapMin + avgDurationMin);   // sin² averages 0.5
  }

  // ── Daily light dose ───────────────────────────────────────────────────────
  function computeDose() {
    let sumPctMinutes = 0, peak = 0, brightMinutes = 0;
    const totals = new Array(1440);
    for (let m = 0; m < 1440; m++) {
      const t = valuesAtMins(m).reduce((a, v) => a + v, 0);
      totals[m] = t;
      sumPctMinutes += t;
      if (t > peak) peak = t;
    }
    // Clouds only dim the bright part of the day (≥ 50 % of peak), like the firmware
    let brightPctMinutes = 0;
    for (let m = 0; m < 1440; m++) if (peak > 0 && totals[m] * 2 >= peak) { brightPctMinutes += totals[m]; brightMinutes++; }
    const cloudLoss = cloudsLossFraction() * brightPctMinutes;
    const effectivePctMinutes = sumPctMinutes - cloudLoss;
    const res = {
      outputHours: effectivePctMinutes / 100 / 60,                 // channel-hours at 100 %
      peakHours: peak > 0 ? effectivePctMinutes / peak / 60 : 0,   // photoperiod at today's peak
      cloudPct: sumPctMinutes > 0 ? cloudLoss / sumPctMinutes * 100 : 0,
      dli: null,
    };
    if (dliCal?.par > 0 && dliCal?.ref_sum > 0)
      res.dli = dliCal.par / dliCal.ref_sum * effectivePctMinutes * 60 / 1e6;   // µmol·s → mol/m²/day
    return res;
  }

  function renderDose(force) {
    const box = document.getElementById('plusDose');
    if (!box || typeof schedule === 'undefined') return;
    const key = JSON.stringify([schedule, typeof masterBrightness !== 'undefined' ? masterBrightness : 100,
      siestaState, acclimationState, seasonalState, lunarState?.enabled, cloudsState?.enabled,
      cloudsState?.depth, cloudsState?.frequency, dliCal, isMobile ? channelBrightness : null]);
    if (!force && key === lastDoseKey) return;
    lastDoseKey = key;

    const d = computeDose();
    const main = box.querySelector('.plus-dose-main');
    const sub = box.querySelector('.plus-dose-sub');
    const calBtn = box.querySelector('.plus-dose-cal');
    if (d.dli !== null) {
      main.innerHTML = `Daily light dose <strong>≈ ${fmt(d.dli)} mol/m²/day</strong>`;
      calBtn.textContent = 'New PAR reading';
    } else {
      main.innerHTML = `Daily light dose <strong>${fmt(d.outputHours)} output-hours</strong>`;
      calBtn.textContent = 'Add a PAR reading';
    }
    const parts = [`Same as ${fmt(d.peakHours)} h at today's peak`];
    if (d.cloudPct >= 0.05) parts.push(`clouds −${fmt(d.cloudPct)} %`);
    if (d.dli === null) parts.push('add a PAR reading to see mol/m²/day');
    sub.textContent = parts.join(', ');
    box.title = d.dli !== null
      ? `Estimate from your PAR reading of ${fmt(dliCal.par, 0)} µmol/m²/s at ${fmt(dliCal.ref_sum, 0)} % total output. Valid for the spot where you measured.`
      : 'Output-hours: sum of all channel percentages over the day ÷ 100. Use it to compare profiles.';
  }

  async function loadDli() {
    if (hasCap('plus_dli')) {
      try { const d = await api('GET', '/api/plus/dli'); dliCal = d && d.par ? d : null; } catch (_) { dliCal = null; }
    } else {
      try { dliCal = JSON.parse(localStorage.getItem(DLI_LOCAL_KEY) || 'null'); } catch (_) { dliCal = null; }
    }
    renderDose(true);
  }

  async function saveDli(par) {
    const refSum = currentOutputSum();
    const msg = document.querySelector('#plusDose .plus-dose-msg');
    if (!(par > 0)) { msg.textContent = 'Enter the PAR value shown by your meter.'; return; }
    if (refSum <= 0) { msg.textContent = 'The light is off right now. Take the reading while the light is on.'; return; }
    const cal = { par, ref_sum: refSum, measured_at: Date.now() };
    try {
      if (hasCap('plus_dli')) dliCal = await api('POST', '/api/plus/dli', cal);
      else { dliCal = cal; try { localStorage.setItem(DLI_LOCAL_KEY, JSON.stringify(cal)); } catch (_) {} }
      msg.textContent = `PAR reading saved (${fmt(par, 0)} µmol/m²/s at ${refSum} % total output).`;
      document.querySelector('#plusDose .plus-dose-form').hidden = true;
      renderDose(true);
    } catch (e) {
      msg.textContent = `PAR reading not saved: ${e.message}`;
    }
  }

  async function clearDli() {
    try {
      if (hasCap('plus_dli')) await api('POST', '/api/plus/dli', { par: 0 });
      else { try { localStorage.removeItem(DLI_LOCAL_KEY); } catch (_) {} }
      dliCal = null;
      document.querySelector('#plusDose .plus-dose-msg').textContent = 'PAR reading removed.';
      document.querySelector('#plusDose .plus-dose-form').hidden = true;
      renderDose(true);
    } catch (e) {
      document.querySelector('#plusDose .plus-dose-msg').textContent = `PAR reading not removed: ${e.message}`;
    }
  }

  function mountDose() {
    const box = el(`
      <div id="plusDose" class="plus-dose">
        <div class="plus-dose-row">
          <div>
            <div class="plus-dose-main">Daily light dose</div>
            <div class="plus-dose-sub"></div>
          </div>
          <button type="button" class="plus-dose-cal">Add a PAR reading</button>
        </div>
        <div class="plus-dose-form" hidden>
          <p>Measure PAR at your reference spot with the light on, then enter the value. The light's current output is saved with it.</p>
          <div class="plus-dose-inputs">
            <input type="number" inputmode="decimal" min="1" max="3000" step="1" placeholder="PAR" aria-label="PAR in µmol/m²/s">
            <span>µmol/m²/s</span>
            <button type="button" class="plus-dose-save">Save reading</button>
            <button type="button" class="plus-dose-clear">Remove reading</button>
          </div>
        </div>
        <div class="plus-dose-msg" aria-live="polite"></div>
      </div>`);
    const form = box.querySelector('.plus-dose-form');
    box.querySelector('.plus-dose-cal').addEventListener('click', () => {
      form.hidden = !form.hidden;
      box.querySelector('.plus-dose-clear').hidden = !dliCal;
      if (!form.hidden) box.querySelector('input').focus();
    });
    box.querySelector('.plus-dose-save').addEventListener('click', () =>
      saveDli(parseFloat(box.querySelector('input').value)));
    box.querySelector('input').addEventListener('keydown', e => {
      if (e.key === 'Enter') saveDli(parseFloat(e.target.value));
    });
    box.querySelector('.plus-dose-clear').addEventListener('click', clearDli);

    if (isDesktop) {
      const strip = document.getElementById('colorStrip');
      strip?.parentNode.insertBefore(box, strip.nextSibling);
    } else {
      const wrap = document.getElementById('schedChart')?.closest('.chart-wrap');
      wrap?.parentNode.insertBefore(box, wrap.nextSibling);
    }
  }

  // ── Clouds effect ──────────────────────────────────────────────────────────
  function cloudsSubText(d) {
    if (!d?.enabled) return 'Off';
    if (d.active) return `Cloud passing, light at ${d.factor ?? 100} %`;
    if (!d.daylight) return 'Waiting for the bright part of the day';
    if (d.next_in > 0) {
      const m = Math.max(1, Math.round(d.next_in / 60));
      return `Next cloud in about ${m} min`;
    }
    return 'On';
  }

  function applyCloudsUI(d) {
    cloudsState = d;
    const on = !!d?.enabled;
    const btn = document.getElementById('cloudsBtn');
    if (!btn) return;
    btn.textContent = on ? 'ON' : 'OFF';
    if (isDesktop) document.getElementById('cloudsPill')?.classList.toggle('active', on);
    else btn.className = 'fx-tog' + (on ? ' on-clouds' : '');
    document.getElementById('cloudsSub').textContent = cloudsSubText(d);
    const depth = document.getElementById('clDepth');
    const freq = document.getElementById('clFrequency');
    if (depth && document.activeElement !== depth) depth.value = d.depth ?? 30;
    if (freq && document.activeElement !== freq) freq.value = String(d.frequency ?? 2);
    renderDose();
  }

  async function postClouds(body) {
    try { applyCloudsUI(await api('POST', '/api/clouds/config', body)); }
    catch (e) { const s = document.getElementById('cloudsSub'); if (s) s.textContent = `Not saved: ${e.message}`; }
  }

  function cloudsSettingsHtml(rowClass, inputClass) {
    return `
      <div class="${rowClass}">
        <span class="plus-muted">Dim clouds by up to</span>
        <input type="number" id="clDepth" class="${inputClass}" min="10" max="70" step="5" value="30">
        <span class="plus-muted">%</span>
      </div>
      <div class="${rowClass}">
        <span class="plus-muted">Clouds</span>
        <select id="clFrequency" class="plus-select">
          <option value="1">Rare (about every 45 min)</option>
          <option value="2">Normal (about every 20 min)</option>
          <option value="3">Frequent (about every 8 min)</option>
        </select>
      </div>
      <div class="plus-hint">Clouds pass only in the bright part of the day, fade in and out over 40 s to 2.5 min, and pause during feed, maintenance and moonlight.</div>`;
  }

  function mountClouds() {
    let card;
    if (isDesktop) {
      card = el(`
        <div class="fx-row-wrap" data-fx="clouds" id="cloudsPill">
          <div class="fx-row">
            <div class="fx-info">
              <div class="fx-name">☁ Clouds</div>
              <div class="fx-sub" id="cloudsSub">Off</div>
            </div>
            <button class="fx-cog" id="cloudsCfgBtn" title="Clouds settings">⚙</button>
            <button class="fx-tog" id="cloudsBtn" title="Short random dips in brightness during the day">OFF</button>
          </div>
          <div class="fx-flyout" id="cloudsFlyout">${cloudsSettingsHtml('fx-flyout-row', 'lm-intensity')}</div>
        </div>`);
      card.querySelector('#cloudsCfgBtn').addEventListener('click', () => toggleFlyout('clouds'));
      const anchor = document.getElementById('seasonalPill');
      if (!anchor) return;
      anchor.parentNode.insertBefore(card, anchor.nextSibling);
    } else {
      card = el(`
        <div class="fx-card" id="cloudsCard">
          <div class="fx-main">
            <div class="fx-info">
              <div class="fx-name">☁ Clouds</div>
              <div class="fx-sub" id="cloudsSub">Off</div>
            </div>
            <button class="fx-tog" id="cloudsBtn">OFF</button>
          </div>
          <div class="fx-set-toggle">⚙ Settings ▾</div>
          <div class="fx-settings" id="cloudsSettings">${cloudsSettingsHtml('set-row', 'num-in')}</div>
        </div>`);
      card.querySelector('.fx-set-toggle').addEventListener('click', () => toggleFxSet('clouds'));
      const anchor = document.getElementById('seasonalBtn')?.closest('.fx-card');
      if (!anchor) return;
      anchor.parentNode.insertBefore(card, anchor.nextSibling);
    }
    card.querySelector('#cloudsBtn').addEventListener('click', () => postClouds({ enabled: !cloudsState?.enabled }));
    card.querySelector('#clDepth').addEventListener('change', e =>
      postClouds({ depth: Math.max(10, Math.min(70, parseInt(e.target.value) || 30)) }));
    card.querySelector('#clFrequency').addEventListener('change', e =>
      postClouds({ frequency: parseInt(e.target.value) || 2 }));
  }

  async function pollClouds() {
    try { applyCloudsUI(await api('GET', '/api/clouds/status')); } catch (_) {}
  }

  // ── Firmware update link (opens the /update page embedded in the firmware) ─
  function mountUpdateLink() {
    if (document.getElementById('plusUpdateLink')) return;
    if (isDesktop) {
      // Desktop: small link next to the version chip
      const chip = document.getElementById('versionChip');
      if (!chip) return;
      const link = el(`<a id="plusUpdateLink" class="plus-update-link" href="/update" title="Install a firmware update from a .k7plus file">Update</a>`);
      chip.parentNode.insertBefore(link, chip.nextSibling);
    } else {
      // Mobile: the header is full, so add a row under Backup / Restore
      const backupRow = document.querySelector('button[onclick="exportBackup()"]')?.closest('.profile-row');
      if (!backupRow) return;
      const row = el(`<div class="profile-row" style="padding-top:0">
          <a id="plusUpdateLink" class="profile-save plus-update-row" href="/update" title="Install a firmware update from a .k7plus file">Firmware update</a>
        </div>`);
      backupRow.parentNode.insertBefore(row, backupRow.nextSibling);
    }
  }

  // ── Controller name and lamp refresh (/api/plus/config) ─────────────────────
  let plusCfg = null;

  function escapeHtml(t) {
    return String(t).replace(/[&<>"]/g, c => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;' }[c]));
  }

  function showName() {
    const name = (plusCfg?.name || '').trim();
    document.title = name ? `${name} · K7 Controller` : 'K7 LED Controller';
    if (isDesktop) {
      const h1 = document.querySelector('h1');
      if (!h1) return;
      let tag = document.getElementById('plusNameTag');
      if (!tag) { tag = el('<span id="plusNameTag" class="plus-name-tag"></span>'); h1.appendChild(tag); }
      tag.textContent = name;
      tag.hidden = !name;
    } else {
      const t = document.querySelector('.hdr-title');
      if (t) t.textContent = name || 'K7 Controller';
    }
  }

  function configFormHtml() {
    return `
      <label class="plus-field"><span>Controller name</span>
        <input type="text" id="plusNameInput" maxlength="32" placeholder="e.g. Left, Right" autocomplete="off"></label>
      <label class="plus-check"><input type="checkbox" id="plusRefreshOn">
        <span>Re-send the light to the lamp every <input type="number" id="plusRefreshMin" min="1" max="60" step="1"> min</span></label>
      <div class="plus-hint">Fixes a lamp that stays stuck on an old setting. Sending the same values again changes nothing when the lamp is already right.</div>
      <div class="plus-cfg-actions"><button type="button" id="plusCfgSave" class="plus-dose-save">Save</button><span id="plusCfgMsg" class="plus-dose-msg" aria-live="polite"></span></div>`;
  }

  function fillConfigForm() {
    const n = document.getElementById('plusNameInput');
    if (!n || !plusCfg) return;
    if (document.activeElement !== n) n.value = plusCfg.name || '';
    document.getElementById('plusRefreshOn').checked = !!plusCfg.refresh;
    document.getElementById('plusRefreshMin').value = plusCfg.refresh_minutes || 5;
  }

  async function saveConfig() {
    const msg = document.getElementById('plusCfgMsg');
    const body = {
      name: document.getElementById('plusNameInput').value.trim(),
      refresh: document.getElementById('plusRefreshOn').checked,
      refresh_minutes: Math.max(1, Math.min(60, parseInt(document.getElementById('plusRefreshMin').value) || 5)),
    };
    try {
      plusCfg = await api('POST', '/api/plus/config', body);
      showName(); fillConfigForm();
      msg.textContent = 'Saved.';
    } catch (e) {
      msg.textContent = `Not saved: ${e.message}`;
    }
  }

  function mountConfig() {
    if (isDesktop) {
      // "Name" button next to the version chip opens a small panel
      const anchor = document.getElementById('plusUpdateLink') || document.getElementById('versionChip');
      if (!anchor) return;
      const btn = el(`<button type="button" id="plusCfgBtn" class="plus-update-link" aria-expanded="false" title="Controller name and lamp refresh">Name</button>`);
      anchor.parentNode.insertBefore(btn, anchor.nextSibling);
      const panel = el(`<div id="plusCfgPanel" class="plus-cfg-panel" hidden>${configFormHtml()}</div>`);
      document.body.appendChild(panel);
      btn.addEventListener('click', () => {
        panel.hidden = !panel.hidden;
        btn.setAttribute('aria-expanded', String(!panel.hidden));
        if (!panel.hidden) {
          const r = btn.getBoundingClientRect();
          panel.style.top = `${r.bottom + window.scrollY + 6}px`;
          panel.style.left = `${Math.max(8, Math.min(r.left + window.scrollX, window.innerWidth - 340))}px`;
          fillConfigForm();
          document.getElementById('plusNameInput').focus();
        }
      });
      document.addEventListener('keydown', e => { if (e.key === 'Escape' && !panel.hidden) { panel.hidden = true; btn.setAttribute('aria-expanded', 'false'); btn.focus(); } });
    } else {
      const backupRow = document.querySelector('button[onclick="exportBackup()"]')?.closest('.profile-row');
      if (!backupRow) return;
      const box = el(`<div class="plus-cfg-mobile">${configFormHtml()}</div>`);
      const after = document.getElementById('plusUpdateLink')?.closest('.profile-row') || backupRow;
      after.parentNode.insertBefore(box, after.nextSibling);
    }
    document.getElementById('plusCfgSave').addEventListener('click', saveConfig);
    document.getElementById('plusNameInput').addEventListener('keydown', e => { if (e.key === 'Enter') saveConfig(); });
    fillConfigForm();
  }

  async function loadConfig() {
    try { plusCfg = await api('GET', '/api/plus/config'); } catch (_) { return; }
    showName();
    fillConfigForm();
  }

  // ── Styles ─────────────────────────────────────────────────────────────────
  function injectStyles() {
    const css = `
      .plus-dose { margin-top: 10px; padding: 10px 12px; border: 1px solid var(--border); border-radius: 8px; font-size: 0.85rem; }
      .plus-dose-row { display: flex; align-items: center; justify-content: space-between; gap: 10px; flex-wrap: wrap; }
      .plus-dose-main strong { font-weight: 700; color: var(--text); }
      .plus-dose-sub, .plus-muted, .plus-hint, .plus-dose-msg { color: var(--muted); }
      .plus-dose-sub { font-size: 0.78rem; margin-top: 2px; }
      .plus-dose-cal, .plus-dose-save, .plus-dose-clear {
        background: var(--surface2); border: 1px solid var(--border); color: var(--text);
        border-radius: 6px; padding: 5px 10px; font: inherit; font-size: 0.8rem; cursor: pointer; }
      .plus-dose-cal:hover, .plus-dose-save:hover, .plus-dose-clear:hover { border-color: #8E7DFF; }
      .plus-dose-form p { margin: 10px 0 6px; font-size: 0.8rem; color: var(--muted); }
      .plus-dose-inputs { display: flex; align-items: center; gap: 8px; flex-wrap: wrap; }
      .plus-dose-inputs input { width: 6rem; background: var(--surface2); border: 1px solid var(--border); color: var(--text); border-radius: 6px; padding: 5px 8px; font: inherit; }
      .plus-dose-msg { font-size: 0.78rem; margin-top: 6px; }
      .plus-dose-msg:empty { display: none; }
      .plus-select { background: var(--surface2); border: 1px solid var(--border); color: var(--text); border-radius: 4px; padding: 3px 4px; font: inherit; font-size: 0.8rem; max-width: 100%; }
      .plus-hint { font-size: 0.75rem; margin: 4px 0 6px; }
      .plus-name-tag { margin-left: 10px; padding: 1px 10px; border: 1px solid #8E7DFF; border-radius: 999px; font-size: 0.6em; font-weight: 600; vertical-align: middle; white-space: nowrap; }
      .plus-cfg-panel { position: absolute; z-index: 1000; width: 330px; max-width: calc(100vw - 16px); background: var(--surface, #1e293b); border: 1px solid var(--border); border-radius: 10px; padding: 12px; box-shadow: 0 8px 24px rgba(0,0,0,.35); font-size: 0.85rem; }
      .plus-cfg-mobile { padding: 8px 0 4px; font-size: 0.85rem; }
      .plus-field { display: grid; gap: 4px; margin-bottom: 10px; color: var(--muted); }
      .plus-field input { background: var(--surface2); border: 1px solid var(--border); color: var(--text); border-radius: 6px; padding: 7px 9px; font: inherit; font-size: 0.95rem; }
      .plus-check { display: flex; gap: 8px; align-items: flex-start; color: var(--text); margin-bottom: 4px; }
      .plus-check input[type=number] { width: 3.2rem; background: var(--surface2); border: 1px solid var(--border); color: var(--text); border-radius: 4px; padding: 2px 4px; font: inherit; }
      .plus-cfg-actions { display: flex; align-items: center; gap: 10px; margin-top: 6px; }
      .plus-cfg-actions .plus-dose-msg { margin: 0; }
      .plus-field input:focus-visible, .plus-check input:focus-visible { outline: 2px solid #8E7DFF; outline-offset: 2px; }
      .plus-update-link { display: inline-flex; align-items: center; min-height: 22px; padding: 2px 8px; margin-left: 6px; border: 1px solid var(--border); border-radius: 6px; color: var(--muted); font-size: 0.74rem; text-decoration: none; white-space: nowrap; }
      .plus-update-link:hover { color: var(--text); border-color: #8E7DFF; }
      .plus-update-link:focus-visible, .plus-update-row:focus-visible { outline: 2px solid #8E7DFF; outline-offset: 2px; }
      .plus-update-row { flex: 1; text-align: center; text-decoration: none; display: block; }
      .fx-row-wrap[data-fx="clouds"].active .fx-tog { border-color: rgba(148,163,184,0.7); background: rgba(148,163,184,0.16); color: #cbd5e1; }
      .fx-row-wrap[data-fx="clouds"].active .fx-name { color: #cbd5e1; }
      .fx-tog.on-clouds { border-color: rgba(148,163,184,0.7); background: rgba(148,163,184,0.16); color: #cbd5e1; }
      [data-theme="light"] .fx-row-wrap[data-fx="clouds"].active .fx-tog,
      [data-theme="light"] .fx-row-wrap[data-fx="clouds"].active .fx-name,
      [data-theme="light"] .fx-tog.on-clouds { color: #475569; }
      .plus-dose-cal:focus-visible, .plus-dose-save:focus-visible, .plus-dose-clear:focus-visible,
      .plus-dose-inputs input:focus-visible, .plus-select:focus-visible { outline: 2px solid #8E7DFF; outline-offset: 2px; }`;
    const style = document.createElement('style');
    style.id = 'k7-plus-styles';
    style.textContent = css;
    document.head.appendChild(style);
  }

  // ── Start once the page has loaded its capabilities ────────────────────────
  let started = false;
  function start() {
    if (started) return;
    started = true;
    injectStyles();
    mountDose();
    loadDli();
    if (hasCap('plus_ota')) mountUpdateLink();
    if (hasCap('plus_config')) { mountConfig(); loadConfig(); }
    if (hasCap('clouds')) {
      mountClouds();
      pollClouds();
      setInterval(pollClouds, 10000);
    }
    setInterval(() => renderDose(false), 1500);
  }

  let tries = 0;
  (function waitForCaps() {
    if (Object.keys(caps()).length > 0 || tries++ > 20) start();
    else setTimeout(waitForCaps, 500);
  })();
})();
