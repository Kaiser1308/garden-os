// Pure mapping: diagram.json (Wokwi format, the wiring reference) -> a circuit Velxio's editor can actually render.
// No Docker, no network. diagram.json stays the source of truth; this only translates it and REPORTS what it cannot translate.
// SIMULATION AID ONLY. The result is not an electrical validation and is not the reference wiring for hardware
// (a Velxio bare SPDT relay with a 3.3 V coil is a stand-in for the 5 V relay module; see docs/SIMULATION.md).

export const BOARD_FQBN = 'esp32:esp32:esp32';
// MCP/Velxio only knows the board by these Wokwi types (app/mcp/wokwi.py WOKWI_TO_VELXIO_BOARD); DevKit-C v4 is not one of them.
export const BOARD_TYPE = 'wokwi-esp32-devkit-v1';
const BOARD_SOURCE_TYPES = new Set(['board-esp32-devkit-c-v4', 'wokwi-esp32-devkit-v1']);
// Velxio catalog (components-metadata.json): 'relay' is a bare 5-pin SPDT (COIL+, COIL-, COM, NO, NC), not a 4/6-pin module.
export const RELAY_TYPE = 'wokwi-relay';
export const RELAY_ATTRS = { coil_voltage: 3.3, coil_resistance: 1000 }; // 3.3 V coil so a 3.3 V GPIO pulls it in (catalog default 5 V coil: 75 % = 3.75 V never would)
const PASS_TYPES = new Set(['wokwi-resistor', 'wokwi-led', 'wokwi-pushbutton', 'wokwi-slide-switch', 'wokwi-ds1307', 'wokwi-ds3231']);
const DROP_TYPES = { 'wokwi-logic-analyzer': 'not in the Velxio catalog; the runner observes gpio_change events directly' };
// relay-module pin -> bare relay pin. null = no counterpart (the module's own driver supply), the wire is dropped and reported.
const RELAY_PIN = { IN: 'COIL+', GND: 'COIL-', COM: 'COM', NO: 'NO', NC: 'NC', VCC: null };
// Board pins as the Velxio ESP32 DevKit V1 names them (VIN instead of 5V).
const BOARD_PIN = { '5V': 'VIN' };
const COLORS = { red: '#ff0000', green: '#00ff00', blue: '#0000ff', orange: '#ffa500', black: '#000000', yellow: '#ffff00', white: '#ffffff' };

const splitPin = (s) => { const i = s.indexOf(':'); return [s.slice(0, i), s.slice(i + 1)]; };

export function mapDiagram(diagram) {
  const notes = [];
  const unsupported = [];
  const types = new Map(diagram.parts.map((p) => [p.id, p.type]));
  const components = [];
  let boardId = null;
  for (const p of diagram.parts) {
    const base = { id: p.id, left: Number(p.left ?? 0), top: Number(p.top ?? 0), rotate: Number(p.rotate ?? 0) };
    if (BOARD_SOURCE_TYPES.has(p.type)) {
      if (boardId) throw new Error('diagram.json has more than one board');
      boardId = p.id;
      components.push({ ...base, type: BOARD_TYPE, attrs: {} });
      if (p.type !== BOARD_TYPE) notes.push(`board ${p.id}: ${p.type} -> ${BOARD_TYPE} (Velxio has no DevKit-C v4 board mapping in MCP; GPIO25/26 exist on both, pin layout differs)`);
    } else if (p.type === 'wokwi-relay-module') {
      components.push({ ...base, type: RELAY_TYPE, attrs: { ...RELAY_ATTRS } });
      notes.push(`${p.id}: wokwi-relay-module -> bare Velxio relay (coil_voltage 3.3, coil_resistance 1000), pins IN->COIL+, GND->COIL-; module VCC has no counterpart`);
    } else if (PASS_TYPES.has(p.type)) {
      components.push({ ...base, type: p.type, attrs: { ...(p.attrs || {}) } });
    } else {
      unsupported.push({ id: p.id, type: p.type, reason: DROP_TYPES[p.type] || 'no known Velxio equivalent' });
    }
  }
  if (!boardId) throw new Error('diagram.json has no ESP32 board');
  const dropped = new Set(unsupported.map((u) => u.id));
  const connections = [];
  for (const [a, b, color] of diagram.connections) {
    const [pa, na] = splitPin(a); const [pb, nb] = splitPin(b);
    if (dropped.has(pa) || dropped.has(pb)) { unsupported.push({ wire: `${a} - ${b}`, reason: `touches dropped part ${dropped.has(pa) ? pa : pb}` }); continue; }
    const map = (part, pin) => {
      if (types.get(part) === 'wokwi-relay-module') return RELAY_PIN[pin];
      if (part === boardId) return BOARD_PIN[pin] ?? pin;
      return pin;
    };
    const fa = map(pa, na); const fb = map(pb, nb);
    if (fa === null || fb === null) { unsupported.push({ wire: `${a} - ${b}`, reason: 'relay-module VCC (driver supply) has no pin on the bare Velxio relay' }); continue; }
    connections.push({ from_part: pa, from_pin: fa, to_part: pb, to_pin: fb, color: COLORS[color] || color });
  }
  return { board_fqbn: BOARD_FQBN, version: 1, components, connections, unsupported, notes };
}

// Follow wires (undirected, through the relay contact and the resistor) and return the nets as sets of "part:pin".
export function nets(circuit) {
  const parent = new Map();
  const find = (x) => { if (!parent.has(x)) parent.set(x, x); while (parent.get(x) !== x) { parent.set(x, parent.get(parent.get(x))); x = parent.get(x); } return x; };
  for (const c of circuit.connections) parent.set(find(`${c.from_part}:${c.from_pin}`), find(`${c.to_part}:${c.to_pin}`));
  const out = new Map();
  for (const k of [...parent.keys()]) { const r = find(k); (out.get(r) || out.set(r, new Set()).get(r)).add(k); }
  return [...out.values()];
}

// Components/connections of a circuit without the bookkeeping fields, in a stable order, for deep comparison.
export const canonical = (c) => ({
  board_fqbn: c.board_fqbn,
  components: [...c.components].map(({ id, type, left, top, rotate, attrs }) => ({ id, type, left, top, rotate, attrs })).sort((x, y) => x.id.localeCompare(y.id)),
  connections: c.connections.map((w) => [w.from_part, w.from_pin, w.to_part, w.to_pin, String(w.color).toLowerCase()].join('|')).sort(),
});
