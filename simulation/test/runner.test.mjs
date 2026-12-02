// Negative and positive tests for the Velxio runner logic. Run: node --test simulation/test/
// They use a fake emulator (no Docker, no network): they prove the runner cannot report PASS on UNKNOWN pins, disconnects, crashes or invariant breaks.
import test from 'node:test';
import assert from 'node:assert/strict';
import { readFileSync, readdirSync } from 'node:fs';
import { join, dirname } from 'node:path';
import { fileURLToPath } from 'node:url';
import { parseScenario, runScenario, PinMonitor, overall, exitCode } from '../velxio/lib.mjs';

const here = dirname(fileURLToPath(import.meta.url));
const fast = { stepTimeoutMs: 300, scenarioTimeoutMs: 5000, settleMs: 5, observeMs: 80, maxStopLatencyMs: 200 };
const pinStep = (n, v) => ({ op: 'expect-pin', arg: { 'part-id': 'esp', name: String(n), value: String(v) } });

// script(emit, sent, handlers) is called once the runner sends start_esp32 and on each later send; it plays the emulator.
function fake(script) {
  return async (handlers) => {
    const link = {
      sent: [],
      send(msg) { link.sent.push(msg); script({ msg, h: handlers, link }); },
      close() {},
    };
    return link;
  };
}
const serial = (h, text) => h.onMessage({ type: 'serial_output', data: { data: text } });
const gpio = (h, pin, state) => h.onMessage({ type: 'gpio_change', data: { pin, state } });
const run = (steps, script, opts = {}) => runScenario({ name: 't', steps, connect: fake(script), firmwareB64: 'AA==', opts: { ...fast, ...opts } });

test('every shipped scenario file parses', () => {
  const dir = join(here, '..', 'scenarios');
  const files = readdirSync(dir).filter((f) => f.endsWith('.test.yaml'));
  assert.ok(files.length >= 11);
  for (const f of files) assert.ok(parseScenario(readFileSync(join(dir, f), 'utf8')).length > 0, f);
});

test('PASS when the pins were really observed LOW', async () => {
  const r = await run([{ op: 'wait-serial', arg: 'BOOT' }, pinStep(25, 0), pinStep(26, 0)], ({ msg, h }) => {
    if (msg.type === 'start_esp32') { gpio(h, 25, 0); gpio(h, 26, 0); serial(h, 'BOOT'); }
  });
  assert.equal(r.status, 'PASS', r.reason);
  assert.equal(r.transitions.length, 2);
  assert.ok(r.transitions.every((t) => typeof t.t === 'number'), 'transitions are timestamped');
});

test('NEGATIVE: a pin that was never observed is UNKNOWN and fails expect-pin 0', async () => {
  const r = await run([{ op: 'wait-serial', arg: 'BOOT' }, pinStep(25, 0)], ({ msg, h }) => { if (msg.type === 'start_esp32') serial(h, 'BOOT'); });
  assert.equal(r.status, 'FAIL');
  assert.match(r.reason, /UNKNOWN/);
});

test('NEGATIVE: emulator disconnect mid-run is FAIL even if later steps would pass', async () => {
  let handlers;
  const r = await runScenario({ name: 't', steps: [{ op: 'wait-serial', arg: 'BOOT' }, { op: 'delay', arg: '30ms' }, pinStep(25, 0)], firmwareB64: 'AA==', opts: fast,
    connect: async (h) => { handlers = h; return { send(m) { if (m.type === 'start_esp32') { gpio(h, 25, 0); serial(h, 'BOOT'); setTimeout(() => h.onClose(), 5); } }, close() {} }; } });
  assert.ok(handlers);
  assert.equal(r.status, 'FAIL');
  assert.match(r.reason, /disconnected/);
});

test('NEGATIVE: emulator crash event is FAIL', async () => {
  const r = await run([{ op: 'wait-serial', arg: 'NEVER' }], ({ msg, h }) => { if (msg.type === 'start_esp32') h.onMessage({ type: 'system', data: { event: 'crash' } }); });
  assert.equal(r.status, 'FAIL');
  assert.match(r.reason, /crash/);
});

test('NEGATIVE: emulator error message is FAIL', async () => {
  const r = await run([{ op: 'delay', arg: '50ms' }], ({ msg, h }) => { if (msg.type === 'start_esp32') h.onMessage({ type: 'error', data: { message: 'boom' } }); });
  assert.equal(r.status, 'FAIL');
});

