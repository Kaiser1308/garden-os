// Drives the Velxio MCP server (stdio, inside the container) the way an agent would: import diagram.json, correct it for
// Velxio's catalog, export .vlx / Wokwi JSON, compile the real sources. It does NOT run firmware: MCP has no run/serial/pin tools;
// firmware tests stay in simulation/velxio/run.mjs. Writes simulation/out/mcp/{transcript.json,summary.json,garden.vlx,export.wokwi.json}.
// Usage: node simulation/mcp/run.mjs [--no-compile]   env: VELXIO_CONTAINER (velxio)
// Exit: 0 ok, 1 a check failed, 2 BLOCKED (docker/container/MCP server unavailable; nothing proven).
import { readFileSync, writeFileSync, mkdirSync } from 'node:fs';
import { createHash } from 'node:crypto';
import { execFileSync } from 'node:child_process';
import { join, dirname } from 'node:path';
import { fileURLToPath } from 'node:url';
import { McpClient } from './client.mjs';
import { mapDiagram, canonical, BOARD_FQBN } from './circuit.mjs';
import { flattenSources } from '../velxio/sources.mjs';

const root = join(dirname(fileURLToPath(import.meta.url)), '..', '..');
const out = join(root, 'simulation', 'out', 'mcp');
const container = process.env.VELXIO_CONTAINER || 'velxio';
const doCompile = !process.argv.includes('--no-compile');
const blocked = (m) => { console.error('BLOCKED: ' + m + '; MCP evaluation NOT run (this is not a pass).'); process.exit(2); };
const fail = (m) => { console.error('FAIL: ' + m); process.exitCode = 1; };

try { execFileSync('docker', ['inspect', '--format', '{{.State.Running}}', container], { stdio: ['ignore', 'pipe', 'ignore'] }); } catch { blocked('docker or container "' + container + '" not available'); }
mkdirSync(out, { recursive: true });
const diagram = JSON.parse(readFileSync(join(root, 'diagram.json'), 'utf8'));
const target = mapDiagram(diagram);
const summary = { container, image: execFileSync('docker', ['inspect', '--format', '{{.Image}}', container]).toString().trim(), checks: [], notes: target.notes, unsupported: target.unsupported };
const check = (name, ok, detail) => { summary.checks.push({ name, ok, detail }); console.log((ok ? 'ok   ' : 'FAIL ') + name + (detail ? ' - ' + detail : '')); if (!ok) fail(name); };

