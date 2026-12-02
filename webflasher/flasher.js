import { ESPLoader, Transport } from './vendor/esptool-js.bundle.js';

const APP_USB_FILTER  = { usbVendorId: 0x303A, usbProductId: 0x0002 }; // Running MeowKit TinyUSB CDC
const BOOT_USB_FILTER = { usbVendorId: 0x303A, usbProductId: 0x1001 }; // ESP32-S3 ROM USB Serial/JTAG
const ESPRESSIF_VID   = { usbVendorId: 0x303A };

const el = {
    statusDot:    document.getElementById('status-dot'),
    statusText:   document.getElementById('hud-status-text'),
    browserAlert: document.getElementById('browser-alert'),
    step1:        document.getElementById('step-1'),
    step2:        document.getElementById('step-2'),
    step3:        document.getElementById('step-3'),
    fwSelect:     document.getElementById('fw-select'),
    baudSelect:   document.getElementById('baud-select'),
    fwMeta:       document.getElementById('fw-meta'),
    dropzone:     document.getElementById('dropzone'),
    fileInput:    document.getElementById('custom-file-input'),
    fileName:     document.getElementById('custom-file-name'),
    eraseAll:     document.getElementById('erase-all-cb'),
    btnBoot:      document.getElementById('btn-bootloader'),
    btnFlash:     document.getElementById('btn-flash'),
    progressLbl:  document.getElementById('progress-label'),
    progressPct:  document.getElementById('progress-pct'),
    progressFill: document.getElementById('progress-fill'),
    chipBadge:    document.getElementById('chip-badge'),
    log:          document.getElementById('terminal-log'),
    btnCopyLog:   document.getElementById('btn-copy-log'),
    btnClearLog:  document.getElementById('btn-clear-log'),
};

let manifest = { releases: [] };
let customFile = null;
let busy = false;

/* ── Logging & UI Helpers ─────────────────────────────────────────── */
function ts() {
    const d = new Date();
    return d.toTimeString().slice(0, 8);
}

function logLine(text, cls = '') {
    const span = document.createElement('div');
    if (cls) span.className = cls;
    span.textContent = `[${ts()}] ${text}`;
    el.log.appendChild(span);
    el.log.scrollTop = el.log.scrollHeight;
}

function setStatus(text, isErr = false) {
    el.statusText.textContent = text;
    el.statusText.className = isErr ? 'text-red' : 'text-green';
    el.statusDot.classList.toggle('err', isErr);
}

function setProgress(pct, label, isErr = false) {
    const clamped = Math.max(0, Math.min(100, Math.round(pct)));
    el.progressFill.style.width = `${clamped}%`;
    el.progressFill.classList.toggle('err', isErr);
    el.progressPct.textContent = `${clamped}%`;
    if (label) el.progressLbl.textContent = label;
}

function setStepState(activeStep) {
    [el.step1, el.step2, el.step3].forEach((node, i) => {
        const n = i + 1;
        node.classList.remove('active', 'done');
        if (n < activeStep) node.classList.add('done');
        else if (n === activeStep) node.classList.add('active');
    });
}

function setBusy(state) {
    busy = state;
    const unsupported = !('serial' in navigator);
    el.btnBoot.disabled = state || unsupported;
    el.btnFlash.disabled = state || unsupported;
    el.fwSelect.disabled = state;
    el.baudSelect.disabled = state;
    el.eraseAll.disabled = state;
}

function sleep(ms) {
    return new Promise((r) => setTimeout(r, ms));
}

function formatBytes(bytes) {
    if (!bytes) return '0 B';
    if (bytes >= 1024 * 1024) return `${(bytes / (1024 * 1024)).toFixed(2)} MB`;
    return `${(bytes / 1024).toFixed(1)} KB`;
}

// Chunked Uint8Array -> binary string conversion (safe for 8+ MB images)
function uint8ToBinaryString(u8) {
    const CHUNK = 0x8000;
    const parts = [];
    for (let i = 0; i < u8.length; i += CHUNK) {
        parts.push(String.fromCharCode.apply(null, u8.subarray(i, i + CHUNK)));
    }
    return parts.join('');
}

