#pragma once

// Mobile-first photo uploader web page served directly from the Sticky over
// plain HTTP on the local Wi-Fi network. Keeps all image resizing, cropping,
// auto-contrast, 4-level grayscale Atkinson dithering, and BMP encoding on the
// phone so 12-48 MP camera roll photos work instantaneously without taxing the
// ESP32 or leaving your home network.

namespace photoframe {

static constexpr char kUploadPageHtml[] = R"HTML(<!doctype html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1,viewport-fit=cover">
<title>Sticky Photo Frame</title>
<style>
:root{--ink:#111;--paper:#f7f6f2;--card:#fff;--muted:#666;--line:#111}
*{box-sizing:border-box}
body{margin:0;background:var(--paper);color:var(--ink);font:16px/1.4 -apple-system,BlinkMacSystemFont,"Segoe UI",Roboto,sans-serif;-webkit-text-size-adjust:100%}
header{background:var(--ink);color:var(--paper);padding:14px 18px;display:flex;justify-content:space-between;align-items:center}
header h1{margin:0;font-size:17px;letter-spacing:.06em;text-transform:uppercase}
header span{font-size:12px;opacity:.75}
main{padding:16px;max-width:560px;margin:0 auto;display:flex;flex-direction:column;gap:14px}
.card{background:var(--card);border:2px solid var(--line);padding:14px}
.label{font-size:12px;font-weight:700;text-transform:uppercase;letter-spacing:.05em;color:var(--muted);margin:0 0 8px}
.row{display:flex;gap:8px;align-items:center;flex-wrap:wrap}
.row>*{flex:1}
select,input[type=text]{width:100%;padding:10px 12px;border:2px solid var(--line);background:#fff;color:var(--ink);font:inherit}
.btn{display:block;width:100%;padding:14px 12px;border:2px solid var(--line);background:var(--ink);color:#fff;font:inherit;font-weight:700;text-align:center;cursor:pointer;text-decoration:none}
.btn.alt{background:#fff;color:var(--ink)}
.btn.sm{padding:9px 10px;font-size:14px;width:auto;flex:0 0 auto}
.btn[disabled]{opacity:.4;cursor:default}
.seg{display:flex;gap:6px;margin-bottom:8px}
.seg button{flex:1;padding:9px 6px;border:2px solid var(--line);background:#fff;color:var(--ink);font:14px/1.2 inherit;font-weight:700;cursor:pointer}
.seg button[aria-pressed=true]{background:var(--ink);color:#fff}
input[type=file]{display:none}
.stage{display:none;flex-direction:column;align-items:center;gap:10px;margin:10px 0}
#preview{border:2px solid var(--line);max-width:100%;max-height:360px;height:auto;width:auto;background:#fff;image-rendering:pixelated}
.nav{display:flex;gap:8px;align-items:center;justify-content:center;width:100%}
.nav span{font-size:14px;font-weight:700;min-width:90px;text-align:center}
.check{display:flex;align-items:center;gap:8px;font-size:14px;margin:10px 0 12px;cursor:pointer}
.check input{width:18px;height:18px;accent-color:var(--ink)}
#msg{margin:10px 0 0;min-height:1.3em;font-weight:700;font-size:14px}
.dim{color:var(--muted);font-weight:400}
.bar{height:8px;background:#e3e1da;border:1px solid var(--line);margin-top:8px;display:none}
.bar>div{height:100%;width:0;background:var(--ink);transition:width .15s}
.list{display:flex;flex-direction:column;gap:6px}
.item{display:flex;align-items:center;justify-content:space-between;gap:8px;padding:8px 10px;border:1px solid #ccc;background:#faf9f5}
.item.active{border:2px solid var(--ink);background:#fff;font-weight:700}
.item .name{overflow:hidden;text-overflow:ellipsis;white-space:nowrap;font-size:14px;flex:1}
.item button{padding:6px 10px;border:2px solid var(--line);background:#fff;color:var(--ink);font:13px/1 inherit;font-weight:700;cursor:pointer}
.item button.del{border-color:#900;color:#900}
</style>
</head>
<body>
<header>
  <h1>Photo Frame</h1>
  <span id="space">Connected</span>
</header>
<main>
  <div class="card">
    <div class="label">Album / Folder</div>
    <div class="row">
      <select id="folder"></select>
      <button id="newFolder" class="btn alt sm" type="button">+ New</button>
    </div>
  </div>

  <div class="card">
    <div class="label">Send Photos from Phone</div>
    <label class="btn" for="pick">Choose Photo(s)</label>
    <input id="pick" type="file" accept="image/*" multiple>

    <div class="stage" id="stage">
      <canvas id="preview"></canvas>
      <div class="nav" id="batchNav" hidden>
        <button class="btn alt sm" id="prevImg" type="button">&larr;</button>
        <span id="batchCount">1 / 1</span>
        <button class="btn alt sm" id="nextImg" type="button">&rarr;</button>
      </div>
      <div class="seg" style="width:100%">
        <button id="oriPort" aria-pressed="true" type="button">Portrait</button>
        <button id="oriLand" aria-pressed="false" type="button">Landscape</button>
        <button id="rotBtn" type="button">Rotate 90&deg;</button>
      </div>
      <div class="seg" style="width:100%">
        <button id="fitFill" aria-pressed="true" type="button">Fill</button>
        <button id="fitContain" aria-pressed="false" type="button">Fit</button>
        <button id="qGray" aria-pressed="true" type="button">4-Gray</button>
        <button id="qBw" aria-pressed="false" type="button">1-Bit</button>
      </div>
      <div class="seg" style="width:100%">
        <button id="autoCon" aria-pressed="true" type="button">Auto Contrast</button>
      </div>
    </div>

    <label class="check"><input id="pinNow" type="checkbox" checked> Show uploaded photo on Sticky right away</label>
    <button id="send" class="btn" type="button" disabled>Send to Sticky</button>
    <div class="bar" id="bar"><div id="barFill"></div></div>
    <div id="msg" class="dim">Pick one or more photos from your camera roll. Converted right on your phone for crisp e-ink.</div>
  </div>

  <div class="card">
    <div class="label">Photos in This Folder (<span id="photoCount">0</span>)</div>
    <div id="photoList" class="list"><div class="dim">Loading...</div></div>
  </div>
</main>
<script>
const W = 480, H = 800;
const $ = id => document.getElementById(id);
const folderSel = $("folder"), pick = $("pick"), stage = $("stage"), preview = $("preview");
const sendBtn = $("send"), msg = $("msg"), bar = $("bar"), barFill = $("barFill");
const batchNav = $("batchNav"), batchCount = $("batchCount"), photoList = $("photoList");

let files = [], idx = 0, curBitmap = null;
let landscape = false, extraRot = 0, fillMode = true, useGray4 = true, autoContrast = true;
let activeFolder = "", activePhoto = "";

const say = (t, dim) => { msg.textContent = t; msg.className = dim ? "dim" : ""; };
const press = (id, on) => $(id).setAttribute("aria-pressed", on ? "true" : "false");

function rgbaToGray(rgba, count) {
  const g = new Uint8Array(count);
  for (let i = 0; i < count; i++) {
    const p = i * 4;
    g[i] = (rgba[p] * 77 + rgba[p + 1] * 150 + rgba[p + 2] * 29) >> 8;
  }
  if (!autoContrast) return g;
  const hist = new Uint32Array(256);
  for (let i = 0; i < count; i++) hist[g[i]]++;
  const loCut = (count * 2) / 100, hiCut = (count * 98) / 100;
  let acc = 0, lo = 0, hi = 255;
  for (let v = 0; v < 256; v++) { acc += hist[v]; if (acc >= loCut) { lo = v; break; } }
  acc = 0;
  for (let v = 0; v < 256; v++) { acc += hist[v]; if (acc >= hiCut) { hi = v; break; } }
  const span = hi - lo;
  if (span > 16 && span < 245) {
    for (let i = 0; i < count; i++) {
      let v = ((g[i] - lo) * 255) / span;
      g[i] = v < 0 ? 0 : (v > 255 ? 255 : v | 0);
    }
  }
  return g;
}

// 4-level Atkinson error diffusion -> values 0, 1, 2, 3 (black, dark gray, light gray, white)
function ditherGray4(gray, w, h) {
  const buf = new Int16Array(gray);
  const out = new Uint8Array(w * h);
  for (let y = 0; y < h; y++) {
    for (let x = 0; x < w; x++) {
      const i = y * w + x;
      const old = buf[i];
      let q = Math.round(old / 85);
      if (q < 0) q = 0; else if (q > 3) q = 3;
      out[i] = q;
      const err = (old - q * 85) >> 3; // Atkinson 1/8 to 6 neighbors
      if (x + 1 < w) buf[i + 1] += err;
      if (x + 2 < w) buf[i + 2] += err;
      if (y + 1 < h) {
        if (x > 0) buf[i + w - 1] += err;
        buf[i + w] += err;
        if (x + 1 < w) buf[i + w + 1] += err;
      }
      if (y + 2 < h) buf[i + w * 2] += err;
    }
  }
  return out;
}

function ditherBw1(gray, w, h) {
  const buf = new Int16Array(gray);
  const out = new Uint8Array(w * h);
  for (let y = 0; y < h; y++) {
    for (let x = 0; x < w; x++) {
      const i = y * w + x;
      const old = buf[i];
      const white = old >= 128 ? 1 : 0;
      out[i] = white;
      const err = old - (white ? 255 : 0);
      if (x + 1 < w) buf[i + 1] += (err * 7) >> 4;
      if (y + 1 < h) {
        if (x > 0) buf[i + w - 1] += (err * 3) >> 4;
        buf[i + w] += (err * 5) >> 4;
        if (x + 1 < w) buf[i + w + 1] += (err * 1) >> 4;
      }
    }
  }
  return out;
}

// Native 2bpp 4-level grayscale BMP matching CrossPlay Bitmap.cpp (96,070 bytes for 480x800).
function encodeBmp2bit(levels, w, h) {
  const rowBytes = ((w * 2 + 31) >> 5) << 2;
  const dataSize = rowBytes * h;
  const offBits = 14 + 40 + 16;
  const size = offBits + dataSize;
  const out = new Uint8Array(size);
  const dv = new DataView(out.buffer);
  out[0] = 0x42; out[1] = 0x4d;
  dv.setUint32(2, size, true);
  dv.setUint32(10, offBits, true);
  dv.setUint32(14, 40, true);
  dv.setInt32(18, w, true);
  dv.setInt32(22, h, true);
  dv.setUint16(26, 1, true);
  dv.setUint16(28, 2, true);
  dv.setUint32(30, 0, true);
  dv.setUint32(34, dataSize, true);
  dv.setInt32(38, 2835, true);
  dv.setInt32(42, 2835, true);
  dv.setUint32(46, 4, true);
  dv.setUint32(50, 4, true);
  const pal = [0, 85, 170, 255];
  for (let i = 0; i < 4; i++) {
    const o = 54 + i * 4;
    out[o] = out[o + 1] = out[o + 2] = pal[i]; out[o + 3] = 0;
  }
  for (let y = 0; y < h; y++) {
    const srcRow = (h - 1 - y) * w;
    let p = offBits + y * rowBytes;
    for (let x = 0; x < w; x += 4) {
      let b = 0;
      for (let k = 0; k < 4; k++) {
        if (x + k < w) b |= (levels[srcRow + x + k] & 3) << (6 - k * 2);
      }
      out[p++] = b;
    }
  }
  return out;
}

function encodeBmp1bit(bits, w, h) {
  const rowBytes = ((w + 31) >> 5) << 2;
  const dataSize = rowBytes * h;
  const offBits = 14 + 40 + 8;
  const size = offBits + dataSize;
  const out = new Uint8Array(size);
  const dv = new DataView(out.buffer);
  out[0] = 0x42; out[1] = 0x4d;
  dv.setUint32(2, size, true);
  dv.setUint32(10, offBits, true);
  dv.setUint32(14, 40, true);
  dv.setInt32(18, w, true);
  dv.setInt32(22, h, true);
  dv.setUint16(26, 1, true);
  dv.setUint16(28, 1, true);
  dv.setUint32(30, 0, true);
  dv.setUint32(34, dataSize, true);
  dv.setInt32(38, 2835, true);
  dv.setInt32(42, 2835, true);
  dv.setUint32(46, 2, true);
  dv.setUint32(50, 2, true);
  out[58] = out[59] = out[60] = 255;
  for (let y = 0; y < h; y++) {
    const srcRow = (h - 1 - y) * w;
    let p = offBits + y * rowBytes;
    for (let x = 0; x < w; x += 8) {
      let b = 0;
      for (let k = 0; k < 8; k++) {
        if (x + k < w && bits[srcRow + x + k]) b |= 0x80 >> k;
      }
      out[p++] = b;
    }
  }
  return out;
}

function drawBitmapToCanvas(bmpImg, cw, ch, rotDeg) {
  const c = document.createElement("canvas");
  c.width = cw; c.height = ch;
  const ctx = c.getContext("2d", { willReadFrequently: true });
  ctx.fillStyle = "#fff";
  ctx.fillRect(0, 0, cw, ch);
  const swap = (rotDeg % 180) !== 0;
  const srcW = swap ? bmpImg.height : bmpImg.width;
  const srcH = swap ? bmpImg.width : bmpImg.height;
  const s = fillMode ? Math.max(cw / srcW, ch / srcH) : Math.min(cw / srcW, ch / srcH);
  ctx.save();
  ctx.translate(cw / 2, ch / 2);
  ctx.rotate((rotDeg * Math.PI) / 180);
  ctx.drawImage(bmpImg, -(bmpImg.width * s) / 2, -(bmpImg.height * s) / 2, bmpImg.width * s, bmpImg.height * s);
  ctx.restore();
  return ctx.getImageData(0, 0, cw, ch);
}

function renderPreview() {
  if (!curBitmap) return;
  const cw = landscape ? H : W, ch = landscape ? W : H;
  const imgData = drawBitmapToCanvas(curBitmap, cw, ch, extraRot);
  const gray = rgbaToGray(imgData.data, cw * ch);
  preview.width = cw; preview.height = ch;
  const pctx = preview.getContext("2d");
  const out = pctx.createImageData(cw, ch);
  if (useGray4) {
    const q = ditherGray4(gray, cw, ch);
    const pal = [0, 85, 170, 255];
    for (let i = 0; i < cw * ch; i++) {
      const v = pal[q[i]], p = i * 4;
      out.data[p] = out.data[p + 1] = out.data[p + 2] = v; out.data[p + 3] = 255;
    }
  } else {
    const b = ditherBw1(gray, cw, ch);
    for (let i = 0; i < cw * ch; i++) {
      const v = b[i] ? 255 : 0, p = i * 4;
      out.data[p] = out.data[p + 1] = out.data[p + 2] = v; out.data[p + 3] = 255;
    }
  }
  pctx.putImageData(out, 0, 0);
  stage.style.display = "flex";
  batchNav.hidden = files.length <= 1;
  batchCount.textContent = (idx + 1) + " / " + files.length;
  sendBtn.disabled = false;
  sendBtn.textContent = files.length > 1 ? ("Send " + files.length + " Photos to Sticky") : "Send to Sticky";
}

function encodeForSticky(bmpImg) {
  // Always output 480x800 physical panel pixels so both Sleep Screen and Viewer
  // display full-bleed 1:1 with zero scaling. Landscape rotates 90 deg CCW into
  // the panel buffer so holding the Sticky horizontally shows it right-side-up.
  const totalRot = (extraRot + (landscape ? 270 : 0)) % 360;
  const imgData = drawBitmapToCanvas(bmpImg, W, H, totalRot);
  const gray = rgbaToGray(imgData.data, W * H);
  return useGray4 ? encodeBmp2bit(ditherGray4(gray, W, H), W, H)
                  : encodeBmp1bit(ditherBw1(gray, W, H), W, H);
}

async function loadPreviewAt(i) {
  if (!files.length) return;
  idx = (i + files.length) % files.length;
  say("Preparing preview...", true);
  try {
    if (curBitmap && curBitmap.close) curBitmap.close();
    curBitmap = await createImageBitmap(files[idx]);
    // Auto-detect orientation for single-photo picks when user hasn't rotated manually
    if (files.length === 1 && extraRot === 0) {
      landscape = curBitmap.width > curBitmap.height;
      press("oriPort", !landscape); press("oriLand", landscape);
    }
    renderPreview();
    say("");
  } catch (e) {
    say("Could not decode that image.");
  }
}

pick.addEventListener("change", () => {
  files = Array.from(pick.files || []);
  extraRot = 0;
  if (!files.length) return;
  loadPreviewAt(0);
});

$("prevImg").onclick = () => loadPreviewAt(idx - 1);
$("nextImg").onclick = () => loadPreviewAt(idx + 1);
$("oriPort").onclick = () => { landscape = false; press("oriPort", true); press("oriLand", false); renderPreview(); };
$("oriLand").onclick = () => { landscape = true; press("oriPort", false); press("oriLand", true); renderPreview(); };
$("rotBtn").onclick = () => { extraRot = (extraRot + 90) % 360; renderPreview(); };
$("fitFill").onclick = () => { fillMode = true; press("fitFill", true); press("fitContain", false); renderPreview(); };
$("fitContain").onclick = () => { fillMode = false; press("fitFill", false); press("fitContain", true); renderPreview(); };
$("qGray").onclick = () => { useGray4 = true; press("qGray", true); press("qBw", false); renderPreview(); };
$("qBw").onclick = () => { useGray4 = false; press("qGray", false); press("qBw", true); renderPreview(); };
$("autoCon").onclick = () => { autoContrast = !autoContrast; press("autoCon", autoContrast); renderPreview(); };

async function refreshState(wantFolder) {
  try {
    const q = wantFolder !== undefined ? ("?folder=" + encodeURIComponent(wantFolder)) : "";
    const r = await fetch("/api/state" + q);
    if (!r.ok) return;
    const d = await r.json();
    activeFolder = d.folder || "";
    activePhoto = d.active || "";
    if (typeof d.freeMB === "number") $("space").textContent = d.freeMB + " MB free";

    folderSel.innerHTML = "";
    const rootOpt = document.createElement("option");
    rootOpt.value = ""; rootOpt.textContent = "All Photos (/photos)";
    folderSel.appendChild(rootOpt);
    (d.folders || []).forEach(f => {
      const o = document.createElement("option");
      o.value = f; o.textContent = f;
      folderSel.appendChild(o);
    });
    folderSel.value = activeFolder;

    const list = d.photos || [];
    $("photoCount").textContent = String(list.length);
    photoList.innerHTML = "";
    if (!list.length) {
      const empty = document.createElement("div");
      empty.className = "dim"; empty.textContent = "No photos in this folder yet.";
      photoList.appendChild(empty);
      return;
    }
    list.forEach(name => {
      const row = document.createElement("div");
      row.className = "item" + (name === activePhoto ? " active" : "");
      const span = document.createElement("span");
      span.className = "name"; span.textContent = name;
      const showBtn = document.createElement("button");
      showBtn.textContent = name === activePhoto ? "Shown" : "Show";
      showBtn.onclick = async () => {
        await fetch("/api/pin?folder=" + encodeURIComponent(activeFolder) + "&file=" + encodeURIComponent(name), { method: "POST" });
        refreshState(activeFolder);
      };
      const delBtn = document.createElement("button");
      delBtn.className = "del"; delBtn.textContent = "Del";
      delBtn.onclick = async () => {
        if (!confirm("Delete " + name + "?")) return;
        await fetch("/api/delete?folder=" + encodeURIComponent(activeFolder) + "&file=" + encodeURIComponent(name), { method: "POST" });
        refreshState(activeFolder);
      };
      row.append(span, showBtn, delBtn);
      photoList.appendChild(row);
    });
  } catch (e) {}
}

folderSel.onchange = () => refreshState(folderSel.value);

$("newFolder").onclick = async () => {
  const name = prompt("New folder name (letters, numbers, spaces):");
  if (!name || !name.trim()) return;
  const r = await fetch("/api/folder?name=" + encodeURIComponent(name.trim()), { method: "POST" });
  const t = (await r.text()).trim();
  if (r.ok) {
    say("Created folder: " + t, true);
    refreshState(t);
  } else {
    say(t || "Could not create folder.");
  }
};

sendBtn.onclick = async () => {
  if (!files.length) return;
  sendBtn.disabled = true;
  bar.style.display = "block";
  barFill.style.width = "0%";
  const targetFolder = folderSel.value;
  const pinLast = $("pinNow").checked;
  let sent = 0;
  try {
    for (let i = 0; i < files.length; i++) {
      say("Converting & sending " + (i + 1) + " of " + files.length + "...", true);
      const bmpImg = await createImageBitmap(files[i]);
      const payload = encodeForSticky(bmpImg);
      if (bmpImg.close) bmpImg.close();
      const pin = (pinLast && i === files.length - 1) ? "1" : "0";
      const url = "/api/upload?folder=" + encodeURIComponent(targetFolder) + "&pin=" + pin;
      const r = await fetch(url, { method: "PUT", body: payload });
      const t = (await r.text()).trim();
      if (!r.ok) {
        say(t || ("Upload failed on photo " + (i + 1)));
        sendBtn.disabled = false;
        return;
      }
      sent++;
      barFill.style.width = Math.round((sent / files.length) * 100) + "%";
    }
    say("Done! Sent " + sent + (sent === 1 ? " photo" : " photos") + " to your Sticky.");
    pick.value = "";
    files = [];
    stage.style.display = "none";
    await refreshState(targetFolder);
  } catch (e) {
    say("Lost connection to Sticky. Keep the QR screen open while uploading.");
    sendBtn.disabled = false;
  }
};

refreshState();
</script>
</body>
</html>
)HTML";

}  // namespace photoframe
