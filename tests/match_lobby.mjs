// The local lobby for tests that need its clock, or its death. Players reach it through a TCP front, so that it can go
// away without a goodbye; a control WebSocket takes one JSON command at a time and answers { done } or { error }:
//   { "do": "advance", "ms": n }  moves the lobby's clock
//   { "do": "stop" }              the lobby dies and every connection drops
//   { "do": "start" }             it runs again, with everything it had stored
//   { "do": "service" }           also answers { service }: "current" or "0.4.0"
//   { "do": "kept" }              also answers { kept }: the rows of rooms, invites and matches it holds
// With --service 0.4.0 it is the public service of that version.
//
// Run: node tests/match_lobby.mjs --port <players' port> --control <control port> [--service 0.4.0] [--log <file>]
//      [--until-stdin-ends]
import { appendFileSync } from 'node:fs';
import { createServer as createHttpServer } from 'node:http';
import { connect, createServer } from 'node:net';
import { pathToFileURL } from 'node:url';
import { parseArgs } from 'node:util';

import { startLobbyServer } from '../server/ssf2t-lobby/local/server.js';
import { Hub } from '../server/ssf2t-lobby/src/hub.js';
import { Hub as PublicHub } from '../server/ssf2t-lobby/test/public_0_4_0/hub.js';
import { upgrade } from '../server/ssf2t-lobby/local/ws.js';

const listen = (server, port) => new Promise((resolve, reject) => {
  server.once('error', reject);
  server.listen(port, '127.0.0.1', () => resolve(server.address().port));
});

const TABLES = "SELECT name FROM sqlite_master WHERE type = 'table' AND name NOT LIKE 'sqlite_%'";

const readTables = (sql) => sql.all(TABLES).map(({ name }) => ({ name, rows: sql.all(`SELECT * FROM ${name}`) }));

function writeTables(sql, tables) {
  for (const { name, rows } of tables) {
    for (const row of rows) {
      const columns = Object.keys(row);
      sql.run(`INSERT OR REPLACE INTO ${name} (${columns.join(', ')}) VALUES (${columns.map(() => '?').join(', ')})`,
        ...Object.values(row));
    }
  }
}

// The 0.4.0 service has no report dumps: every binary frame of its sockets is a relay frame.
class PublicService extends PublicHub {
  binary(conn, bytes) {
    this.relay(conn, bytes);
  }
}

const SERVICES = { current: Hub, '0.4.0': PublicService };
const KEPT = ['player_matches', 'invites', 'matches', 'match_telemetry', 'match_fights'];

export async function startMatchLobby({ port = 0, service = 'current', log = () => {} } = {}) {
  if (!SERVICES[service]) throw new Error(`unknown service ${service}`);
  const pairs = new Set();
  let ahead = 0;
  let lobby = null;
  let tables = [];

  const start = async () => {
    if (lobby) return;
    const next = await startLobbyServer({ port: 0, db: ':memory:', verbose: true, log, Service: SERVICES[service] });
    next.host.now = () => Date.now() + ahead;
    writeTables(next.host.sql, tables);
    next.hub.reconcileSeats();
    lobby = next;
  };
  const stop = async () => {
    if (!lobby) return;
    const old = lobby;
    lobby = null;
    tables = readTables(old.host.sql);
    const closed = old.close();
    for (const pair of pairs) pair.end();
    await closed;
  };
  const advance = (ms) => {
    ahead += ms;
    const { host, hub } = lobby;
    if (host.alarmAt === null) return;
    if (host.alarmAt <= host.now()) hub.alarm();
    else host.setAlarm(host.alarmAt);
  };

  const front = createServer((player) => {
    if (!lobby) return player.destroy();
    const inside = connect(lobby.port, '127.0.0.1');
    const pair = { end() { pairs.delete(pair); player.destroy(); inside.destroy(); } };
    pairs.add(pair);
    for (const socket of [player, inside]) {
      socket.setNoDelay(true);
      socket.on('error', pair.end);
      socket.on('close', pair.end);
    }
    player.pipe(inside);
    inside.pipe(player);
  });

  await start();
  const players = await listen(front, port);
  return {
    port: players,
    service,
    start,
    stop,
    advance,
    kept: () => KEPT.reduce((sum, name) => sum + lobby.host.sql.get(`SELECT COUNT(*) AS n FROM ${name}`).n, 0),
    connections: () => lobby.host.conns.size,
    close: async () => {
      await stop();
      await new Promise((done) => front.close(done));
    },
  };
}

async function serveControl(lobby, port) {
  const server = createHttpServer((request, response) => response.writeHead(404).end());
  server.on('upgrade', (request, socket) => {
    let last = Promise.resolve();
    const transport = upgrade(request, socket, {
      onText(text) {
        if (text === 'ping') return transport.send('pong');
        last = last.then(async () => {
          const command = JSON.parse(text);
          if (command.do === 'advance') lobby.advance(command.ms);
          else if (command.do === 'stop') await lobby.stop();
          else if (command.do === 'start') await lobby.start();
          else if (!['service', 'kept'].includes(command.do)) throw new Error(`unknown command ${command.do}`);
          transport.send(JSON.stringify({ done: command.do, service: lobby.service,
            ...(command.do === 'kept' && { kept: lobby.kept() }) }));
        }).catch((error) => transport.send(JSON.stringify({ error: String(error) })));
      },
      onClose() {},
    });
    if (!transport) socket.destroy();
  });
  return listen(server, port);
}

if (process.argv[1] && import.meta.url === pathToFileURL(process.argv[1]).href) {
  const { values } = parseArgs({
    options: { port: { type: 'string' }, control: { type: 'string' }, log: { type: 'string', default: '' },
      service: { type: 'string', default: 'current' }, 'until-stdin-ends': { type: 'boolean' } },
  });
  const log = values.log ? (text) => appendFileSync(values.log, `${text}\n`) : () => {};
  if (values['until-stdin-ends']) process.stdin.on('end', () => process.exit(0)).resume();
  const lobby = await startMatchLobby({ port: Number(values.port), service: values.service, log });
  const control = await serveControl(lobby, Number(values.control));
  console.log(`players ws://127.0.0.1:${lobby.port}/ control ws://127.0.0.1:${control}/`);
}
