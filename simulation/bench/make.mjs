// Bench wiring (LEDs, STOP contact, DS3231) for the owner's 38-pin ESP32 DevKitC V4, as a Velxio project with a real breadboard.
// Every jumper in WIRES is one physical wire: docs/BENCH_WIRING.md lists the same ones. LED bench only: no relay, valve or pump.
// Usage: node simulation/bench/make.mjs   -> simulation/out/bench/garden-bench.vlx (open it in the Velxio editor)
import { writeFileSync, mkdirSync } from 'node:fs';
import { join, dirname } from 'node:path';
import { fileURLToPath } from 'node:url';
import { flattenSources } from '../velxio/sources.mjs';

// Breadboard geometry in editor pixels (from the component's pinInfo). Columns 1-63, rows a-e (top bank).
const colX = (c) => 14.6 + 9.6 * (c - 1);
const BB_Y = 60; // keeps the editor's SPICE badge off the parts
const rowY = { a: 48, b: 57.6, c: 67.2, d: 76.8, e: 86.4 };
// Parts pushed into the breadboard: pin -> hole. (x, y) of the part puts its first pin on that hole.
const PARTS = [
  { id: 'ledA', metadataId: 'led', properties: { color: 'green', label: 'Van A' }, pin0: [15, 42], holes: { C: '5t.a', A: '6t.a' } },
  { id: 'rA', metadataId: 'resistor', properties: { value: '330' }, pin0: [0, 5.7], holes: { 1: '6t.c', 2: '12t.c' } },
  { id: 'ledB', metadataId: 'led', properties: { color: 'blue', label: 'Van B' }, pin0: [15, 42], holes: { C: '14t.a', A: '15t.a' } },
  { id: 'rB', metadataId: 'resistor', properties: { value: '330' }, pin0: [0, 5.7], holes: { 1: '15t.c', 2: '21t.c' } },
  { id: 'swStop', metadataId: 'slide-switch', properties: { value: '0' }, pin0: [6.5, 34], holes: { 1: '23t.a', 2: '24t.a', 3: '25t.a' } },
  { id: 'rStop', metadataId: 'resistor', properties: { value: '10000' }, pin0: [0, 5.7], holes: { 1: '24t.c', 2: '30t.c' } },
];
// Jumper wires: [from, to, color]. "bb:" = breadboard hole, tp = red (+) rail, tn = blue (-) rail.
export const WIRES = [
  ['esp:GND.1', 'bb:tn.1', '#000000'], ['esp:3V3', 'bb:tp.2', '#ff0000'],
  ['esp:25', 'bb:12t.e', '#00ff00'], ['bb:5t.b', 'bb:tn.6', '#000000'],
  ['esp:26', 'bb:21t.e', '#0000ff'], ['bb:14t.b', 'bb:tn.14', '#000000'],
  ['bb:23t.b', 'bb:tp.17', '#ff0000'], ['esp:34', 'bb:24t.e', '#ffff00'], ['bb:30t.b', 'bb:tn.24', '#000000'],
  ['rtc:VCC', 'bb:tp.22', '#ff0000'], ['rtc:GND', 'bb:tn.23', '#000000'], ['rtc:SDA', 'esp:21', '#ffffff'], ['rtc:SCL', 'esp:22', '#ffa500'],
];

export function benchProject(files, { parts = PARTS, wires = WIRES } = {}) {
  const end = (s) => { const i = s.indexOf(':'); return { componentId: s.slice(0, i), pinName: s.slice(i + 1), x: 0, y: 0 }; };
  const components = [{ id: 'bb', metadataId: 'breadboard', x: 0, y: BB_Y, properties: {} }, { id: 'rtc', metadataId: 'ds3231', x: 620, y: 360, properties: {} }];
  const links = [];
  for (const p of parts) {
    const first = Object.values(p.holes)[0];
    const [, col, row] = /^(\d+)t\.([a-e])$/.exec(first);
    components.push({ id: p.id, metadataId: p.metadataId, x: colX(+col) - p.pin0[0], y: BB_Y + rowY[row] - p.pin0[1], properties: p.properties });
    for (const [pin, hole] of Object.entries(p.holes)) links.push({ id: `bb-${p.id}-${pin}`, start: end(`${p.id}:${pin}`), end: end(`bb:${hole}`), color: '#000000', waypoints: [], bb: true });
  }
  wires.forEach(([a, b, color], i) => links.push({ id: `wire-${i}`, start: end(a), end: end(b), color, waypoints: [] }));
  return {
    format: 'velxio-project', version: 1, exportedAt: new Date().toISOString(), name: 'garden-os bench (DevKitC V4)',
    boards: [{ id: 'esp', boardKind: 'esp32-devkit-c-v4', x: 400, y: 310, activeFileGroupId: 'group-esp' }], activeBoardId: 'esp',
    components, wires: links, fileGroups: { 'group-esp': files },
  };
}
export { PARTS };

if (process.argv[1] === fileURLToPath(import.meta.url)) {
  const root = join(dirname(fileURLToPath(import.meta.url)), '..', '..');
  const out = join(root, 'simulation', 'out', 'bench');
  mkdirSync(out, { recursive: true });
  writeFileSync(join(out, 'garden-bench.vlx'), JSON.stringify(benchProject(flattenSources(root))));
  console.log('wrote ' + join(out, 'garden-bench.vlx'));
}