async function sha256Hex(buffer) {
    const hash = await crypto.subtle.digest('SHA-256', buffer);
    return Array.from(new Uint8Array(hash))
        .map((b) => b.toString(16).padStart(2, '0'))
        .join('');
}

/* ── Method Tabs ──────────────────────────────────────────────────── */
document.querySelectorAll('.tab-btn').forEach((btn) => {
    btn.addEventListener('click', () => {
        document.querySelectorAll('.tab-btn').forEach((b) => b.classList.remove('active'));
        document.querySelectorAll('.method-panel').forEach((p) => p.classList.remove('active'));
        btn.classList.add('active');
        document.getElementById(`panel-${btn.dataset.tab}`).classList.add('active');
    });
});

/* ── Load Firmware Manifest ───────────────────────────────────────── */
async function loadManifest() {
    try {
        const res = await fetch('./firmware/manifest.json', { cache: 'no-store' });
        if (!res.ok) throw new Error(`HTTP ${res.status}`);
        manifest = await res.json();
    } catch (err) {
        logLine(`Could not load firmware/manifest.json (${err.message}). Custom .bin mode available.`, 'log-warn');
        manifest = { releases: [] };
    }

    el.fwSelect.innerHTML = '';
    for (const rel of manifest.releases || []) {
        const opt = document.createElement('option');
        opt.value = rel.id;
        opt.textContent = `${rel.name} (${rel.version})`;
        el.fwSelect.appendChild(opt);
    }

    const customOpt = document.createElement('option');
    customOpt.value = '__custom__';
    customOpt.textContent = 'Custom Local .bin File (Upload from PC)...';
    el.fwSelect.appendChild(customOpt);

    updateFirmwareMeta();
}

function getSelectedRelease() {
    return (manifest.releases || []).find((r) => r.id === el.fwSelect.value) || null;
}

function updateFirmwareMeta() {
    const isCustom = el.fwSelect.value === '__custom__';
    el.dropzone.classList.toggle('visible', isCustom);

    if (isCustom) {
        el.fwMeta.innerHTML = `<span class="text-orange">CUSTOM LOCAL IMAGE:</span> Drop a merged ESP32-S3 <code>.bin</code> (flash at <code>0x0000</code>) or an app-only PlatformIO <code>firmware.bin</code> (flash at <code>0x10000</code>).`;
        return;
    }

    const rel = getSelectedRelease();
    if (!rel) {
        el.fwMeta.innerHTML = `<span class="text-red">No hosted firmware images found in manifest.json.</span> Switch to <strong>Custom Local .bin File</strong> above or run <code>tools/export_webflasher_bin.ps1</code>.`;
        return;
    }

    const shaShort = rel.sha256 ? `${rel.sha256.slice(0, 16)}...` : 'unverified';
    el.fwMeta.innerHTML = `
        <div><strong class="text-cyan">${rel.name}</strong> · <span class="text-green">${rel.version}</span> · Built ${rel.date || 'unknown'}</div>
        <div class="text-muted" style="margin-top:4px;">${rel.notes || ''}</div>
        <div style="margin-top:5px;font-size:0.76rem;" class="text-muted">
            SIZE: <strong class="text-white">${formatBytes(rel.size)}</strong> ·
            OFFSET: <strong class="text-yellow">${rel.offset || '0x0'}</strong> ·
            SHA-256: <code>${shaShort}</code>
        </div>`;
}

el.fwSelect.addEventListener('change', updateFirmwareMeta);

/* ── Custom File Picker / Drag & Drop ─────────────────────────────── */
function handleCustomFile(file) {
    if (!file || !file.name.toLowerCase().endsWith('.bin')) {
        logLine('Please select a valid .bin firmware image.', 'log-err');
        return;
    }
    customFile = file;
    el.fileName.textContent = `Loaded: ${file.name} (${formatBytes(file.size)})`;
    el.fileName.className = 'text-green';
    // Smart default: if filename contains "merged" or "full", use 0x0; if "firmware.bin", use 0x10000
    const lower = file.name.toLowerCase();
    const targetVal = (lower.includes('merged') || lower.includes('full')) ? '0x0' : '0x10000';
    const radio = document.querySelector(`input[name="custom-offset"][value="${targetVal}"]`);
    if (radio) radio.checked = true;
    logLine(`Custom binary ready: ${file.name} (${formatBytes(file.size)}) @ ${targetVal}`, 'log-info');
}

