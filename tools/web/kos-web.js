// KOS in a web page: boots qemu-system-aarch64 (compiled to WebAssembly)
// with KOS's firmware and disk, shows its screen in the canvas, sends the
// canvas's mouse and keyboard to it, and connects its serial port to the
// console panel.
//
// The screen and input go through `WebShared` in tools/qemu/ui/web.c,
// which QEMU hands us with Module.kosWebAttach(address). Keep the word
// offsets below in step with that struct.

import createQemu from './qemu-system-aarch64.js';

const params = new URLSearchParams(location.search);
// One vCPU by default: in WebAssembly more vCPUs cost more in
// coordination than they give, and 1 ran about 2-3x faster than 5.
const SMP = params.get('smp') || '1';

// WebShared, as 32-bit words.
const W_GENERATION = 1, W_WIDTH = 2, W_HEIGHT = 3, W_RGBA = 4;
const W_IN_HEAD = 5, W_IN_TAIL = 6, W_RING_SIZE = 7, W_EVENTS = 8;
const EV_MOVE = 1, EV_BUTTON = 2, EV_KEY = 3;
// QEMU's InputButton.
const BUTTONS = [0, 1, 2];  // left, middle, right (same as MouseEvent.button)
const WHEEL_UP = 3, WHEEL_DOWN = 4;

// KeyboardEvent.code -> Linux evdev key code (linux/input-event-codes.h),
// which is what QEMU's input layer speaks.
const KEYS = {
  Escape: 1, Digit1: 2, Digit2: 3, Digit3: 4, Digit4: 5, Digit5: 6, Digit6: 7,
  Digit7: 8, Digit8: 9, Digit9: 10, Digit0: 11, Minus: 12, Equal: 13,
  Backspace: 14, Tab: 15, KeyQ: 16, KeyW: 17, KeyE: 18, KeyR: 19, KeyT: 20,
  KeyY: 21, KeyU: 22, KeyI: 23, KeyO: 24, KeyP: 25, BracketLeft: 26,
  BracketRight: 27, Enter: 28, ControlLeft: 29, KeyA: 30, KeyS: 31, KeyD: 32,
  KeyF: 33, KeyG: 34, KeyH: 35, KeyJ: 36, KeyK: 37, KeyL: 38, Semicolon: 39,
  Quote: 40, Backquote: 41, ShiftLeft: 42, Backslash: 43, KeyZ: 44, KeyX: 45,
  KeyC: 46, KeyV: 47, KeyB: 48, KeyN: 49, KeyM: 50, Comma: 51, Period: 52,
  Slash: 53, ShiftRight: 54, NumpadMultiply: 55, AltLeft: 56, Space: 57,
  CapsLock: 58, F1: 59, F2: 60, F3: 61, F4: 62, F5: 63, F6: 64, F7: 65, F8: 66,
  F9: 67, F10: 68, NumLock: 69, ScrollLock: 70, Numpad7: 71, Numpad8: 72,
  Numpad9: 73, NumpadSubtract: 74, Numpad4: 75, Numpad5: 76, Numpad6: 77,
  NumpadAdd: 78, Numpad1: 79, Numpad2: 80, Numpad3: 81, Numpad0: 82,
  NumpadDecimal: 83, IntlBackslash: 86, F11: 87, F12: 88, NumpadEnter: 96,
  ControlRight: 97, NumpadDivide: 98, PrintScreen: 99, AltRight: 100,
  Home: 102, ArrowUp: 103, PageUp: 104, ArrowLeft: 105, ArrowRight: 106,
  End: 107, ArrowDown: 108, PageDown: 109, Insert: 110, Delete: 111,
  Pause: 119, MetaLeft: 125, MetaRight: 126, ContextMenu: 127,
};

const canvas = document.getElementById('screen');
const ctx = canvas.getContext('2d');
const overlay = document.getElementById('overlay');
const statusEl = document.getElementById('status');
const progressEl = document.getElementById('progress');
const startButton = document.getElementById('start');
const serialEl = document.getElementById('serial');

