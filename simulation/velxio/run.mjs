// Velxio runner: replays simulation/scenarios/*.test.yaml against a self-hosted Velxio container (QEMU ESP32).
// SIMULATION ONLY: not hardware. No account, token or Internet needed at run time (the container is local).
// Usage: node simulation/velxio/run.mjs [scenario.test.yaml ...]
// env: VELXIO_URL (default http://127.0.0.1:3080), GARDEN_BUILD_DIR (default .pio/build/esp32dev_sim), STEP_TIMEOUT_MS, SCENARIO_TIMEOUT_MS,
//      CONNECT_TIMEOUT_MS, MAX_STOP_LATENCY_MS, VELXIO_FIRMWARE_B64_FILE, VELXIO_IMAGE_DIGEST (informational, set by run.sh)
// Exit codes: 0 = all PASS, 1 = at least one FAIL, 2 = BLOCKED (emulator unreachable / firmware missing; nothing proven). Report: simulation/out/report.{json,txt}
// Needs Node >= 22 (global WebSocket) and a prior `pio run -e esp32dev_sim`. Steps: wait-serial, write-serial, delay, expect-pin (see lib.mjs).
import { readFileSync, writeFileSync, mkdirSync, readdirSync } from 'node:fs';
import { createHash } from 'node:crypto';
import { execFileSync } from 'node:child_process';
import { basename, join, dirname, relative } from 'node:path';
import { fileURLToPath } from 'node:url';
import { parseScenario, runScenario, overall, exitCode } from './lib.mjs';

const root = join(dirname(fileURLToPath(import.meta.url)), '..', '..');
const url = (process.env.VELXIO_URL || 'http://127.0.0.1:3080');
const wsBase = url.replace(/^http/, 'ws');
const build = process.env.GARDEN_BUILD_DIR || join(root, '.pio', 'build', 'esp32dev_sim');
const num = (k, d) => (process.env[k] ? Number(process.env[k]) : d);
const opts = { stepTimeoutMs: num('STEP_TIMEOUT_MS', 60000), scenarioTimeoutMs: num('SCENARIO_TIMEOUT_MS', 300000), maxStopLatencyMs: num('MAX_STOP_LATENCY_MS', 1500) };
const connectTimeoutMs = num('CONNECT_TIMEOUT_MS', 10000);
const outDir = join(root, 'simulation', 'out');
const sha = (buf) => createHash('sha256').update(buf).digest('hex');
const git = (...a) => { try { return execFileSync('git', a, { cwd: root, encoding: 'utf8' }).trim(); } catch { return 'unknown'; } };

function flashImage() { // 4 MB flash image; PlatformIO's firmware.factory.bin already contains bootloader, partitions, boot_app0 and app
  const img = Buffer.alloc(4 * 1024 * 1024, 0xff);
  try { readFileSync(join(build, 'firmware.factory.bin')).copy(img, 0); return img; } catch { /* fall back to manual layout */ }
  const put = (file, off) => { readFileSync(join(build, file)).copy(img, off); };
  put('bootloader.bin', 0x1000); put('partitions.bin', 0x8000); put('firmware.bin', 0x10000);
  return img;
}

let active = null; // the live link, for clean shutdown on SIGINT/SIGTERM
function connect(handlers) {
  return new Promise((resolve, reject) => {
    const ws = new WebSocket(wsBase + '/api/simulation/ws/garden-' + Date.now());
    const timer = setTimeout(() => { try { ws.close(); } catch {} reject(new Error('connect timeout after ' + connectTimeoutMs + ' ms (' + url + ')')); }, connectTimeoutMs);
    ws.onerror = () => { clearTimeout(timer); reject(new Error('cannot connect to ' + url)); };
    ws.onclose = () => handlers.onClose();
    ws.onmessage = (ev) => { let m; try { m = JSON.parse(ev.data); } catch { return; } handlers.onMessage(m); };
    ws.onopen = () => { clearTimeout(timer); active = { send: (o) => ws.send(JSON.stringify(o)), close: () => ws.close() }; resolve(active); };
  });
}
for (const sig of ['SIGINT', 'SIGTERM']) process.on(sig, () => { try { active && active.send({ type: 'stop_esp32', data: {} }); active && active.close(); } catch {} process.exit(130); });