el.dropzone.addEventListener('click', () => el.fileInput.click());
el.fileInput.addEventListener('change', (e) => handleCustomFile(e.target.files[0]));
el.dropzone.addEventListener('dragover', (e) => { e.preventDefault(); el.dropzone.classList.add('dragover'); });
el.dropzone.addEventListener('dragleave', () => el.dropzone.classList.remove('dragover'));
el.dropzone.addEventListener('drop', (e) => {
    e.preventDefault();
    el.dropzone.classList.remove('dragover');
    handleCustomFile(e.dataTransfer.files[0]);
});

/* ── STEP 1: 1200 bps Automatic Bootloader Trigger ────────────────── */
async function enterBootloaderMode() {
    if (busy) return;
    setBusy(true);
    setStatus('REQUESTING DOWNLOAD MODE...', false);
    setProgress(5, 'STEP 1 // SELECT RUNNING MEOWKIT PORT (303A:0002)');

    let port = null;
    try {
        port = await navigator.serial.requestPort({
            filters: [APP_USB_FILTER, BOOT_USB_FILTER, ESPRESSIF_VID],
        });
        const info = port.getInfo();
        const vid = info.usbVendorId ? info.usbVendorId.toString(16).padStart(4, '0').toUpperCase() : '????';
        const pid = info.usbProductId ? info.usbProductId.toString(16).padStart(4, '0').toUpperCase() : '????';
        logLine(`Selected port VID:PID = ${vid}:${pid}`, 'log-info');

        if (info.usbVendorId === 0x303A && info.usbProductId === 0x1001) {
            logLine('Device is ALREADY in ESP32-S3 ROM Download Mode (303A:1001)! Proceed directly to STEP 2.', 'log-ok');
            setStepState(2);
            setProgress(15, 'READY // CLICK STEP 2 TO FLASH');
            setStatus('ROM DOWNLOADER READY', false);
            setBusy(false);
            return;
        }

        logLine('Sending 1200 bps CDC bootloader request (matches native_usb_upload.py)...', 'log-info');
        // Touch at 1200 bps without asserting DTR/RTS
        await port.open({ baudRate: 1200 });
        try {
            await port.setSignals({ dataTerminalReady: false, requestToSend: false });
        } catch (_) { /* ignore if host rejects line signal change during detach */ }
        await sleep(250);
        try { await port.close(); } catch (_) { /* detach often closes port automatically */ }

        logLine('1200 bps signal sent! Waiting 2s for ESP32-S3 ROM port (303A:1001)...', 'log-ok');
        await sleep(1800);
        logLine('MeowKit screen should now be BLACK. Click [STEP 2: CONNECT & FLASH] and pick 303A:1001.', 'log-ok');
        setStepState(2);
        setProgress(20, 'DOWNLOAD MODE ACTIVE // CLICK STEP 2 TO FLASH');
        setStatus('READY FOR STEP 2 (FLASH)', false);
    } catch (err) {
        if (err && err.name === 'NotFoundError') {
            logLine('Port selection cancelled by user.', 'log-warn');
            setProgress(0, 'CANCELLED // READY');
            setStatus('WEB SERIAL READY // STANDBY', false);
        } else {
            logLine(`1200 bps trigger error: ${err.message || err}`, 'log-err');
            logLine('TIP: Close any Serial Monitor / PC Monitor, or use Method B (Hold BOOT + plug USB-C).', 'log-warn');
            setProgress(0, 'STEP 1 FAILED // TRY METHOD B (BOOT BUTTON)', true);
            setStatus('BOOTLOADER HANDOFF FAILED', true);
        }
    } finally {
        if (port && port.readable) {
            try { await port.close(); } catch (_) {}
        }
        setBusy(false);
    }
}