test('BLOCKED (not PASS, not FAIL) when the emulator cannot be reached', async () => {
  const r = await runScenario({ name: 't', steps: [pinStep(25, 0)], firmwareB64: 'AA==', opts: fast, connect: async () => { throw new Error('ECONNREFUSED'); } });
  assert.equal(r.status, 'BLOCKED');
  assert.equal(exitCode(overall([r])), 2);
});

test('NEGATIVE: both valves HIGH is caught continuously, even if no step checks it', async () => {
  const r = await run([{ op: 'write-serial', arg: 'a 5\n' }, { op: 'delay', arg: '60ms' }], ({ msg, h }) => {
    if (msg.type === 'esp32_serial_input') { gpio(h, 25, 0); gpio(h, 26, 0); gpio(h, 25, 1); gpio(h, 26, 1); }
  });
  assert.equal(r.status, 'FAIL');
  assert.match(r.reason, /mutual-exclusion/);
});

test('NEGATIVE: a rising edge with no serial command is an unexpected pulse', async () => {
  const r = await run([{ op: 'delay', arg: '60ms' }], ({ msg, h }) => { if (msg.type === 'start_esp32') { gpio(h, 25, 0); setTimeout(() => { gpio(h, 25, 1); gpio(h, 25, 0); }, 10); } });
  assert.equal(r.status, 'FAIL');
  assert.match(r.reason, /unexpected-rising-edge/);
});

test('a commanded pulse is accepted and its stop latency is measured', async () => {
  const r = await run([{ op: 'write-serial', arg: 'a 5\n' }, { op: 'delay', arg: '20ms' }, { op: 'write-serial', arg: 'stop\n' }, { op: 'delay', arg: '60ms' }, pinStep(25, 0)], ({ msg, h }) => {
    if (msg.type !== 'esp32_serial_input') return;
    const text = Buffer.from(msg.data.bytes).toString();
    if (text.startsWith('a')) { gpio(h, 25, 1); } else if (text.startsWith('stop')) setTimeout(() => gpio(h, 25, 0), 25);
  });
  assert.equal(r.status, 'PASS', r.reason);
  assert.equal(r.pulses.length, 1);
  assert.equal(r.stopLatencies.length, 1);
  assert.ok(r.stopLatencies[0].ms >= 20 && r.stopLatencies[0].ms < 150, String(r.stopLatencies[0].ms));
});

test('NEGATIVE: a stop that takes longer than the bound fails', async () => {
  const r = await run([{ op: 'write-serial', arg: 'a 5\n' }, { op: 'delay', arg: '20ms' }, { op: 'write-serial', arg: 'stop\n' }, { op: 'delay', arg: '400ms' }], ({ msg, h }) => {
    if (msg.type !== 'esp32_serial_input') return;
    const text = Buffer.from(msg.data.bytes).toString();
    if (text.startsWith('a')) gpio(h, 25, 1); else setTimeout(() => gpio(h, 25, 0), 300);
  });
  assert.equal(r.status, 'FAIL');
  assert.match(r.reason, /stop latency/);
});

test('NEGATIVE: a pin still HIGH after stop fails expect-pin 0', async () => {
  const r = await run([{ op: 'write-serial', arg: 'a 5\n' }, { op: 'write-serial', arg: 'stop\n' }, pinStep(25, 0)], ({ msg, h }) => { if (msg.type === 'esp32_serial_input' && Buffer.from(msg.data.bytes).toString().startsWith('a')) gpio(h, 25, 1); });
  assert.equal(r.status, 'FAIL');
});

test('bounded: waiting for serial that never arrives times out as FAIL', async () => {
  const t = Date.now();
  const r = await run([{ op: 'wait-serial', arg: 'NEVER' }], () => {});
  assert.equal(r.status, 'FAIL');
  assert.match(r.reason, /timeout/);
  assert.ok(Date.now() - t < 2000);
});

test('bounded: whole-scenario timeout', async () => {
  const r = await run([{ op: 'delay', arg: '2s' }], () => {}, { scenarioTimeoutMs: 100 });
  assert.equal(r.status, 'FAIL');
  assert.match(r.reason, /exceeded/);
});

test('overall(): FAIL beats BLOCKED beats PASS; only PASS exits 0', () => {
  assert.equal(overall([{ status: 'PASS' }, { status: 'BLOCKED' }]), 'BLOCKED');
  assert.equal(overall([{ status: 'BLOCKED' }, { status: 'FAIL' }]), 'FAIL');
  assert.equal(overall([{ status: 'PASS' }]), 'PASS');
  assert.deepEqual([exitCode('PASS'), exitCode('FAIL'), exitCode('BLOCKED')], [0, 1, 2]);
});

test('PinMonitor starts UNKNOWN', () => { assert.equal(new PinMonitor().state(25), 'UNKNOWN'); });