const args = process.argv.slice(2);
const files = args.length ? args : readdirSync(join(root, 'simulation', 'scenarios')).filter((f) => f.endsWith('.test.yaml')).sort().map((f) => join(root, 'simulation', 'scenarios', f));
mkdirSync(outDir, { recursive: true });

let image, imageSource;
try {
  if (process.env.VELXIO_FIRMWARE_B64_FILE) { const t = readFileSync(process.env.VELXIO_FIRMWARE_B64_FILE, 'utf8').trim(); image = t; imageSource = { file: process.env.VELXIO_FIRMWARE_B64_FILE, sha256: sha(Buffer.from(t, 'base64')) }; }
  else { const b = flashImage(); image = b.toString('base64'); let bin = null; try { bin = sha(readFileSync(join(build, 'firmware.factory.bin'))); } catch { /* manual layout */ } imageSource = { dir: relative(root, build) || build, sha256: sha(b), factoryBinSha256: bin, note: 'sha256 = 4 MB flash image sent to the emulator' }; }
} catch (e) { image = null; imageSource = { dir: build, error: e.message }; }

const results = [];
if (!image) {
  for (const f of files) results.push({ name: basename(f, '.test.yaml'), status: 'BLOCKED', reason: 'firmware image not found in ' + build + ' (run pio run -e esp32dev_sim first)' });
} else {
  let blocked = null;
  for (const f of files) {
    const name = basename(f, '.test.yaml');
    if (blocked) { results.push({ name, status: 'BLOCKED', reason: blocked }); continue; }
    let r;
    try { r = await runScenario({ name, steps: parseScenario(readFileSync(f, 'utf8')), connect, firmwareB64: image, opts }); }
    catch (e) { r = { name, status: 'FAIL', reason: 'runner error: ' + e.message, secs: 0 }; }
    if (r.status === 'BLOCKED') blocked = r.reason;
    const logFile = join(outDir, name + '.velxio.serial.log');
    if (r.serial !== undefined) {
      const body = r.serial + '\n--- events ---\n' + r.events.join('\n') + '\n--- gpio transitions (ms since start) ---\n' + r.transitions.map((t) => t.t + '\tGPIO' + t.pin + '\t' + t.state).join('\n') + '\n';
      writeFileSync(logFile, body); r.log = { file: 'simulation/out/' + name + '.velxio.serial.log', sha256: sha(Buffer.from(body)) };
    }
    console.log('SIM ' + r.status + ' ' + name + ' (' + (r.secs ?? 0) + 's)' + (r.reason ? ': ' + r.reason : ''));
    results.push(r);
  }
}

const status = overall(results);
const report = {
  status, generatedAt: new Date().toISOString(), commit: git('rev-parse', 'HEAD'), dirty: git('status', '--porcelain') !== '',
  node: process.version, velxioUrl: url, velxioImageDigest: process.env.VELXIO_IMAGE_DIGEST || 'unknown', firmware: imageSource,
  note: 'Simulation only: not hardware, not hydraulics. Unobserved pins are UNKNOWN, not LOW.',
  scenarios: results.map((r) => ({ name: r.name, status: r.status, reason: r.reason || '', seconds: r.secs ?? 0, log: r.log || null, pulses: r.pulses || [], stopLatenciesMs: (r.stopLatencies || []).map((l) => ({ pin: l.pin, ms: l.ms })), violations: r.violations || [] })),
};
writeFileSync(join(outDir, 'report.json'), JSON.stringify(report, null, 2) + '\n');
writeFileSync(join(outDir, 'report.txt'), 'SIMULATION ' + status + ' (commit ' + report.commit + (report.dirty ? ', dirty tree' : '') + ', firmware sha256 ' + (imageSource.sha256 || 'n/a') + ')\n' + results.map((r) => r.status + ' ' + r.name + (r.reason ? ' - ' + r.reason : '')).join('\n') + '\n');
console.log('SIMULATION ' + status + ' (' + results.filter((r) => r.status === 'PASS').length + '/' + results.length + ' PASS); report: simulation/out/report.json');
process.exit(exitCode(status));
