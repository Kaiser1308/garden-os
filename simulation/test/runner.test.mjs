// Negative and positive tests for the Velxio runner logic. Run: node --test simulation/test/
// They use a fake emulator (no Docker, no network): they prove the runner cannot report PASS on UNKNOWN pins, disconnects, crashes or invariant breaks.
import test from 'node:test';
import assert from 'node:assert/strict';
import { readFileSync, readdirSync } from 'node:fs';
import { join, dirname } from 'node:path';
import { fileURLToPath } from 'node:url';
import { parseScenario, runScenario, PinMonitor, overall, exitCode, defaults } from '../velxio/lib.mjs';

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
  assert.ok(files.length >= 13);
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

// Physical STOP contact (GPIO34): the emulator input pad is driven through esp32_gpio_in; healthy = HIGH.
const gpioIn = (link) => link.sent.filter((m) => m.type === 'esp32_gpio_in').map((m) => [m.data.pin, m.data.state]);
const setPin = (n, v) => ({ op: 'set-pin', arg: { 'part-id': 'esp', name: String(n), value: String(v) } });

test('STOP contact defaults to closed (GPIO34 HIGH) before any step runs, so old scenarios do not fail closed', async () => {
  let link;
  const r = await run([{ op: 'wait-serial', arg: 'BOOT' }], ({ msg, h, link: l }) => { link = l; if (msg.type === 'start_esp32') serial(h, 'BOOT'); });
  assert.equal(r.status, 'PASS', r.reason);
  assert.deepEqual(gpioIn(link), [[34, 1]]);
  assert.equal(link.sent[0].type, 'start_esp32');
  assert.deepEqual(link.sent[0].data.bus_map.pulls, [{ pin: 34, pull: 'up', owner: 'stop-contact' }], 'pad level is also declared in start_esp32 (before the guest runs)');
});

test('leading set-pin 34=0 starts the scenario with the contact OPEN (no HIGH is ever driven)', async () => {
  let link;
  const r = await run([setPin(34, 0), { op: 'wait-serial', arg: 'BOOT' }], ({ msg, h, link: l }) => { link = l; if (msg.type === 'start_esp32') serial(h, 'BOOT'); });
  assert.equal(r.status, 'PASS', r.reason);
  assert.deepEqual(gpioIn(link), [[34, 0]]);
  assert.deepEqual(link.sent[0].data.bus_map.pulls, [{ pin: 34, pull: 'down', owner: 'stop-contact' }]);
});

test('set-pin in the middle of a scenario drives the pad at that moment', async () => {
  let link;
  const r = await run([{ op: 'wait-serial', arg: 'BOOT' }, setPin(34, 0), setPin(34, 1)], ({ msg, h, link: l }) => { link = l; if (msg.type === 'start_esp32') serial(h, 'BOOT'); });
  assert.equal(r.status, 'PASS', r.reason);
  assert.deepEqual(gpioIn(link), [[34, 1], [34, 0], [34, 1]]);
});

test('set-pin rejects a non-0/1 value', async () => {
  const r = await run([setPin(34, 2)], () => {});
  assert.equal(r.status, 'FAIL');
  assert.match(r.reason, /set-pin/);
});

test('parseScenario reads set-pin steps', () => {
  const s = parseScenario("steps:\n  - set-pin:\n      part-id: esp\n      name: '34'\n      value: 0\n");
  assert.deepEqual(s, [{ op: 'set-pin', arg: { 'part-id': 'esp', name: '34', value: '0' } }]);
});

test('physical STOP scenarios 12 and 13 exist and use the contact', () => {
  const dir = join(here, '..', 'scenarios');
  const s12 = parseScenario(readFileSync(join(dir, '12_physical_stop.test.yaml'), 'utf8'));
  const s13 = parseScenario(readFileSync(join(dir, '13_stop_held_at_boot.test.yaml'), 'utf8'));
  assert.ok(s12.some((s) => s.op === 'set-pin' && s.arg.value === '0') && s12.some((s) => s.op === 'set-pin' && s.arg.value === '1'));
  assert.equal(s13[0].op, 'set-pin');
  assert.equal(s13[0].arg.value, '0');
});