/* ── Fetch or Read Selected Firmware Bytes ────────────────────────── */
async function loadFirmwarePayload() {
    if (el.fwSelect.value === '__custom__') {
        if (!customFile) throw new Error('Select or drop a local .bin file first.');
        const offsetStr = document.querySelector('input[name="custom-offset"]:checked')?.value || '0x0';
        const address = parseInt(offsetStr, 16);
        setProgress(10, `READING LOCAL FILE ${customFile.name}...`);
        const buf = await customFile.arrayBuffer();
        return [{ address, bytes: new Uint8Array(buf), name: customFile.name }];
    }

    const rel = getSelectedRelease();
    if (!rel || !rel.file) throw new Error('No firmware image selected.');

    logLine(`Downloading ${rel.file} (${formatBytes(rel.size)})...`, 'log-info');
    setProgress(8, `DOWNLOADING ${rel.version}...`);

    const res = await fetch(`./firmware/${rel.file}`, { cache: 'no-store' });
    if (!res.ok) throw new Error(`Firmware download failed (HTTP ${res.status})`);

    const total = Number(res.headers.get('content-length')) || rel.size || 0;
    const reader = res.body.getReader();
    const chunks = [];
    let received = 0;

    while (true) {
        const { done, value } = await reader.read();
        if (done) break;
        chunks.push(value);
        received += value.length;
        if (total > 0) {
            const dlPct = 8 + Math.round((received / total) * 14);
            setProgress(dlPct, `DOWNLOADING FIRMWARE (${formatBytes(received)} / ${formatBytes(total)})`);
        }
    }

    const merged = new Uint8Array(received);
    let pos = 0;
    for (const c of chunks) { merged.set(c, pos); pos += c.length; }

    if (rel.sha256) {
        logLine('Verifying SHA-256 integrity...', 'log-info');
        const actual = await sha256Hex(merged.buffer);
        if (actual.toLowerCase() !== rel.sha256.toLowerCase()) {
            throw new Error(`SHA-256 mismatch! Expected ${rel.sha256.slice(0, 12)}..., got ${actual.slice(0, 12)}...`);
        }
        logLine(`SHA-256 verified OK (${actual.slice(0, 16)}...)`, 'log-ok');
    }

    const address = parseInt(rel.offset || '0x0', 16);
    return [{ address, bytes: merged, name: rel.file }];
}

