// MINIDUMP: crash dumps of problem reports: announcing, uploading in parts, resuming, limits, storage, retention, deletion
// and the way to the dashboard. Every dump here is synthetic.
import assert from 'node:assert/strict';
import { createHash } from 'node:crypto';
import { mkdtempSync, rmSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { test } from 'node:test';

import { PROTECTION } from '../src/abuse.js';
import { internalIncidentRoute } from '../src/admin.js';
import { DUMP_FRAME, INCIDENT, IncidentDesk, dumpDownloadName, isWholeMinidump } from '../src/incidents.js';
import { CAPABILITIES, GAME_ID, PROTOCOL } from '../src/protocol.js';
import { Hub } from '../src/hub.js';
import { describe, startLobbyServer } from '../local/server.js';
import { LocalHost, sqliteStore } from '../local/host.js';
import { TOKEN, adminRequest, bugsPage } from './dom.js';
import { Client, identity, makeHub } from './harness.js';

const CHUNK = INCIDENT.dumpChunkBytes;
const HOUR = 3600 * 1000;
const MARKER = 'UNIQUE-DUMP-MARKER-5520';

const report = (extra = {}) => ({
  description: 'The game closed when the match started',
  launcher_version: '0.4.0',
  guest: 'tu023',
  platform: 'Windows',
  operating_system: 'Windows 11 (build 26200)',
  runtime: 'ReXGlue SDK 0.15.0',
  log_file: 'ssf2t_hd_remix_012.log',
  log_clipped: 'no',
  log_text: 'line one\nline two\n',
  ...extra,
});

// A minidump of `size` bytes with one stream that reaches its end; the rest is a pattern no two chunks share.
function minidump(size = 150000, seed = 7) {
  const bytes = new Uint8Array(size);
  for (let i = 0; i < size; i++) bytes[i] = (i * 31 + (i >> 8) * seed + seed) & 0xff;
  const head = new DataView(bytes.buffer);
  [0x504d444d, 0xa793, 1, 32, 0, 0, 0, 0, 15, size - 44, 44].forEach((value, i) => head.setUint32(i * 4, value, true));
  return bytes;
}

const announced = (dump, extra) => report({ dump_file: 'ssf2t_hd_remix_012.dmp', dump_bytes: dump.length, ...extra });
const frame = (data) => Uint8Array.from([...DUMP_FRAME.magic, DUMP_FRAME.version, DUMP_FRAME.chunk, ...data]);
const digest = (bytes) => createHash('sha256').update(bytes).digest('hex');

function filed(env, n = 1, body = report()) {
  const client = env.connect(identity(n), { ip: `203.0.113.${n}` });
  client.hello({ presence: false });
  const answer = client.call('incident.file', body);
  assert.equal(answer.code, 'ok');
  return { client, answer, claim: { ticket: answer.ticket, receipt: answer.receipt } };
}

let address = 0;
const stranger = (env) => env.connect(identity(90), { ip: `198.51.100.${++address % 250}` });

function pour(client, dump, from = 0, to = dump.length, chunk = CHUNK) {
  for (let at = from; at < to; at += chunk) client.binaryFrame(frame(dump.subarray(at, Math.min(at + chunk, to))));
}

function upload(client, claim, dump) {
  const begun = client.call('incident.dump', claim);
  assert.equal(begun.code, 'ok');
  pour(client, dump, begun.stored);
  return client.call('incident.dump_end', claim);
}

const dumpRow = (env, ticket) => env.host.sql.get('SELECT * FROM incident_dumps WHERE ticket = ?', ticket);
const chunkCount = (env, ticket) => env.host.sql.get('SELECT COUNT(*) AS n FROM incident_dump_chunks WHERE ticket = ?', ticket).n;
const summary = (env, ticket) => env.hub.incidents.dumpSummary(ticket);

// ---- compatibility ----

test('MINIDUMP: the service announces crash_dumps and the protocol number stays 3', () => {
  assert.equal(CAPABILITIES.crash_dumps, true);
  assert.equal(PROTOCOL, 3);
  assert.equal(makeHub().connect(identity(1)).hello().capabilities.crash_dumps, true);
});

test('MINIDUMP: a report without a dump is answered and stored as before', () => {
  const env = makeHub();
  const { answer } = filed(env);
  assert.deepEqual(Object.keys(answer).sort(), ['code', 're', 'receipt', 'submitted_at', 'ticket']);
  assert.equal(env.host.sql.get('SELECT COUNT(*) AS n FROM incident_dumps').n, 0);
  assert.deepEqual(summary(env, answer.ticket), { dump_status: 'none', dump_file: '', dump_bytes: 0, dump_stored_bytes: 0 });
});

// ---- upload ----

test('MINIDUMP: a dump arrives in parts and the dashboard downloads the same bytes', async () => {
  const env = makeHub();
  const dump = minidump();
  const { client, answer, claim } = filed(env, 1, announced(dump));
  assert.equal(answer.dump, 'expected');
  const ended = upload(client, claim, dump);
  assert.deepEqual([ended.code, ended.stored, ended.bytes, ended.complete], ['ok', dump.length, dump.length, true]);
  assert.equal(chunkCount(env, claim.ticket), Math.ceil(dump.length / CHUNK));
  const got = await adminRequest(env, `/admin/api/incidents/${claim.ticket}/dump`);
  assert.equal(got.status, 200);
  assert.equal(digest(new Uint8Array(await got.arrayBuffer())), digest(dump));
  assert.equal(got.headers.get('Content-Type'), 'application/octet-stream');
  assert.equal(got.headers.get('Cache-Control'), 'no-store');
  assert.equal(got.headers.get('Content-Disposition'), `attachment; filename="${claim.ticket}-ssf2t_hd_remix_012.dmp"`);
  assert.equal(await (await adminRequest(env, `/admin/api/incidents/${claim.ticket}/log`)).text(), report().log_text);
});

test('MINIDUMP: an interrupted upload is shown as unfinished and goes on from the first missing byte', async () => {
  const env = makeHub();
  const dump = minidump(CHUNK * 3 + 100);
  const { client, claim } = filed(env, 1, announced(dump));
  client.call('incident.dump', claim);
  pour(client, dump, 0, CHUNK * 2);
  client.drop();
  assert.deepEqual(summary(env, claim.ticket),
    { dump_status: 'uploading', dump_file: 'ssf2t_hd_remix_012.dmp', dump_bytes: dump.length, dump_stored_bytes: CHUNK * 2 });
  assert.equal((await adminRequest(env, `/admin/api/incidents/${claim.ticket}/dump`)).status, 404);
  const again = stranger(env);
  const begun = again.call('incident.dump', claim);
  assert.deepEqual([begun.stored, begun.bytes, begun.complete], [CHUNK * 2, dump.length, false]);
  pour(again, dump, begun.stored);
  assert.equal(again.call('incident.dump_end', claim).code, 'ok');
  assert.equal(digest(env.hub.incidentDump(claim.ticket)), digest(dump));
});

test('MINIDUMP: an upload with missing bytes does not finish and says how many arrived', () => {
  const env = makeHub();
  const dump = minidump(CHUNK * 2);
  const { client, claim } = filed(env, 1, announced(dump));
  client.call('incident.dump', claim);
  pour(client, dump, 0, CHUNK);
  const ended = client.call('incident.dump_end', claim);
  assert.deepEqual([ended.code, ended.stored], ['dump_incomplete', CHUNK]);
  assert.equal(summary(env, claim.ticket).dump_status, 'uploading');
  assert.equal(env.hub.incidentDump(claim.ticket), null);
});

test('MINIDUMP: sending a finished dump again stores nothing and files no second report', () => {
  const env = makeHub();
  const dump = minidump();
  const { client, claim } = filed(env, 1, announced(dump));
  upload(client, claim, dump);
  const before = [chunkCount(env, claim.ticket), dumpRow(env, claim.ticket)];
  const begun = client.call('incident.dump', claim);
  assert.deepEqual([begun.stored, begun.complete], [dump.length, true]);
  assert.equal(client.call('incident.dump_end', claim).complete, true);
  assert.deepEqual([chunkCount(env, claim.ticket), dumpRow(env, claim.ticket)], before);
  assert.equal(env.host.sql.get('SELECT COUNT(*) AS n FROM incidents').n, 1);
  assert.equal(env.hub.metrics.pending.get('incident_dump_stored'), 1);
});

test('MINIDUMP: two connections of one upload never mix their bytes', () => {
  const env = makeHub();
  const dump = minidump(CHUNK * 4);
  const { client: first, claim } = filed(env, 1, announced(dump));
  first.call('incident.dump', claim);
  pour(first, dump, 0, CHUNK);
  const second = stranger(env);
  assert.equal(second.call('incident.dump', claim).stored, CHUNK);
  pour(second, dump, CHUNK, CHUNK * 2);
  // The first connection is behind now, so what it still sends belongs nowhere.
  pour(first, minidump(CHUNK * 4, 99), CHUNK, CHUNK * 3);
  assert.equal(summary(env, claim.ticket).dump_stored_bytes, CHUNK * 2);
  assert.equal(first.call('incident.dump_end', claim).code, 'dump_incomplete');
  pour(second, dump, CHUNK * 2);
  assert.equal(second.call('incident.dump_end', claim).code, 'ok');
  assert.equal(digest(env.hub.incidentDump(claim.ticket)), digest(dump));
});

// ---- what is refused ----

test('MINIDUMP: bytes that are no minidump are refused and the report stays', () => {
  const env = makeHub();
  const text = new TextEncoder().encode(`MZ this is no dump ${MARKER} `.repeat(10));
  const { client, claim } = filed(env, 1, announced(text));
  assert.deepEqual([upload(client, claim, text).code, chunkCount(env, claim.ticket)], ['bad_request', 0]);
  assert.equal(client.closedWith, null);
  assert.equal(env.hub.incidentForAdmin(claim.ticket).log_text, report().log_text);
});

test('MINIDUMP: a dump cut short is refused even when its announced size arrived', () => {
  const env = makeHub();
  const cut = minidump(CHUNK * 2).subarray(0, CHUNK + 500);
  const { client, claim } = filed(env, 1, announced(cut));
  const ended = upload(client, claim, cut);
  assert.deepEqual([ended.code, ended.detail], ['bad_request', 'not a minidump']);
  assert.deepEqual([dumpRow(env, claim.ticket), chunkCount(env, claim.ticket)], [undefined, 0]);
  assert.ok(env.hub.incidentForAdmin(claim.ticket));
});

test('MINIDUMP: a whole minidump has its version, its directory and every stream inside the file', () => {
  const good = minidump(4000);
  const judge = (bytes) => isWholeMinidump(bytes.length, (at, length) => (at + length <= bytes.length ? bytes.subarray(at, at + length) : null));
  const changed = (index, value) => {
    const copy = good.slice();
    new DataView(copy.buffer).setUint32(index * 4, value, true);
    return judge(copy);
  };
  assert.equal(judge(good), true);
  for (const [index, value] of [[0, 0x46464952], [1, 0x1234], [2, 0], [2, 5000], [3, 3990], [3, 0xffffffff], [9, 4000], [10, 0xfffffff0]]) {
    assert.equal(changed(index, value), false, `field ${index}`);
  }
  assert.equal(judge(good.subarray(0, 20)), false);
});

test('MINIDUMP: sizes over the limits are refused, the largest dump is taken', () => {
  const env = makeHub();
  const { client } = filed(env);
  const announce = (fields) => {
    const { code, detail } = client.call('incident.file', report(fields));
    return [code, detail];
  };
  const dump_file = 'ssf2t_hd_remix_012.dmp';
  assert.equal(announce({ dump_file, dump_bytes: INCIDENT.dumpBytes + 1 })[0], 'too_large');
  for (const fields of [{ dump_file, dump_bytes: 31 }, { dump_file, dump_bytes: 1.5 }, { dump_file, dump_bytes: '4096' }, { dump_file },
    { dump_bytes: 4096 }]) {
    assert.equal(announce(fields)[0], 'bad_request', JSON.stringify(fields));
  }
  assert.equal(env.host.sql.get('SELECT COUNT(*) AS n FROM incidents').n, 1);
  const largest = minidump(INCIDENT.dumpBytes);
  const taken = filed(env, 2, announced(largest));
  assert.equal(upload(taken.client, taken.claim, largest).code, 'ok');
  assert.equal(digest(env.hub.incidentDump(taken.claim.ticket)), digest(largest));
});

test('MINIDUMP: a part over 64 KiB, bytes past the announced size and bytes nobody announced close the connection', () => {
  const env = makeHub();
  const dump = minidump(CHUNK + 10);
  const wrong = [(client) => pour(client, minidump(CHUNK * 2), 0, CHUNK + 1, CHUNK + 1),
    (client) => { pour(client, dump); client.binaryFrame(frame([1])); },
    (client) => client.binaryFrame(Uint8Array.from([0x44, 0x49, 2, 1, 5])),
    (client) => client.binaryFrame(frame([]))];
  wrong.forEach((act, i) => {
    const { client, claim } = filed(env, i + 1, announced(dump));
    client.call('incident.dump', claim);
    act(client);
    assert.equal(client.closedWith?.code, 1008, `case ${i}`);
  });
  const { client } = filed(env, 9);
  client.binaryFrame(frame(dump.subarray(0, 100)));
  assert.equal(client.closedWith?.code, 1008);
});

test('MINIDUMP: only the dump of the selected log can be announced', () => {
  const env = makeHub();
  const { client } = filed(env);
  for (const name of ['ssf2t_hd_remix_013.dmp', 'ssf2t_hd_remix_012_2.dmp', '../ssf2t_hd_remix_012.dmp', 'other.dmp', '', 7]) {
    assert.equal(client.call('incident.file', report({ dump_file: name, dump_bytes: 4096 })).code, 'bad_request', String(name));
  }
  assert.equal(env.host.sql.get('SELECT COUNT(*) AS n FROM incident_dumps').n, 0);
});

test('MINIDUMP: a wrong receipt and an unknown report get the same answer and store nothing', () => {
  const env = makeHub();
  const dump = minidump();
  const { claim } = filed(env, 1, announced(dump));
  const other = filed(env, 2, announced(dump));
  const wrong = [{ ...claim, receipt: '0'.repeat(64) }, { ticket: 'SSF2-ABCDEF', receipt: claim.receipt }, { ticket: claim.ticket },
    { ticket: claim.ticket, receipt: other.claim.receipt }, { ...claim, extra: 1 }];
  for (const op of ['incident.dump', 'incident.dump_end']) {
    const answers = wrong.map((given) => {
      const client = stranger(env);
      const { re, ...answer } = client.call(op, given);
      client.binaryFrame(frame(dump.subarray(0, 100)));
      return JSON.stringify(answer);
    });
    assert.deepEqual(new Set(answers), new Set(['{"code":"not_found"}']));
  }
  assert.equal(chunkCount(env, claim.ticket), 0);
});

test('MINIDUMP: a report filed without a dump takes none later', () => {
  const env = makeHub();
  const { client, claim } = filed(env);
  assert.equal(client.call('incident.dump', claim).code, 'bad_request');
  assert.equal(client.call('incident.dump_end', claim).code, 'bad_request');
});

test('MINIDUMP: the player answer to a test request carries no dump and leaves the stored one alone', () => {
  const env = makeHub();
  const dump = minidump();
  const { client, claim } = filed(env, 1, announced(dump));
  upload(client, claim, dump);
  const before = [dumpRow(env, claim.ticket), chunkCount(env, claim.ticket)];
  const revision = env.hub.setIncidentStatus(claim.ticket,
    { status: 'awaiting_player_test', fixed_version: '', player_message: 'Please test' }).status_updated_at;
  const answer = { ...claim, revision, result: 'fixed' };
  assert.equal(client.call('incident.feedback', { ...answer, dump_file: 'ssf2t_hd_remix_012.dmp', dump_bytes: 4096 }).code, 'bad_request');
  assert.equal(client.call('incident.feedback', answer).code, 'ok');
  assert.deepEqual([dumpRow(env, claim.ticket), chunkCount(env, claim.ticket)], before);
  client.binaryFrame(frame(dump.subarray(0, 100)));
  assert.equal(client.closedWith?.code, 1008);
  assert.deepEqual([dumpRow(env, claim.ticket), chunkCount(env, claim.ticket)], before);
});

test('MINIDUMP: uploads have a limit per address, apart from filing and lookups', () => {
  const env = makeHub();
  const { claim } = filed(env, 1, announced(minidump()));
  const client = env.connect(identity(1), { ip: '192.0.2.4' });
  const codes = Array.from({ length: PROTECTION.incidentDumpAddress.burst + 1 }, () => client.call('incident.dump', claim).code);
  assert.deepEqual([codes.slice(0, -1).every((code) => code === 'ok'), codes.at(-1)], [true, 'limit']);
  assert.equal(client.call('incident.status', { reports: [claim] }).code, 'ok');
});

test('MINIDUMP: past the daily dump limit a report is taken without its dump', () => {
  const env = makeHub();
  env.host.sql.run(`WITH RECURSIVE n(i) AS (SELECT 1 UNION ALL SELECT i + 1 FROM n WHERE i < ?)
    INSERT INTO incident_quota (account_key, address_key, ms, dump) SELECT 'k', 'a', ?, 1 FROM n`, INCIDENT.dumpsPerDay, env.clock.now);
  const { client, answer, claim } = filed(env, 1, announced(minidump()));
  assert.equal(answer.dump, 'refused');
  assert.equal(client.call('incident.dump', claim).code, 'bad_request');
  assert.equal(env.hub.metrics.pending.get('incident_dump_limited'), 1);
  env.advance(25 * HOUR);
  assert.equal(filed(env, 2, announced(minidump())).answer.dump, 'expected');
});

// ---- storage ----

test('MINIDUMP: a store that fails while writing keeps the report and the lobby, and the upload goes on later', () => {
  const env = makeHub();
  const dump = minidump(CHUNK * 2);
  const { client, claim } = filed(env, 1, announced(dump));
  client.call('incident.dump', claim);
  const { run } = env.host.sql;
  env.host.sql.run = (query, ...args) => {
    if (query.includes('INTO incident_dump_chunks')) throw new Error('database or disk is full: SQLITE_FULL');
    return run(query, ...args);
  };
  pour(client, dump);
  assert.equal(client.closedWith, null);
  assert.equal(client.call('incident.dump_end', claim).code, 'dump_incomplete');
  assert.equal(client.call('friends.list').code, 'ok');
  assert.ok(env.hub.incidentForAdmin(claim.ticket));
  env.host.sql.run = run;
  assert.equal(upload(client, claim, dump).code, 'ok');
  assert.equal(digest(env.hub.incidentDump(claim.ticket)), digest(dump));
});

test('MINIDUMP: an object that restarts keeps the stored part and takes the rest', () => {
  const folder = mkdtempSync(join(tmpdir(), 'ssf2t-dumps-'));
  const dump = minidump(CHUNK * 3);
  try {
    const env = makeHub({ db: join(folder, 'lobby.db') });
    const { client, claim } = filed(env, 1, announced(dump));
    client.call('incident.dump', claim);
    pour(client, dump, 0, CHUNK);
    env.host.sql.close();
    const host = new LocalHost(sqliteStore(join(folder, 'lobby.db')), { now: () => env.clock.now });
    try {
      const hub = new Hub(host);
      const again = new Client(hub, host, identity(1));
      assert.equal(again.call('incident.dump', claim).stored, CHUNK);
      pour(again, dump, CHUNK);
      assert.equal(again.call('incident.dump_end', claim).code, 'ok');
      assert.equal(digest(hub.incidentDump(claim.ticket)), digest(dump));
    } finally {
      host.sql.close();
    }
  } finally {
    rmSync(folder, { recursive: true, force: true });
  }
});

test('MINIDUMP: deleting a report deletes its dump, chunks included, and no other', async () => {
  const env = makeHub();
  const dump = minidump();
  const mine = filed(env, 1, announced(dump));
  const other = filed(env, 2, announced(dump));
  upload(mine.client, mine.claim, dump);
  upload(other.client, other.claim, dump);
  assert.equal((await adminRequest(env, `/admin/api/incidents/${mine.claim.ticket}`, { method: 'DELETE' })).status, 200);
  assert.deepEqual([dumpRow(env, mine.claim.ticket), chunkCount(env, mine.claim.ticket)], [undefined, 0]);
  assert.equal((await adminRequest(env, `/admin/api/incidents/${mine.claim.ticket}/dump`)).status, 404);
  assert.equal(digest(env.hub.incidentDump(other.claim.ticket)), digest(dump));
});

test('MINIDUMP: a report deleted during its upload takes no more bytes', () => {
  const env = makeHub();
  const dump = minidump(CHUNK * 3);
  const { client, claim } = filed(env, 1, announced(dump));
  client.call('incident.dump', claim);
  pour(client, dump, 0, CHUNK);
  env.hub.deleteIncident(claim.ticket);
  pour(client, dump, CHUNK);
  assert.equal(client.closedWith, null);
  assert.equal(env.host.sql.get('SELECT COUNT(*) AS n FROM incident_dump_chunks').n, 0);
  assert.equal(client.call('incident.dump_end', claim).code, 'not_found');
});

const TICKETS = 'ABCDEFGHJKLMNPQRSTUVWXYZ23456789';
const ticketOf = (n) => `SSF2-ZZZ${TICKETS[n >> 10]}${TICKETS[(n >> 5) & 31]}${TICKETS[n & 31]}`;
function store(env, n, bytes, { chunk = true, complete = false } = {}) {
  const ticket = ticketOf(n);
  env.hub.incidents.file(report(), ticket, 'a', 'b', env.clock.now + n, bytes ? { file: 'ssf2t_hd_remix_012.dmp', bytes } : null);
  if (bytes && chunk) env.hub.incidents.appendDump(ticket, 0, minidump(100));
  if (complete) env.host.sql.run('UPDATE incident_dumps SET complete = 1 WHERE ticket = ?', ticket);
  return ticket;
}
const orphans = (env) => env.host.sql.get(`SELECT COUNT(*) AS n FROM incident_dump_chunks WHERE ticket NOT IN
  (SELECT d.ticket FROM incident_dumps d JOIN incidents i ON i.ticket = d.ticket)`).n;

test('MINIDUMP: a report rotated out takes its dump and chunks with it', () => {
  const env = makeHub();
  const oldest = store(env, 0, 4096);
  assert.equal(chunkCount(env, oldest), 1);
  for (let n = 1; n <= INCIDENT.kept; n++) store(env, n, 0);
  assert.equal(env.hub.incidents.get(oldest), null);
  assert.deepEqual([dumpRow(env, oldest), chunkCount(env, oldest), orphans(env)], [undefined, 0, 0]);
});

test('MINIDUMP: the newest dumps are kept, by number and by total size, and older reports keep their logs', () => {
  const env = makeHub();
  const trim = () => env.hub.incidents.trimDumps(env.clock.now);
  const tickets = Array.from({ length: INCIDENT.dumpsKept + 1 }, (_, n) => store(env, n, 4096, { complete: true }));
  trim();
  assert.equal(env.host.sql.get('SELECT COUNT(*) AS n FROM incident_dumps').n, INCIDENT.dumpsKept);
  assert.equal(dumpRow(env, tickets[0]), undefined);
  assert.ok(env.hub.incidents.get(tickets[0]));
  const big = Math.floor(INCIDENT.dumpTotalBytes / INCIDENT.dumpBytes);
  for (let n = 0; n <= big; n++) store(env, 200 + n, INCIDENT.dumpBytes, { complete: true });
  trim();
  assert.ok(env.host.sql.get('SELECT SUM(bytes) AS n FROM incident_dumps').n <= INCIDENT.dumpTotalBytes);
  assert.ok(dumpRow(env, ticketOf(200 + big)));
  assert.equal(orphans(env), 0);
});

test('MINIDUMP: uploads that are only announced push out no stored dump and share a budget of their own', () => {
  const env = makeHub();
  const stored = store(env, 0, INCIDENT.dumpBytes, { complete: true });
  const slots = Math.floor(INCIDENT.dumpPendingBytes / INCIDENT.dumpBytes);
  const many = INCIDENT.dumpsKept + Math.floor(INCIDENT.dumpTotalBytes / INCIDENT.dumpBytes);
  for (let n = 1; n <= many; n++) store(env, n, INCIDENT.dumpBytes, { chunk: false });
  assert.ok(dumpRow(env, stored));
  assert.equal(chunkCount(env, stored), 1);
  assert.equal(env.host.sql.get('SELECT COUNT(*) AS n FROM incident_dumps WHERE complete = 0').n, slots);
  assert.ok(dumpRow(env, ticketOf(many)));
  assert.equal(orphans(env), 0);
});

test('MINIDUMP: finishing an upload keeps the finished dumps within their total size at once', () => {
  const env = makeHub();
  const big = Math.floor(INCIDENT.dumpTotalBytes / INCIDENT.dumpBytes);
  const oldest = store(env, 0, INCIDENT.dumpBytes, { complete: true });
  for (let n = 1; n < big; n++) store(env, n, INCIDENT.dumpBytes, { complete: true });
  env.advance(HOUR);
  const dump = minidump();
  const { client, claim } = filed(env, 1, announced(dump));
  assert.ok(dumpRow(env, oldest));
  assert.equal(upload(client, claim, dump).code, 'ok');
  assert.equal(dumpRow(env, oldest), undefined);
  assert.equal(digest(env.hub.incidentDump(claim.ticket)), digest(dump));
});

test('MINIDUMP: a part shorter than a chunk that does not end the dump closes the connection and stores nothing', () => {
  const env = makeHub();
  const dump = minidump(CHUNK * 2);
  for (const [n, size] of [[1, 4], [2, 40], [3, CHUNK - 1]]) {
    const { client, claim } = filed(env, n, announced(dump));
    client.call('incident.dump', claim);
    client.binaryFrame(frame(dump.subarray(0, size)));
    assert.equal(client.closedWith?.code, 1008, `${size} bytes`);
    assert.equal(chunkCount(env, claim.ticket), 0);
  }
});

test('MINIDUMP: an abandoned upload is dropped after a day without another report, a finished one stays', () => {
  const env = makeHub();
  const dump = minidump();
  const done = filed(env, 1, announced(dump));
  upload(done.client, done.claim, dump);
  const left = filed(env, 2, announced(dump));
  left.client.call('incident.dump', left.claim);
  pour(left.client, dump, 0, CHUNK);
  for (const client of [done.client, left.client]) client.drop();
  for (let i = 0; i < 100; i++) env.advance(HOUR / 4);
  assert.deepEqual([dumpRow(env, left.claim.ticket), chunkCount(env, left.claim.ticket)], [undefined, 0]);
  assert.ok(env.hub.incidentForAdmin(left.claim.ticket));
  assert.equal(digest(env.hub.incidentDump(done.claim.ticket)), digest(dump));
});

test('MINIDUMP: listing reports, opening one and the summary read no dump bytes', () => {
  const env = makeHub();
  const dump = minidump();
  const { client, claim } = filed(env, 1, announced(dump));
  upload(client, claim, dump);
  const queries = [];
  for (const kind of ['all', 'get']) {
    const read = env.host.sql[kind];
    env.host.sql[kind] = (query, ...args) => { queries.push(query); return read(query, ...args); };
  }
  const listed = env.hub.incidentList().incidents[0];
  const opened = env.hub.incidentForAdmin(claim.ticket);
  env.hub.metricsSummary();
  assert.equal(listed.dump_status, 'stored');
  assert.equal(opened.dump_bytes, dump.length);
  assert.ok(queries.length > 0);
  for (const query of queries) assert.ok(!/SELECT[^()]*\bdata\b[^()]*FROM incident_dump_chunks/.test(query), query);
});

test('MINIDUMP: databases from before dumps gain them without losing a row, any number of times', () => {
  const sql = sqliteStore(':memory:');
  const env = { sql, desk: new IncidentDesk(sql, 'salt') };
  env.desk.file(report(), 'SSF2-ABCDEF', 'a', 'b', 1000);
  env.desk.track('SSF2-ABCDEF', '1'.repeat(64), 1000);
  sql.run('DROP TABLE incident_dumps');
  sql.run('DROP TABLE incident_dump_chunks');
  sql.run('ALTER TABLE incident_quota DROP COLUMN dump');
  const rows = () => ['incidents', 'incident_tracking'].map((name) => sql.all(`SELECT * FROM ${name}`));
  const before = rows();
  for (let i = 0; i < 3; i++) env.desk = new IncidentDesk(sql, 'salt');
  assert.deepEqual(rows(), before);
  assert.deepEqual(sql.all('SELECT account_key IS NOT NULL AS kept, ms, dump FROM incident_quota'), [{ kept: 1, ms: 1000, dump: 0 }]);
  env.desk.file(report(), 'SSF2-ABCDEG', 'a', 'b', 2000, { file: 'ssf2t_hd_remix_012.dmp', bytes: 4096 });
  env.desk.appendDump('SSF2-ABCDEG', 0, minidump(100));
  env.desk = new IncidentDesk(sql, 'salt');
  assert.equal(env.desk.dumpSummary('SSF2-ABCDEG').dump_stored_bytes, 100);
  assert.equal(env.desk.statuses([{ ticket: 'SSF2-ABCDEF', receipt: '1'.repeat(64) }]).length, 1);
});

// ---- the dashboard ----

test('MINIDUMP: the dump of a report needs the dashboard token, GET and its own id', async () => {
  const env = makeHub();
  const first = minidump(5000, 3);
  const second = minidump(6000, 4);
  const a = filed(env, 1, announced(first));
  const b = filed(env, 2, announced(second));
  upload(a.client, a.claim, first);
  upload(b.client, b.claim, second);
  const ask = (ticket, options) => adminRequest(env, `/admin/api/incidents/${ticket}/dump`, options);
  for (const token of [null, 'wrong-token-0123456789']) {
    const refused = await ask(a.claim.ticket, { token });
    assert.deepEqual([refused.status, await refused.text()], [401, '{"error":"unauthorized"}']);
  }
  assert.equal((await ask(a.claim.ticket, { method: 'POST', body: {} })).status, 405);
  assert.equal((await ask('SSF2-abc')).status, 400);
  assert.equal((await ask('SSF2-ABCDEF')).status, 404);
  for (const [claim, dump] of [[a.claim, first], [b.claim, second]]) {
    assert.equal(digest(new Uint8Array(await (await ask(claim.ticket)).arrayBuffer())), digest(dump));
  }
  assert.deepEqual(internalIncidentRoute(new Request(`https://x/incidents/${a.claim.ticket}/dump`)), { kind: 'dump', ticket: a.claim.ticket });
  assert.equal(internalIncidentRoute(new Request(`https://x/incidents/${a.claim.ticket}/dump`, { method: 'POST' })), null);
  assert.equal(dumpDownloadName({ ticket: a.claim.ticket, log_file: '..\\x"\r\n.log' }), `${a.claim.ticket}.dmp`);
  assert.equal(dumpDownloadName({ ticket: 'x"', log_file: 'ssf2t_hd_remix_012.log' }), 'ssf2t-hd-remix-report.dmp');
});

test('MINIDUMP: the Bugs tab marks reports with a dump, names an unfinished one and saves a stored one', async () => {
  const env = makeHub();
  const dump = minidump();
  const stored = filed(env, 1, announced(dump));
  const partial = filed(env, 2, announced(dump));
  const plain = filed(env, 3);
  upload(stored.client, stored.claim, dump);
  partial.client.call('incident.dump', partial.claim);
  pour(partial.client, dump, 0, CHUNK);
  const page = await bugsPage(env);
  const rowOf = (ticket) => page.get('bug-list').find((n) => n.tag === 'tr' && n.children[0]?.textContent === ticket)[0];
  const badges = (ticket) => rowOf(ticket).find((n) => n.className.includes('dump-badge')).map((n) => n.textContent);
  assert.deepEqual([stored, partial, plain].map((r) => badges(r.claim.ticket)), [['Dump'], ['Dump not finished'], []]);
  const open = async (ticket) => {
    rowOf(ticket).children[0].children[0].fire('click');
    await page.settle();
    return page.get('bug-facts').children.at(-1).textContent;
  };
  assert.equal(await open(plain.claim.ticket), 'Not sent');
  assert.equal(page.get('bug-download-dump').hidden, true);
  assert.equal(await open(partial.claim.ticket), 'Upload not finished: 65,536 of 150,000 bytes (ssf2t_hd_remix_012.dmp)');
  assert.equal(page.get('bug-download-dump').hidden, true);
  assert.equal(await open(stored.claim.ticket), 'ssf2t_hd_remix_012.dmp (150,000 bytes)');
  assert.equal(page.get('bug-download-dump').hidden, false);
  assert.ok(!page.requests.some((path) => path.endsWith('/dump')));
  page.get('bug-download-dump').fire('click');
  await page.settle();
  const link = page.links.at(-1);
  assert.deepEqual([link.download, link.clicked], [`${stored.claim.ticket}-ssf2t_hd_remix_012.dmp`, true]);
  assert.equal(page.sent.at(-1).authorization, `Bearer ${TOKEN}`);
  assert.equal(digest(new Uint8Array(await page.blobs.at(-1).arrayBuffer())), digest(dump));
});

// ---- privacy and the relay ----

test('MINIDUMP: no dump byte, receipt or report id reaches the logs or the metrics', () => {
  const env = makeHub();
  const dump = minidump(5000);
  dump.set(new TextEncoder().encode(MARKER), 200);
  const { client, claim } = filed(env, 1, announced(dump));
  upload(client, claim, dump);
  const seen = [env.logs.join('\n'), JSON.stringify(env.hub.metricsSummary()), JSON.stringify(env.hub.metricsHistory(30)),
    describe(JSON.stringify({ op: 'incident.dump', seq: 1, receipt: claim.receipt }))].join('\n');
  for (const secret of [MARKER, claim.ticket, claim.receipt]) assert.ok(!seen.includes(secret), secret);
});

test('MINIDUMP: relay frames still reach the relay and never a report', () => {
  const env = makeHub();
  const { client, claim } = filed(env, 1, announced(minidump()));
  client.call('incident.dump', claim);
  const relayed = [];
  const { relay } = env.hub;
  env.hub.relay = function (conn, bytes) { relayed.push(bytes); return relay.call(this, conn, bytes); };
  const sent = Uint8Array.from([0x53, 0x52, 1, 1, ...Array(20).fill(0)]);
  client.binaryFrame(sent);
  assert.deepEqual(relayed, [sent]);
  assert.equal(chunkCount(env, claim.ticket), 0);
});

// ---- the whole way over real connections ----

test('MINIDUMP E2E: a launcher files a report, loses the connection, finishes the dump and the developer downloads it', async () => {
  const server = await startLobbyServer({ port: 0, adminToken: TOKEN });
  const open = () => new Promise((resolve, reject) => {
    const ws = new WebSocket(`ws://127.0.0.1:${server.port}/`);
    const waiting = new Map();
    let seq = 0;
    ws.onerror = () => reject(new Error('no connection'));
    ws.onmessage = (event) => {
      const message = JSON.parse(event.data);
      waiting.get(message.re)?.(message);
    };
    ws.onopen = () => resolve({ ws, call: (op, body) => new Promise((done) => {
      waiting.set(++seq, done);
      ws.send(JSON.stringify({ op, seq, ...body }));
    }) });
  });
  try {
    const dump = minidump(400000);
    const who = identity(1);
    const first = await open();
    await first.call('hello', { proto: PROTOCOL, game: GAME_ID, guest: 'base013', build: 1, player: who.player, token: who.token,
      name: 'Net', version: '0.4.0', platform: 'Windows', presence: false });
    const { ticket, receipt, dump: expected } = await first.call('incident.file', announced(dump));
    assert.equal(expected, 'expected');
    const claim = { ticket, receipt };
    await first.call('incident.dump', claim);
    for (let at = 0; at < CHUNK * 3; at += CHUNK) first.ws.send(frame(dump.subarray(at, at + CHUNK)));
    await first.call('incident.status', { reports: [claim] });
    first.ws.close();
    const second = await open();
    const { stored } = await second.call('incident.dump', claim);
    assert.equal(stored, CHUNK * 3);
    for (let at = stored; at < dump.length; at += CHUNK) second.ws.send(frame(dump.subarray(at, at + CHUNK)));
    assert.equal((await second.call('incident.dump_end', claim)).complete, true);
    second.ws.close();
    const url = `http://127.0.0.1:${server.port}/admin/api/incidents/${ticket}/dump`;
    assert.equal((await fetch(url)).status, 401);
    const got = await fetch(url, { headers: { Authorization: `Bearer ${TOKEN}` } });
    assert.equal(digest(new Uint8Array(await got.arrayBuffer())), digest(dump));
  } finally {
    await server.close();
  }
});