test('default step timeout is 180 s (scenario 10 PBKDF2 benchmark takes ~67 s in QEMU)', () => { assert.equal(defaults.stepTimeoutMs, 180000); });

test('attach-rtc puts a DS3231 on the bus before boot, next to leading set-pin steps', async () => {
  let start;
  const r = await run([{ op: 'attach-rtc', arg: 'ds3231' }, { op: 'set-pin', arg: { name: '34', value: '0' } }, { op: 'wait-serial', arg: 'BOOT' }], ({ msg, h }) => {
    if (msg.type === 'start_esp32') { start = msg; serial(h, 'BOOT'); }
  });
  assert.equal(r.status, 'PASS', r.reason);
  assert.deepEqual(start.data.sensors, [{ sensor_type: 'ds3231', pin: 21, addr: 0x68 }]);
  assert.deepEqual(start.data.bus_map.pulls, [{ pin: 34, pull: 'down', owner: 'stop-contact' }], 'the set-pin after attach-rtc still applies before boot');
});

test('without attach-rtc there is no RTC in the circuit', async () => {
  let start;
  await run([{ op: 'wait-serial', arg: 'BOOT' }], ({ msg, h }) => { if (msg.type === 'start_esp32') { start = msg; serial(h, 'BOOT'); } });
  assert.deepEqual(start.data.sensors, []);
});

test('NEGATIVE: attach-rtc after boot, or with an unknown part, fails the scenario', async () => {
  const boot = ({ msg, h }) => { if (msg.type === 'start_esp32') serial(h, 'BOOT'); };
  for (const steps of [[{ op: 'wait-serial', arg: 'BOOT' }, { op: 'attach-rtc', arg: 'ds3231' }], [{ op: 'attach-rtc', arg: 'ds1307' }]]) {
    const r = await run(steps, boot);
    assert.equal(r.status, 'FAIL'); assert.match(r.reason, /attach-rtc/);
  }
});

test('no-rise interval catches a brief pulse even within the STOP command window', async () => {
  for (const pin of [25, 26]) {
    const steps = [{ op: 'forbid-rises', arg: 'on' }, { op: 'write-serial', arg: 'stop\n' }, pinStep(pin, 0)];
    const result = await run(steps, ({ msg, h }) => {
      if (msg.type === 'start_esp32') gpio(h, pin, 0);
      if (msg.type === 'esp32_serial_input') { gpio(h, pin, 1); gpio(h, pin, 0); }
    });
    assert.equal(result.status, 'FAIL');
    assert.match(result.reason, /forbidden-rising-edge/);
  }
});
test('a transient queued pulse after STOP fails even within the normal command window', () => {
  const m = new PinMonitor();
  m.command('stop\n', 10);
  m.command('status\n', 11);
  m.change(26, 1, 12);
  m.change(26, 0, 13);
  assert.equal(m.violations[0].kind, 'rise-after-stop');
  m.command('b 5\n', 14);
  m.change(26, 1, 15);
  assert.equal(m.violations.length, 1);
});
test('crash retains late dump before teardown without resuming the scenario', async () => {
  const sent = [];
  const waits = [];
  let handlers;
  const result = await runScenario({
    name: 'panic', firmwareB64: 'AA==',
    steps: [{ op: 'wait-serial', arg: 'ready' }, { op: 'write-serial', arg: 'unlock\n' }],
    connect: fake(({ msg, h }) => {
      handlers = h;
      sent.push(msg.type);
      if (msg.type === 'start_esp32') h.onMessage({ type: 'system', data: { event: 'crash' } });
    }),
    sleep: async ms => {
      waits.push(ms);
      assert.deepEqual(sent, ['start_esp32']);
      serial(handlers, 'PC: 40080000\nready');
      handlers.onMessage({ type: 'system', data: { event: 'crash' } });
      handlers.onClose();
    },
  });
  assert.equal(result.status, 'FAIL');
  assert.match(result.reason, /crash/);
  assert.deepEqual(waits, [5000]);
  assert.equal(result.serial, 'PC: 40080000\nready');
  assert.deepEqual(sent, ['start_esp32', 'stop_esp32']);
});
