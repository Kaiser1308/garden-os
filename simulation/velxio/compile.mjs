// Builds the firmware for the Velxio emulator from THIS repo's sources, using Velxio's own arduino-esp32 toolchain
// (POST /api/compile/start). Writes simulation/out/firmware.velxio.b64.
//
// Alternative path. The default is now the PlatformIO binary of env esp32dev_sim (node simulation/velxio/run.mjs).
// The earlier PlatformIO crash in QEMU ("Cache disabled but cached memory region accessed") came from the Arduino core's
// runtime 160 -> 240 MHz CPU switch, not from the IDF version; env esp32dev_sim avoids it (see platformio.ini).
// The Velxio-built binary is NOT byte-identical to `pio run`; the sources are the same (src/*.cpp except main.cpp is
// flattened next to include/*.h; src/main.cpp becomes the .ino; -DGARDEN_LED_PROTOTYPE=1 becomes a #define). Say so in reports.
// Usage: node simulation/velxio/compile.mjs [path/to/main.cpp]   env: VELXIO_URL
import { readFileSync, readdirSync, writeFileSync, mkdirSync } from 'node:fs';
import { join, dirname } from 'node:path';
import { fileURLToPath } from 'node:url';

const root = join(dirname(fileURLToPath(import.meta.url)), '..', '..');
const url = process.env.VELXIO_URL || 'http://localhost:3080';
const mainPath = process.argv[2] || join(root, 'src', 'main.cpp');
const read = (p) => readFileSync(p, 'utf8');

const files = [{ name: 'garden.ino', content: '#define GARDEN_LED_PROTOTYPE 1 // same as the PlatformIO build flag; the #error guard is untouched\n' + read(mainPath) }];
for (const f of readdirSync(join(root, 'include')).filter((n) => n.endsWith('.h'))) files.push({ name: f, content: read(join(root, 'include', f)) });
for (const f of readdirSync(join(root, 'src')).filter((n) => n.endsWith('.cpp') && n !== 'main.cpp')) files.push({ name: f, content: read(join(root, 'src', f)) });

const post = await fetch(url + '/api/compile/start', { method: 'POST', headers: { 'content-type': 'application/json' }, body: JSON.stringify({ files, board_fqbn: 'esp32:esp32:esp32', board_kind: 'esp32' }) });
if (!post.ok) { console.error('COMPILE START FAILED', post.status); process.exit(1); }
const { job_id } = await post.json();
const t0 = Date.now();
for (;;) {
  await new Promise((r) => setTimeout(r, 3000));
  const s = await (await fetch(url + '/api/compile/status/' + job_id)).json();
  if (s.state === 'done' || s.state === 'error' || s.state === 'failed') {
    const r = s.result;
    if (!r || !r.success) { console.error('COMPILE FAILED:\n' + ((r && (r.error || r.stderr)) || s.error || 'unknown').slice(-2000)); process.exit(1); }
    mkdirSync(join(root, 'simulation', 'out'), { recursive: true });
    writeFileSync(join(root, 'simulation', 'out', 'firmware.velxio.b64'), r.binary_content);
    console.log(`COMPILED ${files.length} files in ${((Date.now() - t0) / 1000).toFixed(0)}s (Velxio toolchain)`);
    process.exit(0);
  }
  if (Date.now() - t0 > 30 * 60 * 1000) { console.error('COMPILE TIMEOUT'); process.exit(1); }
}
