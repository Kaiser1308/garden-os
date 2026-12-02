// Minimal MCP stdio client (JSON-RPC 2.0, newline-delimited). No dependencies. Records every request/response.
// Transport: the image's SSE route (/mcp) is NOT mounted, so the server is started inside the container over stdio.
import { spawn } from 'node:child_process';

export const mcpCommand = (container) => ['docker', ['exec', '-i', '-w', '/app', container, 'python', '-c', "from app.mcp.server import mcp; mcp.run('stdio')"]];

export class McpClient {
  constructor(container, { timeoutMs = 120000 } = {}) {
    const [cmd, args] = mcpCommand(container);
    this.timeoutMs = timeoutMs; this.nextId = 1; this.pending = new Map(); this.transcript = []; this.buf = ''; this.stderr = '';
    this.proc = spawn(cmd, args, { stdio: ['pipe', 'pipe', 'pipe'] });
    this.proc.stdout.on('data', (d) => this.#onData(String(d)));
    this.proc.stderr.on('data', (d) => { this.stderr += String(d); });
    this.proc.on('exit', (code) => { for (const p of this.pending.values()) p.reject(new Error('MCP server exited (' + code + '): ' + this.stderr.slice(-300))); this.pending.clear(); });
  }
  #onData(s) {
    this.buf += s;
    let i;
    while ((i = this.buf.indexOf('\n')) >= 0) {
      const line = this.buf.slice(0, i).trim(); this.buf = this.buf.slice(i + 1);
      if (!line.startsWith('{')) continue; // log lines
      let m; try { m = JSON.parse(line); } catch { continue; }
      this.transcript.push({ dir: 'recv', msg: m });
      const p = this.pending.get(m.id);
      if (p) { this.pending.delete(m.id); m.error ? p.reject(new Error(JSON.stringify(m.error))) : p.resolve(m.result); }
    }
  }
  #send(msg) { this.transcript.push({ dir: 'send', msg }); this.proc.stdin.write(JSON.stringify(msg) + '\n'); }
  request(method, params) {
    const id = this.nextId++;
    return new Promise((resolve, reject) => {
      const t = setTimeout(() => { this.pending.delete(id); reject(new Error('MCP timeout: ' + method)); }, this.timeoutMs);
      this.pending.set(id, { resolve: (v) => { clearTimeout(t); resolve(v); }, reject: (e) => { clearTimeout(t); reject(e); } });
      this.#send({ jsonrpc: '2.0', id, method, params });
    });
  }
  async initialize() {
    const r = await this.request('initialize', { protocolVersion: '2024-11-05', capabilities: {}, clientInfo: { name: 'garden-os-sim', version: '1' } });
    this.#send({ jsonrpc: '2.0', method: 'notifications/initialized' });
    return r;
  }
  listTools() { return this.request('tools/list', {}).then((r) => r.tools); }
  async call(name, args) {
    const r = await this.request('tools/call', { name, arguments: args });
    if (r.isError) throw new Error(name + ': ' + JSON.stringify(r.content).slice(0, 500));
    if (r.structuredContent !== undefined) return r.structuredContent.result !== undefined && Object.keys(r.structuredContent).length === 1 ? r.structuredContent.result : r.structuredContent;
    return JSON.parse(r.content[0].text);
  }
  close() { try { this.proc.stdin.end(); this.proc.kill(); } catch {} }
}