let M = null;        // the Emscripten module, once created
let shared = 0;      // WebShared's address in wasm memory, once attached
let lastGeneration = -1;
let image = null;
const stdin = [];    // bytes typed into the serial console, for QEMU
const held = new Set();

function setStatus(text, progress) {
  statusEl.textContent = text;
  if (progress === undefined) {
    progressEl.hidden = true;
  } else {
    progressEl.hidden = false;
    if (progress === null) progressEl.removeAttribute('value');
    else progressEl.value = progress;
  }
}

// ---- page isolation ---------------------------------------------------------
// QEMU's threads need SharedArrayBuffer, which needs the page to be
// "cross-origin isolated" (COOP/COEP headers). serve.py sends them; on a
// host that can't, sw.js adds them, after one reload.
async function ensureIsolated() {
  if (self.crossOriginIsolated) return true;
  if (!('serviceWorker' in navigator)) return false;
  if (sessionStorage.getItem('kos-sw-reloaded')) return false;
  await navigator.serviceWorker.register('sw.js');
  await navigator.serviceWorker.ready;
  sessionStorage.setItem('kos-sw-reloaded', '1');
  location.reload();
  return new Promise(() => {});
}

// ---- downloads --------------------------------------------------------------
async function fetchBytes(url, onProgress) {
  const res = await fetch(url);
  if (!res.ok) throw new Error(`${url}: ${res.status} ${res.statusText}`);
  const total = Number(res.headers.get('Content-Length')) || 0;
  const reader = res.body.getReader();
  const chunks = [];
  let got = 0;
  for (;;) {
    const { done, value } = await reader.read();
    if (done) break;
    chunks.push(value);
    got += value.length;
    onProgress(got, total);
  }
  const out = new Uint8Array(got);
  let at = 0;
  for (const c of chunks) { out.set(c, at); at += c.length; }
  return out;
}

// ---- screen -----------------------------------------------------------------
function word(i) {
  return M.HEAP32[(shared >>> 2) + i] >>> 0;
}

function drawFrame() {
  if (shared) {
    const generation = word(W_GENERATION);
    if (generation !== lastGeneration) {
      lastGeneration = generation;
      const w = word(W_WIDTH), h = word(W_HEIGHT), rgba = word(W_RGBA);
      if (w && h && rgba) {
        if (canvas.width !== w || canvas.height !== h) {
          canvas.width = w;
          canvas.height = h;
          canvas.parentElement.style.aspectRatio = `${w} / ${h}`;
          image = null;
        }
        if (!image) image = ctx.createImageData(w, h);
        image.data.set(M.HEAPU8.subarray(rgba, rgba + w * h * 4));
        ctx.putImageData(image, 0, 0);
      }
    }
  }
  requestAnimationFrame(drawFrame);
}

// ---- input ------------------------------------------------------------------
function send(type, a, b) {
  if (!shared) return;
  const H = M.HEAP32, base = shared >>> 2;
  const size = word(W_RING_SIZE);
  const head = Atomics.load(H, base + W_IN_HEAD) >>> 0;
  const tail = Atomics.load(H, base + W_IN_TAIL) >>> 0;
  if (((head - tail) >>> 0) >= size) return;   // full: QEMU is behind
  const e = base + W_EVENTS + (head % size) * 3;
  H[e] = type; H[e + 1] = a; H[e + 2] = b;
  Atomics.store(H, base + W_IN_HEAD, (head + 1) | 0);
}

function screenPoint(ev) {
  const r = canvas.getBoundingClientRect();
  // object-fit: contain letterboxes the picture inside the element.
  const scale = Math.min(r.width / canvas.width, r.height / canvas.height);
  const left = r.left + (r.width - canvas.width * scale) / 2;
  const top = r.top + (r.height - canvas.height * scale) / 2;
  const x = Math.round((ev.clientX - left) / scale);
  const y = Math.round((ev.clientY - top) / scale);
  return [Math.max(0, Math.min(canvas.width - 1, x)), Math.max(0, Math.min(canvas.height - 1, y))];
}

