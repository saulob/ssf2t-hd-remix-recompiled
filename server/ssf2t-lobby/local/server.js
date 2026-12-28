#!/usr/bin/env node
// Development service: the Worker's hub over node:http and node:sqlite, without Cloudflare.
//   node server/ssf2t-lobby/local/server.js [--host 127.0.0.1] [--port 8791] [--db <file>|:memory:] [--verbose]
//                                          [--test-admin]
// Instances reach it with SSF2T_LOBBY=ws://127.0.0.1:8791/ in their environment. Loopback clients are exempt from the
// per-address limits. With a --db file, players and friendships survive restarts; matches and presence never do. With
// --test-admin the dashboard answers under /admin with SSF2T_TEST_ADMIN_TOKEN, so a test can act as the developer.
import { createServer } from 'node:http';
import { pathToFileURL } from 'node:url';
import { parseArgs } from 'node:util';

import { handleAdmin, isAdminPath } from '../src/admin.js';
import { Hub } from '../src/hub.js';
import { INCIDENT } from '../src/incidents.js';
import { PROTOCOL, RELAY, SERVICE, WORKER_BUILD } from '../src/protocol.js';
import { LocalConn, LocalHost, sqliteStore } from './host.js';
import { upgrade } from './ws.js';

// What a log line may show of a message: no credential and nothing a player wrote.
const HIDDEN = new Set(['token', 'receipt', 'log_text', 'description', 'player_message', 'report']);
export function describe(text) {
  try {
    return JSON.stringify(JSON.parse(text, (key, value) => (HIDDEN.has(key) ? '<hidden>' : value))).slice(0, 300);
  } catch {
    return `<${text.length} characters that are not JSON>`;
  }
}

// What the Worker's dashboard reaches through its Durable Object, here straight from the hub.
export const adminSource = (hub) => ({
  summary: async () => hub.metricsSummary(),
  history: async (days, recent) => hub.metricsHistory(days, recent),
  incidents: async () => hub.incidentList(),
  incident: async (ticket) => hub.incidentForAdmin(ticket),
  incidentDump: async (ticket) => hub.incidentDump(ticket),
  setIncidentStatus: async (ticket, change) => hub.setIncidentStatus(ticket, change),
  deleteIncident: async (ticket) => hub.deleteIncident(ticket),
});

async function serveAdmin(req, res, hub, token) {
  const chunks = [];
  for await (const chunk of req) chunks.push(chunk);
  const headers = new Headers();
  if (req.headers.authorization) headers.set('Authorization', req.headers.authorization);
  const request = new Request(new URL(req.url, 'http://local'), { method: req.method, headers,
    body: ['GET', 'HEAD'].includes(req.method) ? undefined : Buffer.concat(chunks) });
  const answer = await handleAdmin(request, { SSF2T_DASHBOARD_TOKEN: token }, adminSource(hub));
  const body = Buffer.from(await answer.arrayBuffer());
  res.writeHead(answer.status, { ...Object.fromEntries(answer.headers), 'Content-Length': body.length });
  res.end(body);
}

export function startLobbyServer({ host: address = '127.0.0.1', port = 8791, db = ':memory:', verbose = false,
  adminToken = null, log = () => {}, Service = Hub } = {}) {
  const host = new LocalHost(sqliteStore(db), { log });
  const hub = new Service(host, { local: true });
  host.onAlarm = () => hub.alarm();
  let stopped = false;

  const server = createServer((req, res) => {
    const path = new URL(req.url, 'http://local').pathname;
    if (adminToken && isAdminPath(path)) {
      serveAdmin(req, res, hub, adminToken).catch((error) => {
        log(`admin: ${error?.message ?? error}`);
        if (!res.headersSent) res.writeHead(500);
        res.end();
      });
      return;
    }
    const found = path === '/' || path === '/health';
    res.statusCode = found ? 200 : 404;
    res.setHeader('Content-Type', 'application/json');
    res.end(JSON.stringify(found ? { service: SERVICE, protocol: PROTOCOL, status: 'ok', worker_build: WORKER_BUILD,
      relay_supported: true, relay_max_payload: RELAY.maxPayload } : { error: 'not_found' }));
  });

  server.on('upgrade', (req, socket) => {
    const ip = req.socket.remoteAddress?.replace(/^::ffff:/, '') ?? '';
    const first = hub.admit(ip);
    if (!first) return socket.end('HTTP/1.1 429 Too Many Requests\r\nConnection: close\r\n\r\n');
    let conn = null;
    const transport = upgrade(req, socket, {
      maxMessage: INCIDENT.frameChars * 3,
      onText(text) {
        if (stopped) return;
        if (text === 'ping') return transport.send('pong');
        if (verbose) log(`<- ${first.cid} ${describe(text)}`);
        hub.message(conn, text);
      },
      onBinary(bytes) {
        if (!stopped) hub.binary(conn, bytes);
      },
      onClose() {
        if (!conn || stopped) return;
        hub.closed(conn);
        host.conns.delete(conn);
      },
    });
    if (!transport) return socket.end('HTTP/1.1 400 Bad Request\r\nConnection: close\r\n\r\n');
    const send = transport.send;
    transport.send = (text) => {
      if (verbose) log(`-> ${first.cid} ${describe(text)}`);
      send(text);
    };
    conn = new LocalConn(transport);
    conn.setAttachment(first);
    host.conns.add(conn);
  });

  return new Promise((resolve) => {
    server.listen(port, address, () => {
      resolve({
        port: server.address().port,
        hub,
        host,
        close: () => new Promise((done) => {
          stopped = true;
          if (host.timer) clearTimeout(host.timer);
          for (const conn of host.conns) conn.close(1001, 'server stopping');
          server.close(() => {
            host.sql.close();
            done();
          });
          server.closeAllConnections?.();
        }),
      });
    });
  });
}

if (process.argv[1] && import.meta.url === pathToFileURL(process.argv[1]).href) {
  const { values } = parseArgs({
    options: {
      host: { type: 'string', default: '127.0.0.1' },
      port: { type: 'string', default: '8791' },
      db: { type: 'string', default: ':memory:' },
      verbose: { type: 'boolean', default: false },
      'test-admin': { type: 'boolean', default: false },
    },
  });
  const adminToken = values['test-admin'] ? process.env.SSF2T_TEST_ADMIN_TOKEN ?? '' : null;
  if (adminToken !== null && adminToken.length < 16) throw new Error('--test-admin needs SSF2T_TEST_ADMIN_TOKEN of 16 characters or more');
  const log = (text) => console.log(`${new Date().toISOString().slice(11, 23)} ${text}`);
  const started = await startLobbyServer({ host: values.host, port: Number(values.port), db: values.db,
    verbose: values.verbose, adminToken, log });
  log(`ssf2t lobby on ws://${values.host}:${started.port}/ (database ${values.db}); Ctrl+C stops it`);
}
