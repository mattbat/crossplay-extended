#pragma once

// Mobile-friendly local setup web page served by TempestServer (Flash-resident).
// Lets the user configure Tempest credentials, station ID, label, timezone,
// update schedule, and sleep-display mode from their phone browser.

#include <Arduino.h>

namespace tempest {

static const char kSetupPageHtml[] PROGMEM = R"HTML(<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>Tempest Weather Setup</title>
<style>
  :root { color-scheme: light dark; }
  * { box-sizing: border-box; }
  body { font-family: -apple-system, BlinkMacSystemFont, "Segoe UI", Roboto, sans-serif; margin: 0; padding: 16px; max-width: 520px; margin-inline: auto; line-height: 1.45; }
  h1 { font-size: 1.35rem; margin: 0 0 4px; }
  .sub { opacity: 0.72; font-size: 0.9rem; margin: 0 0 18px; }
  .card { border: 1px solid rgba(128,128,128,0.35); border-radius: 12px; padding: 14px; margin-bottom: 14px; }
  .card h2 { font-size: 0.95rem; margin: 0 0 10px; text-transform: uppercase; letter-spacing: 0.05em; opacity: 0.8; }
  label { display: block; font-size: 0.88rem; font-weight: 600; margin: 10px 0 4px; }
  label:first-of-type { margin-top: 0; }
  input[type=text], input[type=number], input[type=password], select {
    width: 100%; padding: 10px 12px; border-radius: 8px; border: 1px solid rgba(128,128,128,0.45);
    font-size: 1rem; background: transparent; color: inherit;
  }
  .row { display: flex; gap: 10px; }
  .row > div { flex: 1; }
  .check { display: flex; align-items: center; gap: 10px; margin: 10px 0 4px; font-weight: 600; font-size: 0.92rem; cursor: pointer; }
  .check input { width: 20px; height: 20px; }
  .hint { font-size: 0.8rem; opacity: 0.7; margin-top: 3px; }
  button {
    width: 100%; padding: 13px; border: 0; border-radius: 10px; font-size: 1rem; font-weight: 700;
    background: #111; color: #fff; cursor: pointer; margin-top: 8px;
  }
  @media (prefers-color-scheme: dark) { button { background: #f2f2f2; color: #111; } }
  #msg { margin-top: 12px; padding: 10px 12px; border-radius: 8px; display: none; font-weight: 600; font-size: 0.92rem; }
  #msg.ok { display: block; border: 1px solid #2e7d32; }
  #msg.err { display: block; border: 1px solid #c62828; }
</style>
</head>
<body>
  <h1>Tempest Weather Setup</h1>
  <p class="sub">Seeed reTerminal Sticky &middot; CrossPlay Extended</p>

  <form id="f">
    <div class="card">
      <h2>Tempest Station</h2>
      <label for="token">Personal Access Token</label>
      <input id="token" name="token" type="password" autocomplete="off" placeholder="Paste token from tempestwx.com">
      <div class="hint" id="tokenHint">tempestwx.com &rarr; Settings &rarr; Data Authorizations &rarr; Create Token</div>

      <div class="row">
        <div>
          <label for="stationId">Station ID</label>
          <input id="stationId" name="stationId" type="number" min="1" required placeholder="e.g. 123456">
        </div>
        <div>
          <label for="deviceId">Device ID (optional)</label>
          <input id="deviceId" name="deviceId" type="number" min="0" placeholder="0 = auto">
        </div>
      </div>
      <div class="hint">Leave Device ID at 0 to auto-discover your Tempest sensor.</div>
    </div>

    <div class="card">
      <h2>Display &amp; Time Zone</h2>
      <label for="label">Header Location Label</label>
      <input id="label" name="label" type="text" maxlength="47" placeholder="HIGHGARDEN - STARK ST. TEMPEST">

      <label for="tzPreset">Time Zone Preset</label>
      <select id="tzPreset">
        <option value="CST6CDT,M3.2.0,M11.1.0">US Central (CST/CDT)</option>
        <option value="EST5EDT,M3.2.0,M11.1.0">US Eastern (EST/EDT)</option>
        <option value="MST7MDT,M3.2.0,M11.1.0">US Mountain (MST/MDT)</option>
        <option value="PST8PDT,M3.2.0,M11.1.0">US Pacific (PST/PDT)</option>
        <option value="MST7">US Arizona (MST, no DST)</option>
        <option value="UTC0">UTC</option>
        <option value="__custom__">Custom POSIX TZ...</option>
      </select>
      <label for="tz">POSIX TZ String</label>
      <input id="tz" name="tz" type="text" maxlength="63" required>

      <label for="orientation">Landscape Orientation</label>
      <select id="orientation" name="orientation">
        <option value="0">Landscape CCW (default)</option>
        <option value="1">Landscape CW (flipped 180&deg;)</option>
      </select>
    </div>

    <div class="card">
      <h2>Schedule &amp; Sleep Mode</h2>
      <label for="intervalMin">Update Interval</label>
      <select id="intervalMin" name="intervalMin">
        <option value="15">Every 15 minutes</option>
        <option value="30">Every 30 minutes (:00 / :30)</option>
        <option value="60">Every 60 minutes (:00)</option>
      </select>

      <label class="check"><input id="quietEnabled" type="checkbox"> Overnight pause (show summary screen)</label>
      <div class="row">
        <div>
          <label for="quietStart">Pause Start Hour (0-23)</label>
          <input id="quietStart" type="number" min="0" max="23" value="22">
        </div>
        <div>
          <label for="quietEnd">Resume Hour (0-23)</label>
          <input id="quietEnd" type="number" min="0" max="23" value="5">
        </div>
      </div>

      <label class="check"><input id="sleepDisplay" type="checkbox"> Auto-update Sleep Screen (deep-sleep timer)</label>
      <div class="hint">Wakes briefly on schedule to refresh weather on the sleep screen, then sleeps for long battery life.</div>

      <label class="check"><input id="awakeRefresh" type="checkbox"> Keep awake &amp; refresh while app is open</label>
    </div>

    <button type="submit" id="saveBtn">Save &amp; Refresh Sticky</button>
    <div id="msg"></div>
  </form>

<script>
const $ = id => document.getElementById(id);
const presets = Array.from($('tzPreset').options).map(o => o.value).filter(v => v !== '__custom__');

$('tzPreset').addEventListener('change', () => {
  if ($('tzPreset').value !== '__custom__') $('tz').value = $('tzPreset').value;
});
$('tz').addEventListener('input', () => {
  $('tzPreset').value = presets.includes($('tz').value) ? $('tz').value : '__custom__';
});

async function load() {
  try {
    const r = await fetch('/api/config', { cache: 'no-store' });
    const c = await r.json();
    $('stationId').value = c.stationId || '';
    $('deviceId').value = c.deviceId || 0;
    $('label').value = c.label || '';
    $('tz').value = c.tz || 'CST6CDT,M3.2.0,M11.1.0';
    $('tzPreset').value = presets.includes($('tz').value) ? $('tz').value : '__custom__';
    $('intervalMin').value = String(c.intervalMin || 30);
    $('quietEnabled').checked = !!c.quietEnabled;
    $('quietStart').value = c.quietStart ?? 22;
    $('quietEnd').value = c.quietEnd ?? 5;
    $('sleepDisplay').checked = !!c.sleepDisplay;
    $('awakeRefresh').checked = !!c.awakeRefresh;
    $('orientation').value = String(c.orientation || 0);
    if (c.hasToken) {
      $('token').placeholder = 'Saved (leave blank to keep current token)';
      $('tokenHint').textContent = 'A token is already saved on your Sticky. Leave blank to keep it.';
    }
  } catch (e) {
    showMsg('Could not load current settings.', true);
  }
}

function showMsg(text, isErr) {
  const m = $('msg');
  m.textContent = text;
  m.className = isErr ? 'err' : 'ok';
}

$('f').addEventListener('submit', async (ev) => {
  ev.preventDefault();
  $('saveBtn').disabled = true;
  showMsg('Saving...', false);
  const body = new URLSearchParams();
  body.set('token', $('token').value.trim());
  body.set('stationId', $('stationId').value.trim());
  body.set('deviceId', $('deviceId').value.trim() || '0');
  body.set('label', $('label').value.trim());
  body.set('tz', $('tz').value.trim());
  body.set('intervalMin', $('intervalMin').value);
  body.set('quietEnabled', $('quietEnabled').checked ? '1' : '0');
  body.set('quietStart', $('quietStart').value);
  body.set('quietEnd', $('quietEnd').value);
  body.set('sleepDisplay', $('sleepDisplay').checked ? '1' : '0');
  body.set('awakeRefresh', $('awakeRefresh').checked ? '1' : '0');
  body.set('orientation', $('orientation').value);
  try {
    const r = await fetch('/api/config', { method: 'POST', body });
    const txt = await r.text();
    if (!r.ok) { showMsg(txt || 'Save failed.', true); $('saveBtn').disabled = false; return; }
    showMsg('Saved! Your Sticky is refreshing Tempest weather now.', false);
  } catch (e) {
    showMsg('Connection lost while saving.', true);
    $('saveBtn').disabled = false;
  }
});

load();
</script>
</body>
</html>)HTML";

}  // namespace tempest