canvas.addEventListener('pointermove', ev => send(EV_MOVE, ...screenPoint(ev)));
canvas.addEventListener('pointerdown', ev => {
  canvas.focus();
  canvas.setPointerCapture(ev.pointerId);
  send(EV_MOVE, ...screenPoint(ev));
  if (ev.button in BUTTONS) send(EV_BUTTON, BUTTONS[ev.button], 1);
  ev.preventDefault();
});
canvas.addEventListener('pointerup', ev => {
  send(EV_MOVE, ...screenPoint(ev));
  if (ev.button in BUTTONS) send(EV_BUTTON, BUTTONS[ev.button], 0);
});
canvas.addEventListener('contextmenu', ev => ev.preventDefault());
canvas.addEventListener('wheel', ev => {
  const button = ev.deltaY < 0 ? WHEEL_UP : WHEEL_DOWN;
  send(EV_BUTTON, button, 1);
  send(EV_BUTTON, button, 0);
  ev.preventDefault();
}, { passive: false });

function keyEvent(ev, down) {
  const code = KEYS[ev.code];
  // Leave Cmd+key to the browser (reload, switching tabs, ...).
  if (!code || (ev.metaKey && ev.code !== 'MetaLeft' && ev.code !== 'MetaRight')) return;
  ev.preventDefault();
  if (down) held.add(code); else held.delete(code);
  send(EV_KEY, code, down ? 1 : 0);
}
canvas.addEventListener('keydown', ev => keyEvent(ev, true));
canvas.addEventListener('keyup', ev => keyEvent(ev, false));
// Keys still down when focus leaves would stay down in KOS.
canvas.addEventListener('blur', () => {
  for (const code of held) send(EV_KEY, code, 0);
  held.clear();
});

// ---- serial console ---------------------------------------------------------
const decoder = new TextDecoder();
let serialText = '';
let serialPending = '';
let serialScheduled = false;
const SERIAL_MAX = 200_000;

function serialOut(byte) {
  serialPending += decoder.decode(new Uint8Array([byte]), { stream: true });
  if (!serialScheduled) {
    serialScheduled = true;
    requestAnimationFrame(flushSerial);
  }
}

