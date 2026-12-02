// Offline regression for the diagram.json -> Velxio circuit mapping (no Docker). Run: node --test simulation/test/mcp-circuit.test.mjs
import test from 'node:test';
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { mapDiagram, nets, BOARD_FQBN } from '../mcp/circuit.mjs';

const diagram = JSON.parse(readFileSync(new URL('../../diagram.json', import.meta.url), 'utf8'));
const c = mapDiagram(diagram);
const netOf = (k) => [...nets(c).find((n) => n.has(k)) || []];
const reaches = (a, b) => netOf(a).includes(b);

test('board is the ESP32 FQBN with a board type MCP knows', () => {
  assert.equal(c.board_fqbn, BOARD_FQBN);
  assert.equal(c.components.find((p) => p.id === 'esp').type, 'wokwi-esp32-devkit-v1');
});

test('GPIO25 drives relay A coil, GPIO26 relay B coil (and not each other)', () => {
  assert.ok(reaches('esp:25', 'relay1:COIL+'));
  assert.ok(reaches('esp:26', 'relay2:COIL+'));
  assert.ok(!reaches('esp:25', 'relay2:COIL+'));
  assert.ok(!reaches('esp:25', 'esp:26'));
});

test('contact path relay NO -> resistor -> LED anode is per valve', () => {
  assert.ok(reaches('relay1:NO', 'r1:1') && reaches('r1:2', 'led1:A'));
  assert.ok(reaches('relay2:NO', 'r2:1') && reaches('r2:2', 'led2:A'));
  assert.ok(!reaches('relay1:NO', 'relay2:NO'));
});

test('LED cathodes and relay coils return to GND; COM is on the 5V (VIN) rail', () => {
  for (const k of ['led1:C', 'led2:C', 'relay1:COIL-', 'relay2:COIL-']) assert.ok(reaches(k, 'esp:GND.1'), k);
  for (const k of ['relay1:COM', 'relay2:COM']) assert.ok(reaches(k, 'esp:VIN'), k);
});

test('relay is a 3.3 V-coil bare relay (a 5 V coil would never pull in from a 3.3 V GPIO)', () => {
  for (const id of ['relay1', 'relay2']) {
    const r = c.components.find((p) => p.id === id);
    assert.equal(r.type, 'wokwi-relay');
    assert.equal(r.attrs.coil_voltage, 3.3);
  }
});

test('nothing is dropped silently: logic analyzer, its wires and the relay VCC wires are reported', () => {
  const ids = c.unsupported.filter((u) => u.id).map((u) => u.id);
  assert.deepEqual(ids, ['la']);
  const wires = c.unsupported.filter((u) => u.wire).map((u) => u.wire);
  assert.equal(wires.filter((w) => w.includes('la:')).length, 3);
  assert.equal(wires.filter((w) => /relay\d:VCC/.test(w)).length, 2);
  const total = diagram.connections.length;
  assert.equal(c.connections.length + wires.length, total, 'every diagram wire is either mapped or reported');
});

test('every wire endpoint refers to a mapped component', () => {
  const ids = new Set(c.components.map((p) => p.id));
  for (const w of c.connections) assert.ok(ids.has(w.from_part) && ids.has(w.to_part), JSON.stringify(w));
});

test('a diagram without an ESP32 board is rejected, not guessed', () => {
  assert.throws(() => mapDiagram({ parts: [{ id: 'x', type: 'wokwi-led' }], connections: [] }), /no ESP32 board/);
});

test('physical STOP: NC contact (slide switch, default closed) 3V3 -> GPIO34 with a 10k pull-down to GND', () => {
  assert.ok(reaches('esp:3V3', 'sw_stop:1') && reaches('sw_stop:2', 'esp:34'), 'contact path 3V3 -> switch -> GPIO34');
  assert.ok(reaches('esp:34', 'r_stop:1') && reaches('r_stop:2', 'esp:GND.1'), 'pull-down GPIO34 -> 10k -> GND');
  assert.equal(c.components.find((p) => p.id === 'r_stop').attrs.value, '10000');
  assert.equal(c.components.find((p) => p.id === 'sw_stop').type, 'wokwi-slide-switch');
  assert.ok(!reaches('esp:34', 'esp:25') && !reaches('esp:34', 'esp:26'));
});