const mcp = new McpClient(container);
try {
  let init;
  try { init = await mcp.initialize(); } catch (e) { blocked('MCP server did not start in the container: ' + e.message); }
  summary.server = init.serverInfo;
  const tools = await mcp.listTools();
  summary.tools = tools.map((t) => t.name);
  const hasRunTool = summary.tools.some((n) => /^(run|start|simulate|serial|gpio|read_pin|set_pin|test)/.test(n) && n !== 'run_project');
  check('server exposes no firmware run/serial/pin tool (run_project only compiles)', !hasRunTool, summary.tools.join(', '));

  const imported = await mcp.call('import_wokwi_json', { diagram_json: JSON.stringify(diagram) });
  summary.import = { board_fqbn: imported.board_fqbn, components: imported.components.length, connections: imported.connections.length };
  // Finding, not a failure of this repo: upstream does not know board-esp32-devkit-c-v4 and silently falls back to an AVR Uno.
  summary.findings = [{ name: 'import_wokwi_json board detection', got: imported.board_fqbn, wanted: BOARD_FQBN, upstream_gap: imported.board_fqbn !== BOARD_FQBN }];
  console.log('note ' + (imported.board_fqbn === BOARD_FQBN ? 'import detects the ESP32 board' : 'import_wokwi_json fell back to ' + imported.board_fqbn + ' for board-esp32-devkit-c-v4 (upstream gap, corrected via update_circuit)'));

  // Agent-style correction through update_circuit only.
  const touched = new Set(['esp', ...diagram.parts.filter((p) => !target.components.some((c) => c.id === p.id && c.type === p.type)).map((p) => p.id)]);
  const drop = imported.connections.filter((w) => touched.has(w.from_part) || touched.has(w.to_part));
  const updated = await mcp.call('update_circuit', {
    circuit: imported, board_fqbn: BOARD_FQBN, remove_component_ids: [...touched],
    remove_connections: drop.map(({ from_part, from_pin, to_part, to_pin }) => ({ from_part, from_pin, to_part, to_pin })),
    add_components: target.components.filter((c) => touched.has(c.id)),
    add_connections: target.connections.filter((w) => touched.has(w.from_part) || touched.has(w.to_part)),
  });
  const same = JSON.stringify(canonical(updated)) === JSON.stringify(canonical(target));
  if (!same) writeFileSync(join(out, 'mismatch.json'), JSON.stringify({ updated: canonical(updated), target: canonical(target) }, null, 2));
  check('update_circuit result equals the local mapping (circuit.mjs)', same, same ? undefined : 'see simulation/out/mcp/mismatch.json');
  const circuit = { board_fqbn: updated.board_fqbn, components: updated.components, connections: updated.connections, version: 1 };

  const files = flattenSources(root);
  const vlx = await mcp.call('export_vlx', { circuit, files, name: 'garden-os virtual lab (MCP export)' });
  writeFileSync(join(out, 'garden.vlx'), typeof vlx === 'string' ? vlx : JSON.stringify(vlx));
  const back = await mcp.call('import_vlx', { vlx_json: typeof vlx === 'string' ? vlx : JSON.stringify(vlx) });
  check('export_vlx -> import_vlx keeps the same wiring', JSON.stringify(canonical(back.circuit).connections) === JSON.stringify(canonical(circuit).connections));
  check('.vlx carries the real firmware sources', back.files.length === files.length && back.files.some((f) => f.name === 'garden.ino' && f.content.includes('GARDEN_LED_PROTOTYPE')), back.files.length + ' files');

  const wokwi = await mcp.call('export_wokwi_json', { circuit, author: 'garden-os' });
  writeFileSync(join(out, 'export.wokwi.json'), JSON.stringify(wokwi, null, 2));
  summary.export_wokwi = { parts: wokwi.parts.map((p) => p.type), connections: wokwi.connections.length };

  if (doCompile) {
    // Observed 2026-12-02 on the pinned image: the MCP compiler (arduino-cli) has no esp32:esp32 core installed, while the backend
    // route used by simulation/velxio/compile.mjs (/api/compile/start, board_kind esp32) uses the bundled ESP-IDF toolchain.
    // So an ESP32 compile through MCP is reported as a finding (success or not), and a trivial AVR compile shows the tool itself works.
    const bytes = (r) => (r.binary_content || r.hex_content || '').length;
    const t0 = Date.now();
    const esp = await mcp.call('compile_project', { files, board: BOARD_FQBN });
    const avr = await mcp.call('compile_project', { files: [{ name: 'probe.ino', content: 'void setup(){pinMode(13,OUTPUT);} void loop(){digitalWrite(13,HIGH);}' }], board: 'arduino:avr:uno' });
    summary.compile = {
      esp32_via_mcp: { success: !!esp.success, keys: Object.keys(esp), error: esp.error ?? null, stderr: String(esp.stderr || '').slice(0, 300), bytes: bytes(esp) },
      avr_probe_via_mcp: { success: !!avr.success, bytes: bytes(avr) },
      seconds: Math.round((Date.now() - t0) / 1000),
      fallback: 'node simulation/velxio/compile.mjs (POST /api/compile/start) or PlatformIO: sh simulation/run.sh',
    };
    check('compile_project works for a trivial AVR sketch (tool itself is alive)', !!avr.success);
    console.log('note ESP32 compile via MCP compile_project: ' + (esp.success ? 'success (' + bytes(esp) + ' chars)' : 'NOT available (' + String(esp.stderr || esp.error).split('\n')[0] + ')'));
  } else console.log('skip compile (--no-compile)');
} catch (e) {
  fail('MCP session error: ' + e.message);
} finally {
  writeFileSync(join(out, 'transcript.json'), JSON.stringify(mcp.transcript.map((t) => (t.msg.result?.structuredContent?.binary_content ? { ...t, msg: { ...t.msg, result: '[binary omitted]' } } : t)), null, 1));
  writeFileSync(join(out, 'summary.json'), JSON.stringify(summary, null, 2));
  mcp.close();
}
console.log('MCP evaluation ' + (process.exitCode ? 'FAILED' : 'OK') + ' (exercises circuit/compile tools only; no firmware was run, nothing here is hardware or electrical validation)');