function flushSerial() {
  serialScheduled = false;
  // The serial port speaks a terminal: drop colour/cursor codes and \r.
  let text = serialPending.replace(/\x1b\[[0-9;?]*[A-Za-z]/g, '').replace(/\r/g, '');
  serialPending = '';
  // Backspaces from line editing take the previous character back out.
  for (const ch of text) {
    if (ch === '\b') serialText = serialText.slice(0, -1);
    else serialText += ch;
  }
  if (serialText.length > SERIAL_MAX) serialText = serialText.slice(-SERIAL_MAX / 2);
  const atBottom = serialEl.scrollTop + serialEl.clientHeight >= serialEl.scrollHeight - 4;
  serialEl.textContent = serialText;
  if (atBottom) serialEl.scrollTop = serialEl.scrollHeight;
}

serialEl.addEventListener('keydown', ev => {
  if (ev.metaKey) return;
  let bytes = null;
  if (ev.key === 'Enter') bytes = [13];
  else if (ev.key === 'Backspace') bytes = [127];
  else if (ev.key === 'Tab') bytes = [9];
  else if (ev.key === 'Escape') bytes = [27];
  else if (ev.key === 'ArrowUp') bytes = [27, 91, 65];
  else if (ev.key === 'ArrowDown') bytes = [27, 91, 66];
  else if (ev.key === 'ArrowRight') bytes = [27, 91, 67];
  else if (ev.key === 'ArrowLeft') bytes = [27, 91, 68];
  else if (ev.ctrlKey && ev.key.length === 1) bytes = [ev.key.toUpperCase().charCodeAt(0) & 0x1f];
  else if (ev.key.length === 1) bytes = [...new TextEncoder().encode(ev.key)];
  if (bytes) {
    stdin.push(...bytes);
    ev.preventDefault();
  }
});
serialEl.addEventListener('paste', ev => {
  stdin.push(...new TextEncoder().encode(ev.clipboardData.getData('text').replace(/\n/g, '\r')));
  ev.preventDefault();
});

// ---- boot -------------------------------------------------------------------
async function boot() {
  startButton.hidden = true;
  if (!(await ensureIsolated())) {
    setStatus('This browser can\'t share memory between threads here (no cross-origin isolation), so QEMU can\'t run.');
    return;
  }
  const sizes = { bios: [0, 0], disk: [0, 0] };
  const showDownload = () => {
    const got = sizes.bios[0] + sizes.disk[0];
    const total = sizes.bios[1] + sizes.disk[1];
    const mb = n => (n / 1048576).toFixed(1);
    setStatus(`Downloading KOS: ${mb(got)}${total ? ' of ' + mb(total) : ''} MB`, total ? got / total : null);
  };
  let bios, disk;
  try {
    [bios, disk] = await Promise.all([
      fetchBytes('kos.bin', (g, t) => { sizes.bios = [g, t]; showDownload(); }),
      fetchBytes('disk.img', (g, t) => { sizes.disk = [g, t]; showDownload(); }),
    ]);
  } catch (e) {
    setStatus(`Download failed: ${e.message}`);
    return;
  }
  setStatus('Starting QEMU…', null);

  const offset = (() => {
    const m = -new Date().getTimezoneOffset();
    const s = m < 0 ? '-' : '+', a = Math.abs(m);
    return `${s}${String(Math.floor(a / 60)).padStart(2, '0')}${String(a % 60).padStart(2, '0')}`;
  })();

  M = {
    arguments: [
      '-machine', 'virt,secure=off,highmem=off', '-accel', 'tcg', '-cpu', 'max',
      '-smp', SMP, '-m', '512M',
      '-bios', '/kos.bin',
      '-global', 'virtio-mmio.force-legacy=false',
      '-drive', 'file=/disk.img,if=none,format=raw,id=hd0', '-device', 'virtio-blk-device,drive=hd0',
      '-device', 'virtio-keyboard-device', '-device', 'virtio-tablet-device',
      '-device', 'virtio-rng-device', '-device', 'virtio-gpu-device',
      // No network: without this, virt adds a NIC with user-mode
      // networking, which hangs QEMU's startup in WebAssembly.
      '-nic', 'none',
      '-display', 'web', '-serial', 'stdio', '-monitor', 'none',
      '-rtc', 'base=utc', '-fw_cfg', `name=opt/kos/utc_offset,string=${offset}`,
    ],
    preRun: [(mod) => {
      mod.FS.writeFile('/kos.bin', bios);
      mod.FS.writeFile('/disk.img', disk);
      bios = disk = null;
      mod.TTY.default_tty_ops.put_char = (tty, byte) => serialOut(byte);
      mod.TTY.default_tty_ops.fsync = () => {};
      // undefined = nothing to read yet (EAGAIN), so QEMU polls again.
      mod.TTY.default_tty_ops.get_char = () => (stdin.length ? stdin.shift() : undefined);
      mod.TTY.default_tty1_ops.put_char = (tty, byte) => serialOut(byte);
      mod.TTY.default_tty1_ops.fsync = () => {};
    }],
    print: line => console.log(line),
    printErr: line => console.warn(line),
    kosWebAttach: address => {
      shared = address;
      overlay.hidden = true;
      canvas.focus();
    },
  };
  try {
    await createQemu(M);
  } catch (e) {
    setStatus(`QEMU stopped: ${e.message || e}`);
    overlay.hidden = false;
  }
}

// For debugging from the browser console: kosDebug() shows the shared state.
window.kosDebug = () => shared ? {
  generation: word(W_GENERATION), width: word(W_WIDTH), height: word(W_HEIGHT),
  inHead: word(W_IN_HEAD), inTail: word(W_IN_TAIL),
} : null;

startButton.addEventListener('click', boot);
requestAnimationFrame(drawFrame);
if (params.has('autostart')) boot();
