// Pure scenario-runner logic for the Velxio lab (no network, no files): unit-tested in simulation/test/runner.test.mjs.
// SIMULATION ONLY. Result vocabulary: PASS (ran, all assertions held), FAIL (ran, something wrong or the emulator misbehaved/disconnected),
// BLOCKED (could not run at all, e.g. the emulator is unreachable). A pin that was never observed is UNKNOWN, never assumed LOW.

export const GUARDED_PINS = [25, 26];          // valve command GPIOs (channelGpio() in src/Config.cpp)
export const EXCLUSIVE_GROUPS = [[25, 26]];     // at most one HIGH at any instant (one active zone)
export const STOP_PIN = 34;                     // physical STOP input (healthy = HIGH: NC contact to 3V3 + external 10k pull-down). Driven by the runner, never by firmware.

export function unquote(v) {
  v = v.trim();
  if (v.startsWith("'") && v.endsWith("'")) return v.slice(1, -1).replace(/''/g, "'");
  if (v.startsWith('"') && v.endsWith('"')) return JSON.parse(v);
  return v;
}

export function parseScenario(text) {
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

export function parseDuration(s) {
  const m = String(s).match(/^(\d+)(ms|s)$/);
  if (!m) throw new Error('bad delay ' + s);
  return Number(m[1]) * (m[2] === 's' ? 1000 : 1);
}

// Tracks every pin with timestamps and checks the invariants continuously (on each event, not only at expect-pin steps).
export class PinMonitor {
  constructor({ guarded = GUARDED_PINS, exclusive = EXCLUSIVE_GROUPS, edgeWindowMs = 5000 } = {}) {
    this.guarded = new Set(guarded); this.exclusive = exclusive; this.edgeWindowMs = edgeWindowMs;
    this.states = new Map();        // pin -> 0 | 1 (absent = UNKNOWN)
    this.transitions = [];          // {t, pin, state}
    this.pulses = [];               // completed HIGH intervals on guarded pins {pin, start, end, ms}
    this.violations = [];           // {t, kind, detail}
    this.stopLatencies = [];        // {t, command, pin, ms}
    this.forbidRises = false;
    this._riseAt = new Map(); this._lastCommandAt = null; this._pendingStops = [];
  }
  state(pin) { return this.states.has(pin) ? this.states.get(pin) : 'UNKNOWN'; }
  command(text, t) {
    this._lastCommandAt = t;
    for (const line of text.split(/[\r\n]/)) {
      if (line.includes('!')) this._locked = this._stopped = true;
      if (line === 'stop') this._stopped = true;
      if (line === 'unlock') this._locked = false;
      if (!this._locked && /^[ab] ([1-9]|[1-5][0-9]|60)$/.test(line)) this._stopped = false;
    }
    if (/(^|\n)\s*(stop|!)/i.test(text)) for (const pin of this.guarded) if (this.states.get(pin) === 1) this._pendingStops.push({ pin, t, command: text.trim() });
  }
  change(pin, state, t) {
    const prev = this.states.get(pin);
    this.states.set(pin, state);
    this.transitions.push({ t, pin, state });
    if (!this.guarded.has(pin)) return;
    if (state === 1 && prev !== 1) {
      if (this.forbidRises) this.violations.push({ t, kind: 'forbidden-rising-edge', detail: 'GPIO' + pin + ' went HIGH during a no-rise interval' });
      if (this._stopped) this.violations.push({ t, kind: 'rise-after-stop', detail: 'GPIO' + pin + ' rose after STOP without a new start' });
      this._riseAt.set(pin, t);
      if (this._lastCommandAt === null || t - this._lastCommandAt > this.edgeWindowMs) this.violations.push({ t, kind: 'unexpected-rising-edge', detail: 'GPIO' + pin + ' went HIGH with no serial command in the previous ' + this.edgeWindowMs + ' ms' });
      for (const group of this.exclusive) if (group.includes(pin)) {
        const high = group.filter((p) => this.states.get(p) === 1);
        if (high.length > 1) this.violations.push({ t, kind: 'mutual-exclusion', detail: 'GPIO' + high.join(' and GPIO') + ' HIGH at the same time' });
      }
    } else if (state === 0 && prev === 1) {
      const start = this._riseAt.get(pin);
      if (start !== undefined) this.pulses.push({ pin, start, end: t, ms: t - start });
      this._riseAt.delete(pin);
      this._pendingStops = this._pendingStops.filter((s) => {
        if (s.pin !== pin) return true;
        this.stopLatencies.push({ t, command: s.command, pin, ms: t - s.t }); return false;
      });
    }
  }
}

export const defaults = { stepTimeoutMs: 180000, scenarioTimeoutMs: 300000, settleMs: 50, observeMs: 1500, maxStopLatencyMs: 1500 };

// connect(handlers) -> Promise<{send(obj), close()}>; handlers = {onMessage(msg), onClose()}. A rejection of connect = BLOCKED.
export async function runScenario({ name, steps, connect, firmwareB64, opts = {}, now = () => Date.now(), sleep = (ms) => new Promise((r) => setTimeout(r, ms)) }) {
  const o = { ...defaults, ...opts };
  const mon = new PinMonitor(opts.monitor);
  let crashed = false;
  let serial = ''; let cursor = 0; const events = []; let failure = null; let closedByUs = false;
  const t0 = now(); const rel = () => now() - t0;
  const done = (status, reason) => ({ name, status, reason, secs: Number(((now() - t0) / 1000).toFixed(1)), serial, events, transitions: mon.transitions, pulses: mon.pulses, stopLatencies: mon.stopLatencies, violations: mon.violations });
  const handlers = {
    onMessage(msg) {
      const d = (msg && msg.data) || {};
      if (msg.type === 'serial_output') serial += d.data;
      else if (msg.type === 'gpio_change') mon.change(Number(d.pin), Number(d.state), rel());
      else if (msg.type === 'system') {
        events.push('system:' + d.event);
        if (d.event === 'crash') {
          crashed = true;
          failure ||= 'emulator reported a crash (panic); see serial log';
        }
      }
      else if (msg.type === 'error') { events.push('error:' + d.message); failure = failure || 'emulator error: ' + d.message; }
    },
    onClose() { if (!closedByUs) { events.push('disconnect'); failure = failure || 'emulator disconnected during the scenario'; } },
  };
  let link;
  try { link = await connect(handlers); } catch (e) { return done('BLOCKED', 'cannot reach the emulator: ' + e.message); }
  // The STOP contact is part of the circuit, closed (GPIO34 HIGH = healthy) unless the scenario opens it with leading set-pin steps.
  const initialPins = new Map([[STOP_PIN, 1]]);
  // Leading set-pin and attach-rtc steps describe the circuit before boot. attach-rtc adds a DS3231 (I2C 0x68, SDA GPIO21); its time is the host's until the firmware sets it.
  const isCircuit = (s) => s.op === 'set-pin' || s.op === 'attach-rtc';
  const firstRun = steps.findIndex((s) => !isCircuit(s)); const circuitSteps = firstRun < 0 ? steps.length : firstRun;
  const sensors = [];
  for (const s of steps.slice(0, circuitSteps)) {
    if (s.op === 'set-pin') initialPins.set(Number(s.arg.name), Number(s.arg.value));
    else if (s.arg === 'ds3231') sensors.push({ sensor_type: 'ds3231', pin: 21, addr: 0x68 });
  }
  // Velxio has no "set pad before the CPU runs" message (esp32_gpio_in is dropped until the worker runs). The one pre-boot channel is bus_map.pulls
  // in start_esp32, which the worker applies BEFORE it announces "booted"; the contact is declared there as a pull of the same level, and the
  // esp32_gpio_in below then injects the same level. Ordering against the guest's first sample is not guaranteed by the API (see docs/SIMULATION.md).
  const pulls = [...initialPins].filter(([, v]) => v === 0 || v === 1).map(([pin, v]) => ({ pin, pull: v ? 'up' : 'down', owner: 'stop-contact' }));
  link.send({ type: 'start_esp32', data: { board: 'esp32', firmware_b64: firmwareB64, sensors, bus_map: { pulls } } });
  for (const [pin, state] of initialPins) if (!failure && (state === 0 || state === 1)) link.send({ type: 'esp32_gpio_in', data: { pin, state } });
  const check = () => {
    if (failure) throw new Error(failure);
    if (mon.violations.length) throw new Error('invariant violated: ' + mon.violations[0].kind + ' (' + mon.violations[0].detail + ' at ' + mon.violations[0].t + ' ms)');
    if (rel() > o.scenarioTimeoutMs) throw new Error('scenario exceeded ' + o.scenarioTimeoutMs + ' ms');
  };
  try {
    for (const [i, s] of steps.entries()) {
      check();
      if (s.op === 'wait-serial') {
        const dl = now() + o.stepTimeoutMs; let at;
        while ((at = serial.indexOf(s.arg, cursor)) < 0) { check(); if (now() > dl) throw new Error('step ' + (i + 1) + ': timeout waiting for serial "' + s.arg + '"'); await sleep(20); }
        cursor = at + s.arg.length;
      } else if (s.op === 'forbid-rises') {
        if (!['on', 'off'].includes(s.arg)) throw new Error('forbid-rises expects on or off');
        mon.forbidRises = s.arg === 'on';
      } else if (s.op === 'write-serial') {
        mon.command(s.arg, rel());
        link.send({ type: 'esp32_serial_input', data: { bytes: [...new TextEncoder().encode(s.arg)], uart: 0 } });
      } else if (s.op === 'delay') {
        const end = now() + parseDuration(s.arg);
        while (now() < end) { check(); await sleep(Math.min(20, Math.max(1, end - now()))); }
      } else if (s.op === 'set-pin') {
        const pin = Number(s.arg.name), state = Number(s.arg.value);
        if (!Number.isInteger(pin) || (state !== 0 && state !== 1)) throw new Error('step ' + (i + 1) + ': set-pin needs a pin number and value 0 or 1');
        if (i >= circuitSteps) link.send({ type: 'esp32_gpio_in', data: { pin, state } });
      } else if (s.op === 'attach-rtc') {
        if (i >= circuitSteps || s.arg !== 'ds3231') throw new Error('step ' + (i + 1) + ': attach-rtc supports only ds3231 and must come before the first other step');
      } else if (s.op === 'expect-pin') {
        const pin = Number(s.arg.name), want = Number(s.arg.value);
        await sleep(o.settleMs);
        const dl = now() + o.observeMs;
        while (mon.state(pin) === 'UNKNOWN' && now() < dl) { check(); await sleep(20); }
        check();
        const got = mon.state(pin);
        if (got === 'UNKNOWN') throw new Error('step ' + (i + 1) + ': GPIO' + pin + ' state is UNKNOWN (never observed); an unobserved pin is not assumed LOW');
        if (got !== want) throw new Error('step ' + (i + 1) + ': GPIO' + pin + ' is ' + got + ', expected ' + want);
      } else throw new Error('unsupported step ' + s.op);
    }
    check();
    const slow = mon.stopLatencies.find((l) => l.ms > o.maxStopLatencyMs);
    if (slow) throw new Error('stop latency ' + slow.ms + ' ms on GPIO' + slow.pin + ' exceeds ' + o.maxStopLatencyMs + ' ms');
  } catch (e) { failure = e.message; }
  // Velxio signals a crash at the panic header, before the UART register dump.
  // Keep receiving for one fixed window after FAIL, even on repeated crashes.
  if (crashed) await sleep(5000);
  closedByUs = true;
  try { link.send({ type: 'stop_esp32', data: {} }); } catch { /* already gone */ }
  try { link.close(); } catch { /* already gone */ }
  return failure ? done('FAIL', failure) : done('PASS', '');
}

export function overall(results) {
  if (results.some((r) => r.status === 'FAIL')) return 'FAIL';
  if (results.some((r) => r.status === 'BLOCKED')) return 'BLOCKED';
  return 'PASS';
}
export const exitCode = (status) => (status === 'PASS' ? 0 : status === 'FAIL' ? 1 : 2);
