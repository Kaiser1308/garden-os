// Velxio runner: replays simulation/scenarios/*.test.yaml against a self-hosted Velxio container (QEMU ESP32).
// SIMULATION ONLY: not hardware. No account, token or Internet needed at run time (the container is local).
// Usage: node simulation/velxio/run.mjs [scenario.test.yaml ...]   env: VELXIO_URL (default http://localhost:3080), STEP_TIMEOUT_MS
// Needs Node >= 22 (global WebSocket) and a prior `pio run -e esp32dev_sim` (the sim-only env, see platformio.ini). Scenario steps supported: wait-serial, write-serial, delay, expect-pin.
import { readFileSync, writeFileSync, mkdirSync, readdirSync } from 'node:fs';
import { basename, join, dirname } from 'node:path';
import { fileURLToPath } from 'node:url';

const root = join(dirname(fileURLToPath(import.meta.url)), '..', '..');
const base = (process.env.VELXIO_URL || 'http://localhost:3080').replace(/^http/, 'ws');
const stepTimeout = Number(process.env.STEP_TIMEOUT_MS || 60000);
const build = process.env.GARDEN_BUILD_DIR || join(root, '.pio', 'build', 'esp32dev_sim');

function flashImage() { // 4 MB flash image; PlatformIO's firmware.factory.bin already contains bootloader, partitions, boot_app0 and app
  const img = Buffer.alloc(4 * 1024 * 1024, 0xff);
  try { readFileSync(join(build, 'firmware.factory.bin')).copy(img, 0); return img; } catch { /* fall back to manual layout */ }
  const put = (file, off) => { const b = readFileSync(join(build, file)); b.copy(img, off); };
  put('bootloader.bin', 0x1000); put('partitions.bin', 0x8000); put('firmware.bin', 0x10000);
  return img;
}

function unquote(v) {
  v = v.trim();
  if (v.startsWith("'") && v.endsWith("'")) return v.slice(1, -1).replace(/''/g, "'");
  if (v.startsWith('"') && v.endsWith('"')) return JSON.parse(v);
  return v;
}
function parseScenario(text) {
  const steps = []; let cur = null; let inSteps = false;
  for (const raw of text.split(/\r?\n/)) {
    if (!raw.trim() || raw.trim().startsWith('#')) continue;
    if (/^steps:/.test(raw)) { inSteps = true; continue; }
    if (!inSteps) continue;
    let m = raw.match(/^  - ([\w-]+):\s*(.*)$/);
    if (m) { cur = { op: m[1], arg: m[2] === '' ? {} : unquote(m[2]) }; steps.push(cur); continue; }
    m = raw.match(/^\s{4,}([\w-]+):\s*(.*)$/);
    if (m && cur && typeof cur.arg === 'object') { cur.arg[m[1]] = unquote(m[2]); continue; }
    throw new Error('unsupported scenario line: ' + raw);
  }
  return steps;
}
const ms = (s) => { const m = String(s).match(/^(\d+)(ms|s)$/); if (!m) throw new Error('bad delay ' + s); return Number(m[1]) * (m[2] === 's' ? 1000 : 1); };
const sleep = (t) => new Promise((r) => setTimeout(r, t));

async function runScenario(file, image64) {
  const name = basename(file, '.test.yaml');
  const steps = parseScenario(readFileSync(file, 'utf8'));
  const ws = new WebSocket(`${base}/api/simulation/ws/garden-${name}-${Date.now()}`);
  let serial = ''; let cursor = 0; const pins = new Map(); const events = []; let failure = null;
  await new Promise((res, rej) => { ws.onopen = res; ws.onerror = () => rej(new Error('cannot connect to Velxio at ' + base)); });
  ws.onmessage = (ev) => {
    let msg; try { msg = JSON.parse(ev.data); } catch { return; }
    const d = msg.data || {};
    if (msg.type === 'serial_output') serial += d.data;
    else if (msg.type === 'gpio_change') pins.set(Number(d.pin), Number(d.state));
    else if (msg.type === 'system') events.push('system:' + d.event);
    else if (msg.type === 'error') { events.push('error:' + d.message); failure = failure || ('emulator error: ' + d.message); }
  };
  ws.send(JSON.stringify({ type: 'start_esp32', data: { board: 'esp32', firmware_b64: image64 } }));
  const t0 = Date.now();
  try {
    for (const [i, s] of steps.entries()) {
      if (failure) throw new Error(failure);
      if (s.op === 'wait-serial') {
        const dl = Date.now() + stepTimeout; let at;
        while ((at = serial.indexOf(s.arg, cursor)) < 0) { if (failure) throw new Error(failure); if (Date.now() > dl) throw new Error(`step ${i + 1}: timeout waiting for serial "${s.arg}"`); await sleep(20); }
        cursor = at + s.arg.length;
      } else if (s.op === 'write-serial') {
        ws.send(JSON.stringify({ type: 'esp32_serial_input', data: { bytes: [...Buffer.from(s.arg, 'utf8')], uart: 0 } }));
      } else if (s.op === 'delay') { await sleep(ms(s.arg));
      } else if (s.op === 'expect-pin') {
        await sleep(50); // let the gpio_change event arrive
        const pin = Number(s.arg.name), want = Number(s.arg.value), got = pins.has(pin) ? pins.get(pin) : 0; // never-driven pin reads as low
        if (got !== want) throw new Error(`step ${i + 1}: GPIO${pin} is ${got}, expected ${want}`);
      } else throw new Error('unsupported step ' + s.op);
    }
  } catch (e) { failure = e.message; }
  try { ws.send(JSON.stringify({ type: 'stop_esp32', data: {} })); } catch {}
  ws.close();
  mkdirSync(join(root, 'simulation', 'out'), { recursive: true });
  writeFileSync(join(root, 'simulation', 'out', name + '.velxio.serial.log'), serial + '\n--- events ---\n' + events.join('\n') + '\n');
  const secs = ((Date.now() - t0) / 1000).toFixed(1);
  if (failure) { console.log(`SIM FAIL ${name} (${secs}s): ${failure}`); return false; }
  console.log(`SIM PASS ${name} (${secs}s)`); return true;
}

const args = process.argv.slice(2);
const files = args.length ? args : readdirSync(join(root, 'simulation', 'scenarios')).filter((f) => f.endsWith('.test.yaml')).sort().map((f) => join(root, 'simulation', 'scenarios', f));
const image64 = process.env.VELXIO_FIRMWARE_B64_FILE ? readFileSync(process.env.VELXIO_FIRMWARE_B64_FILE, 'utf8').trim() : flashImage().toString('base64');
let allOk = true;
for (const f of files) { try { allOk = (await runScenario(f, image64)) && allOk; } catch (e) { console.log('SIM FAIL ' + basename(f) + ': ' + e.message); allOk = false; } }
process.exit(allOk ? 0 : 1);