/* ── STEP 2: Connect to ROM Downloader & Flash ────────────────────── */
async function flashFirmware() {
    if (busy) return;
    setBusy(true);
    setStepState(2);
    setStatus('CONNECTING TO ESP32-S3 ROM...', false);
    setProgress(5, 'SELECT USB JTAG/SERIAL DEBUG UNIT (303A:1001)');

    let port = null;
    let transport = null;

    try {
        port = await navigator.serial.requestPort({
            filters: [BOOT_USB_FILTER, ESPRESSIF_VID],
        });
        const info = port.getInfo();
        if (info.usbVendorId === 0x303A && info.usbProductId === 0x0002) {
            logLine('Selected port is running App Mode (303A:0002), not ROM Download Mode (303A:1001)!', 'log-err');
            logLine('Run STEP 1 first (or hold BOOT while plugging USB-C), then pick 303A:1001.', 'log-warn');
            setProgress(0, 'WRONG PORT (303A:0002) — ENTER DOWNLOAD MODE FIRST', true);
            setStatus('NOT IN DOWNLOAD MODE', true);
            setBusy(false);
            return;
        }

        const images = await loadFirmwarePayload();
        const baudrate = parseInt(el.baudSelect.value, 10) || 921600;
        const eraseAll = el.eraseAll.checked;

        transport = new Transport(port, false);
        const espTerminal = {
            clean() {},
            writeLine(data) { if (data && data.trim()) logLine(data.trim()); },
            write(data) {
                const clean = String(data).replace(/\r/g, '').trim();
                if (clean && clean !== '.') logLine(clean);
            },
        };

        logLine(`Opening ESP32-S3 ROM bootloader @ ${baudrate} bps...`, 'log-info');
        setProgress(24, 'HANDSHAKING WITH ESP32-S3 BOOTLOADER...');

        const loader = new ESPLoader({
            transport,
            baudrate,
            romBaudrate: 115200,
            terminal: espTerminal,
        });

        const chipDesc = await loader.main('no_reset');
        el.chipBadge.textContent = `CHIP: ${chipDesc.toUpperCase()}`;

        if (!chipDesc.toUpperCase().includes('ESP32-S3')) {
            throw new Error(`Safety abort: detected "${chipDesc}", expected ESP32-S3 (MeowKit-S3).`);
        }

        logLine(`Verified target chip: ${chipDesc}`, 'log-ok');

        const fileArray = images.map((img) => ({
            address: img.address,
            data: uint8ToBinaryString(img.bytes),
        }));

        if (eraseAll) {
            logLine('FULL WIPE enabled — erasing entire 16 MB flash before writing...', 'log-warn');
            setProgress(26, 'ERASING 16 MB FLASH (THIS TAKES ~15-25s)...');
        } else {
            logLine(`Flashing ${images[0].name} @ 0x${images[0].address.toString(16)} (${formatBytes(images[0].bytes.length)})...`, 'log-info');
        }

        const t0 = performance.now();
        await loader.writeFlash({
            fileArray,
            flashSize: 'keep',
            flashMode: 'keep',
            flashFreq: 'keep',
            eraseAll,
            compress: true,
            reportProgress: (_idx, written, total) => {
                const frac = total > 0 ? written / total : 0;
                const uiPct = 26 + frac * 72;
                setProgress(uiPct, `WRITING FLASH: ${Math.round(frac * 100)}% (${formatBytes(written)} / ${formatBytes(total)})`);
            },
        });

        const secs = ((performance.now() - t0) / 1000).toFixed(1);
        logLine(`Flash write complete in ${secs}s! Triggering hard reset...`, 'log-ok');

        try {
            await loader.hardReset();
        } catch (_) {
            logLine('Reset signal sent (USB JTAG port detached).', 'log-info');
        }

        try { await transport.disconnect(); } catch (_) {}

        setProgress(100, `FLASH COMPLETE IN ${secs}s // TAP RST IF SCREEN STAYS DARK`);
        setStepState(3);
        el.step3.classList.add('done');
        setStatus('FLASH COMPLETE // MEOWKIT READY', false);
        logLine('=== [SUCCESS] MEOWKIT-S3 FLASHED! Tap RST once if it does not auto-boot. ===', 'log-ok');
    } catch (err) {
        if (err && err.name === 'NotFoundError') {
            logLine('Port selection cancelled by user.', 'log-warn');
            setProgress(0, 'CANCELLED // READY');
            setStatus('WEB SERIAL READY // STANDBY', false);
        } else {
            logLine(`FLASH ERROR: ${err.message || err}`, 'log-err');
            logLine('TIP: Re-enter Download Mode with Method B (Hold BOOT + plug USB-C) or lower baud to 460800.', 'log-warn');
            setProgress(0, `ERROR: ${(err.message || 'Flash failed').slice(0, 48)}`, true);
            setStatus('FLASH FAILED — SEE LOG', true);
        }
    } finally {
        if (transport) {
            try { await transport.disconnect(); } catch (_) {}
        }
        setBusy(false);
    }
}

/* ── Wire Controls & Bootstrapping ────────────────────────────────── */
el.btnBoot.addEventListener('click', enterBootloaderMode);
el.btnFlash.addEventListener('click', flashFirmware);

el.btnClearLog.addEventListener('click', () => { el.log.innerHTML = ''; });
el.btnCopyLog.addEventListener('click', async () => {
    try {
        await navigator.clipboard.writeText(el.log.innerText);
        logLine('Telemetry log copied to clipboard.', 'log-ok');
    } catch (_) {
        logLine('Clipboard permission denied.', 'log-warn');
    }
});

(function init() {
    if (!('serial' in navigator)) {
        el.browserAlert.classList.add('visible');
        setStatus('UNSUPPORTED BROWSER (NO WEB SERIAL)', true);
        el.btnBoot.disabled = true;
        el.btnFlash.disabled = true;
        logLine('Web Serial API unavailable. Open this page in desktop Chrome, Edge, Brave, or Opera.', 'log-err');
    } else {
        logLine('DARKCYFR MEOWKIT-S3 WEBFLASHER INITIALIZED.', 'log-ok');
        logLine('Web Serial API detected. Follow Phase 01 to enter Download Mode, then click STEP 2.', 'log-info');
    }
    loadManifest();
})();
