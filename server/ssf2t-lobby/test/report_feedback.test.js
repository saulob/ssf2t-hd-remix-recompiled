// WORKER-ADMIN: test requests and the player's answers, the migration of a 0.4.0 database, deletion, and the whole way
// between a launcher and the dashboard over a real local server.
import assert from 'node:assert/strict';
import { mkdtempSync, rmSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { test } from 'node:test';

import { INCIDENT, INCIDENT_STATUSES, IncidentDesk, readFeedback, sessionEndOf } from '../src/incidents.js';
import { PROTOCOL, GAME_ID } from '../src/protocol.js';
import { PROTECTION } from '../src/abuse.js';
import { describe, startLobbyServer } from '../local/server.js';
import { sqliteStore } from '../local/host.js';
import { identity, makeHub } from './harness.js';

const ADMIN_TOKEN = 'a-long-dashboard-token';
const MARKER = 'UNIQUE-FEEDBACK-MARKER-9182';
const report = (extra = {}) => ({
  description: `The announcer talks twice ${MARKER}`,
  launcher_version: '0.4.0',
  guest: 'base013',
  platform: 'Linux',
  operating_system: 'Ubuntu 24.04',
  runtime: 'ReXGlue SDK 0.15.0',
  log_file: 'ssf2t_hd_remix_007.log',
  log_clipped: 'no',
  log_text: 'line one\nline two\n',
  ...extra,
});

function filed(env, n = 1) {
  const client = env.connect(identity(n), { ip: `203.0.113.${n}` });
  client.hello({ presence: false });
  const { code, ticket, receipt } = client.call('incident.file', report());
  assert.equal(code, 'ok');
  return { ticket, receipt };
}
const ask = (env, ticket, message = 'Please test 0.4.1') => env.hub.setIncidentStatus(ticket,
  { status: 'awaiting_player_test', fixed_version: '', player_message: message }).status_updated_at;
let address = 1;
const stranger = (env) => env.connect(identity(90), { ip: `198.51.100.${address++ % 250}` });
const send = (env, claim, revision, result, extra = {}) => stranger(env).call('incident.feedback',
  { ...claim, revision, result, launcher_version: '0.4.1', game_build: 'tu023', ...extra });
const statusOf = (env, claim) => stranger(env).call('incident.status', { reports: [claim] }).reports[0];
const tracked = (env, ticket) => env.host.sql.get('SELECT * FROM incident_tracking WHERE ticket = ?', ticket);

test('WORKER-ADMIN: a test request reaches the player as pending and only while it is open', () => {
  const env = makeHub();
  const mine = filed(env);
  assert.equal('test_feedback' in statusOf(env, mine), false);
  const revision = ask(env, mine.ticket);
  assert.deepEqual(statusOf(env, mine), { ticket: mine.ticket, status: 'investigating',
    current_status: 'awaiting_player_test', status_updated_at: revision, player_message: 'Please test 0.4.1', test_feedback: 'pending' });
  env.hub.setIncidentStatus(mine.ticket, { status: 'investigating', fixed_version: '', player_message: '' });
  assert.equal('test_feedback' in statusOf(env, mine), false);
});

test('WORKER-ADMIN: a positive answer is stored with its request, version and build, without a session', () => {
  const env = makeHub();
  const mine = filed(env);
  const revision = ask(env, mine.ticket);
  env.clock.now += 5000;
  assert.deepEqual(send(env, mine, revision, 'fixed'), { re: 1, code: 'ok', ticket: mine.ticket, revision, test_feedback: 'fixed',
    test_feedback_at: env.clock.now });
  assert.equal(statusOf(env, mine).test_feedback, 'fixed');
  const shown = env.hub.incidentForAdmin(mine.ticket);
  assert.equal(shown.player_feedback, 'fixed');
  assert.deepEqual(shown.player_feedback_last, { result: 'fixed', revision, current: true, at: env.clock.now, launcher_version: '0.4.1',
    game_build: 'tu023' });
  assert.equal(env.hub.incidentList().incidents[0].player_feedback, 'fixed');
});

test('WORKER-ADMIN: a negative answer is stored as still happening', () => {
  const env = makeHub();
  const mine = filed(env);
  const revision = ask(env, mine.ticket);
  assert.equal(send(env, mine, revision, 'not_fixed').test_feedback, 'not_fixed');
  assert.equal(env.hub.incidentForAdmin(mine.ticket).player_feedback, 'not_fixed');
  assert.equal(env.hub.incidentList().incidents[0].player_feedback, 'not_fixed');
});

test('WORKER-ADMIN: no answer changes the status, the message or the revision', () => {
  for (const result of ['fixed', 'not_fixed']) {
    const env = makeHub();
    const mine = filed(env);
    const revision = ask(env, mine.ticket);
    send(env, mine, revision, result);
    const after = env.hub.incidents.status(mine.ticket);
    assert.deepEqual([after.status, after.status_updated_at, after.player_message], ['awaiting_player_test', revision, 'Please test 0.4.1'], result);
  }
});

test('WORKER-ADMIN: the same answer again changes nothing', () => {
  const env = makeHub();
  const mine = filed(env);
  const revision = ask(env, mine.ticket);
  send(env, mine, revision, 'fixed');
  const before = tracked(env, mine.ticket);
  env.clock.now += 60000;
  const again = send(env, mine, revision, 'fixed', { launcher_version: '9.9.9' });
  assert.equal(again.code, 'ok');
  assert.equal(again.test_feedback_at, before.feedback_ms);
  assert.deepEqual(tracked(env, mine.ticket), before);
});

test('WORKER-ADMIN: a contradictory answer is refused and the first one stays', () => {
  const env = makeHub();
  const mine = filed(env);
  const revision = ask(env, mine.ticket);
  send(env, mine, revision, 'fixed');
  const before = tracked(env, mine.ticket);
  assert.equal(send(env, mine, revision, 'not_fixed').code, 'already_answered');
  assert.deepEqual(tracked(env, mine.ticket), before);
});

test('WORKER-ADMIN: an answer to an earlier request is refused and never counts for the newer one', () => {
  const env = makeHub();
  const mine = filed(env);
  const first = ask(env, mine.ticket);
  send(env, mine, first, 'not_fixed');
  const second = ask(env, mine.ticket, 'Please test 0.4.2');
  assert.equal(second, first + 1, 'two saves in the same millisecond are two revisions');
  assert.equal(statusOf(env, mine).test_feedback, 'pending');
  assert.equal(send(env, mine, first, 'fixed').code, 'stale_request');
  assert.equal(statusOf(env, mine).test_feedback, 'pending');
  assert.equal(env.hub.incidentForAdmin(mine.ticket).player_feedback_last.current, false);
  assert.equal(send(env, mine, second, 'fixed').test_feedback, 'fixed');
  env.hub.setIncidentStatus(mine.ticket, { status: 'fixed', fixed_version: '0.4.2', player_message: '' });
  assert.equal(send(env, mine, second, 'fixed').code, 'stale_request', 'a closed request takes no answer');
});

test('WORKER-ADMIN: a revision always moves forward, and a save that changes nothing keeps it', () => {
  const env = makeHub();
  const mine = filed(env);
  let last = env.hub.incidents.status(mine.ticket).status_updated_at;
  for (let i = 0; i < 5; i++) {
    const next = ask(env, mine.ticket, `Message ${i}`);
    assert.ok(next > last);
    assert.equal(ask(env, mine.ticket, `Message ${i}`), next);
    last = next;
  }
  env.clock.now -= 1000;
  assert.ok(ask(env, mine.ticket, 'after the clock stepped back') > last);
});

test('WORKER-ADMIN: a wrong receipt and an unknown report get the same answer and reveal nothing', () => {
  const env = makeHub();
  const mine = filed(env, 1);
  const theirs = filed(env, 2);
  const revision = ask(env, mine.ticket);
  const wrong = send(env, { ticket: mine.ticket, receipt: theirs.receipt }, revision, 'fixed');
  const unknown = send(env, { ticket: 'SSF2-AAAAAA', receipt: mine.receipt }, revision, 'fixed');
  assert.deepEqual(wrong, { re: 1, code: 'not_found' });
  assert.deepEqual(unknown, wrong);
  assert.equal(tracked(env, mine.ticket).feedback, '');
  assert.equal(statusOf(env, mine).test_feedback, 'pending');
});

test('WORKER-ADMIN: a status request answers only for the reports whose receipt it holds', () => {
  const env = makeHub();
  const mine = filed(env, 1);
  const theirs = filed(env, 2);
  ask(env, theirs.ticket, 'for the other player only');
  const listed = stranger(env).call('incident.status', { reports: [mine, { ticket: theirs.ticket, receipt: mine.receipt }] });
  assert.deepEqual(listed.reports.map((r) => r.ticket), [mine.ticket]);
  assert.ok(!JSON.stringify(listed).includes('for the other player only'));
});

test('WORKER-ADMIN: malformed answers name the field, never its value', () => {
  const claim = { ticket: 'SSF2-ABCDEF', receipt: 'a'.repeat(64) };
  const good = { op: 'incident.feedback', seq: 1, ...claim, revision: 5, result: 'fixed', launcher_version: '0.4.1', game_build: 'tu023' };
  assert.deepEqual(readFeedback(good).feedback, { claim, revision: 5, result: 'fixed', launcher_version: '0.4.1', game_build: 'tu023' });
  const bare = { ...good };
  delete bare.launcher_version;
  delete bare.game_build;
  assert.equal(readFeedback(bare).feedback.launcher_version, '');
  for (const [change, detail] of [[{ log_text: 'x' }, 'fields'], [{ ticket: 'X' }, 'receipt'], [{ receipt: 'zz' }, 'receipt'],
    [{ revision: '5' }, 'revision'], [{ revision: 0 }, 'revision'], [{ revision: 1.5 }, 'revision'], [{ result: 'maybe' }, 'result'],
    [{ launcher_version: 'bad version' }, 'launcher_version'], [{ game_build: 'tu099' }, 'game_build']]) {
    assert.deepEqual(readFeedback({ ...good, ...change }), { detail }, JSON.stringify(change));
  }
  const env = makeHub();
  assert.deepEqual(stranger(env).call('incident.feedback', { ...claim, revision: 1, result: MARKER }), { re: 1, code: 'bad_request', detail: 'result' });
  assert.deepEqual(stranger(env).call('incident.status', { reports: 'x' }), { re: 1, code: 'bad_request' });
});

test('WORKER-ADMIN: answers have a limit of their own, apart from filing and status', () => {
  const env = makeHub();
  const mine = filed(env);
  const revision = ask(env, mine.ticket);
  const client = env.connect(identity(5), { ip: '198.51.100.251' });
  const codes = Array.from({ length: PROTECTION.incidentFeedbackAddress.burst + 1 },
    () => client.call('incident.feedback', { ...mine, revision, result: 'fixed' }).code);
  assert.deepEqual([...new Set(codes.slice(0, -1))], ['ok']);
  assert.equal(codes.at(-1), 'limit');
  assert.equal(client.call('incident.status', { reports: [mine] }).code, 'ok');
  assert.equal(client.call('incident.read', mine).code, 'ok');
  assert.equal(env.host.sql.get('SELECT COUNT(*) AS n FROM incident_quota').n, 1);
});

test('WORKER-ADMIN: nothing of a report or an answer reaches the logs, the metrics or the local server log', () => {
  const env = makeHub();
  const mine = filed(env);
  send(env, mine, ask(env, mine.ticket, `note ${MARKER}`), 'fixed');
  const seen = [env.logs.join('\n'), JSON.stringify(env.hub.metricsSummary()), JSON.stringify(env.hub.metricsHistory(30))].join('\n');
  for (const secret of [MARKER, mine.ticket, mine.receipt]) assert.ok(!seen.includes(secret), secret);
  const line = describe(JSON.stringify({ op: 'incident.feedback', ...mine, token: 'f'.repeat(64), log_text: MARKER,
    reports: [{ receipt: mine.receipt, player_message: MARKER }] }));
  for (const secret of [MARKER, mine.receipt, 'ffff']) assert.ok(!line.includes(secret), secret);
  assert.ok(!describe(`{"receipt":"${mine.receipt}"`).includes(mine.receipt));
});

test('WORKER-ADMIN: a log names its crash from the crash report block only', () => {
  const at = '[2026-12-20 10:00:00.000] [error] [core] [t7] ';
  assert.deepEqual(sessionEndOf(`a\n${at}CRASH REPORT\n${at}Signal: 11\n${at}Exception code: 0xC0000005 (ACCESS_VIOLATION)\n`),
    { session_end: 'crash', session_end_line: 'Exception code: 0xC0000005 (ACCESS_VIOLATION)' });
  assert.equal(sessionEndOf(`${at}CRASH REPORT\n`).session_end, 'crash');
  for (const text of ['', undefined, 'the word CRASH REPORT in a message\n', `${at}Exception code: 0x1\n`]) {
    assert.deepEqual(sessionEndOf(text), { session_end: 'none', session_end_line: '' });
  }
});

test('WORKER-ADMIN: deleting a report leaves none of its data and touches no other report', () => {
  const env = makeHub();
  const mine = filed(env, 1);
  const other = filed(env, 2);
  send(env, mine, ask(env, mine.ticket), 'fixed');
  const kept = [tracked(env, other.ticket), env.host.sql.get('SELECT * FROM incidents WHERE ticket = ?', other.ticket)];
  assert.equal(env.hub.deleteIncident(mine.ticket), true);
  assert.equal(env.hub.deleteIncident(mine.ticket), false);
  const tables = env.host.sql.all("SELECT name FROM sqlite_master WHERE type = 'table'").map((r) => r.name);
  const everything = JSON.stringify(tables.map((name) => env.host.sql.all(`SELECT * FROM ${name}`)));
  assert.ok(!everything.includes(mine.ticket));
  assert.ok(!everything.includes(env.hub.incidents.receiptHash(mine.receipt)));
  assert.deepEqual([tracked(env, other.ticket), env.host.sql.get('SELECT * FROM incidents WHERE ticket = ?', other.ticket)], kept);
  assert.equal(statusOf(env, mine), undefined);
  assert.equal(stranger(env).call('incident.read', mine).code, 'not_found');
  assert.equal(statusOf(env, other).status, 'new');
});

// ---- the database of v0.4.0 ----

const SCHEMA_0_4_0 = [
  `CREATE TABLE incidents (ticket TEXT PRIMARY KEY, ms INTEGER NOT NULL,
      launcher_version TEXT NOT NULL, guest TEXT NOT NULL, platform TEXT NOT NULL, operating_system TEXT NOT NULL,
      runtime TEXT NOT NULL, description TEXT NOT NULL, log_file TEXT NOT NULL, log_clipped TEXT NOT NULL,
      log_text TEXT NOT NULL)`,
  'CREATE TABLE incident_quota (account_key TEXT NOT NULL, address_key TEXT NOT NULL, ms INTEGER NOT NULL)',
  `CREATE TABLE incident_tracking (ticket TEXT PRIMARY KEY, receipt_hash TEXT NOT NULL,
      submitted_ms INTEGER NOT NULL, status TEXT NOT NULL, status_ms INTEGER NOT NULL, fixed_version TEXT NOT NULL,
      player_message TEXT NOT NULL)`,
];
const OLD = { ticket: 'SSF2-ABCDEF', receipt: '1'.repeat(64) };
const COLUMNS = ['feedback', 'feedback_revision', 'feedback_ms', 'feedback_launcher_version', 'feedback_game_build'];

function oldDatabase(file, salt = 'the-old-salt') {
  const sql = sqliteStore(file);
  for (const statement of SCHEMA_0_4_0) sql.run(statement);
  const hash = new IncidentDesk({ run() {}, all: () => [...COLUMNS, 'dump'].map((name) => ({ name })) }, salt).receiptHash(OLD.receipt);
  sql.run('CREATE TABLE meta (k TEXT PRIMARY KEY, v TEXT NOT NULL)');
  sql.run("INSERT INTO meta (k, v) VALUES ('salt', ?)", salt);
  sql.run('INSERT INTO incidents VALUES (?, 1000, ?, ?, ?, ?, ?, ?, ?, ?, ?)', OLD.ticket, '0.4.0', 'tu023', 'Windows', 'Windows 11', 'SDK',
    'An old report', 'ssf2t_hd_remix_001.log', 'no', 'old log\n');
  sql.run("INSERT INTO incident_tracking VALUES (?, ?, 1000, 'investigating', 2000, '', 'Thanks')", OLD.ticket, hash);
  sql.run("INSERT INTO incident_quota VALUES ('k', 'a', 1000)");
  return sql;
}

test('WORKER-ADMIN: a 0.4.0 database gains five columns and keeps every report, receipt and salt', () => {
  const sql = oldDatabase(':memory:');
  const before = [sql.all('SELECT * FROM incidents'), sql.all('SELECT * FROM incident_tracking'), sql.all('SELECT * FROM incident_quota')];
  const columns = () => sql.all('PRAGMA table_info(incident_tracking)').map((c) => c.name);
  const old = columns();
  const desk = new IncidentDesk(sql, 'the-old-salt');
  assert.deepEqual(columns(), [...old, ...COLUMNS]);
  assert.deepEqual(sql.all('SELECT * FROM incidents'), before[0]);
  assert.deepEqual(sql.all('SELECT * FROM incident_tracking'), [{ ...before[1][0], feedback: '', feedback_revision: 0, feedback_ms: 0,
    feedback_launcher_version: '', feedback_game_build: '' }]);
  assert.deepEqual(sql.all('SELECT * FROM incident_quota'), [{ ...before[2][0], dump: 0 }]);
  assert.deepEqual(desk.statuses([OLD]), [{ ticket: OLD.ticket, status: 'investigating', status_updated_at: 2000, player_message: 'Thanks' }]);
  assert.equal(desk.status(OLD.ticket).player_feedback, '');
});

test('WORKER-ADMIN: the migration runs any number of times, also after one that stopped halfway', () => {
  const sql = oldDatabase(':memory:');
  sql.run("ALTER TABLE incident_tracking ADD COLUMN feedback TEXT NOT NULL DEFAULT ''");
  const schema = () => sql.all("SELECT name, sql FROM sqlite_master ORDER BY name");
  let desk = new IncidentDesk(sql, 'the-old-salt');
  const migrated = [schema(), sql.all('SELECT * FROM incident_tracking'), sql.all('SELECT * FROM incidents')];
  assert.equal(sql.all('PRAGMA table_info(incident_tracking)').length, 7 + COLUMNS.length);
  for (let i = 0; i < 3; i++) desk = new IncidentDesk(sql, 'the-old-salt');
  assert.deepEqual([schema(), sql.all('SELECT * FROM incident_tracking'), sql.all('SELECT * FROM incidents')], migrated);
  const revision = desk.setStatus(OLD.ticket, { status: 'awaiting_player_test', fixed_version: '', player_message: 'Test' }, 3000).status_updated_at;
  assert.equal(desk.answer({ claim: OLD, revision, result: 'fixed', launcher_version: '', game_build: '' }, 4000).state.test_feedback, 'fixed');
  desk = new IncidentDesk(sql, 'the-old-salt');
  assert.equal(desk.status(OLD.ticket).player_feedback, 'fixed');
});

// ---- launcher and dashboard over a real server ----

async function online(options = {}) {
  const server = await startLobbyServer({ port: 0, adminToken: ADMIN_TOKEN, ...options });
  let seq = 0;
  const admin = (path, { method = 'GET', body, token = ADMIN_TOKEN } = {}) => fetch(`http://127.0.0.1:${server.port}/admin/api/incidents${path}`,
    { method, headers: { Authorization: `Bearer ${token}` }, body: body && JSON.stringify(body) });
  // One request on a connection of its own, as the launcher sends them. `lose` drops the connection before the answer is read.
  const call = (op, body, { hello, lose = false } = {}) => new Promise((resolve, reject) => {
    const ws = new WebSocket(`ws://127.0.0.1:${server.port}/`);
    const wanted = ++seq;
    const sendRequest = () => ws.send(JSON.stringify({ op, seq: wanted, ...body }));
    ws.onerror = () => reject(new Error('no connection'));
    ws.onopen = () => {
      if (!hello) return sendRequest();
      return ws.send(JSON.stringify({ op: 'hello', seq: 0, proto: PROTOCOL, game: GAME_ID, guest: 'base013', build: 1, player: hello.player,
        token: hello.token, name: 'Net', version: '0.4.0', platform: 'Windows', presence: false }));
    };
    ws.onmessage = (event) => {
      const message = JSON.parse(event.data);
      if (message.re === 0) return sendRequest();
      if (message.re !== wanted) return undefined;
      ws.close();
      return resolve(lose ? null : message);
    };
  });
  const file = async (n) => {
    const { ticket, receipt } = await call('incident.file', report(), { hello: identity(n) });
    return { ticket, receipt };
  };
  const status = async (...claims) => (await call('incident.status', { reports: claims })).reports;
  const setStatus = async (ticket, change) => (await admin(`/${ticket}/status`, { method: 'POST', body: change })).json();
  return { server, admin, call, file, status, setStatus };
}

const awaiting = (message) => ({ status: 'awaiting_player_test', fixed_version: '', player_message: message });

test('WORKER-ADMIN E2E: the developer answers one of two reports, and each player answer reaches the dashboard', async () => {
  const net = await online();
  try {
    const [first, second] = [await net.file(1), await net.file(2)];
    await net.setStatus(first.ticket, { status: 'investigating', fixed_version: '', player_message: 'Which stage was it?' });
    const [a, b] = await net.status(first, second);
    assert.equal(a.player_message, 'Which stage was it?');
    assert.equal('player_message' in b, false);
    const asked = await net.setStatus(first.ticket, awaiting('Please test 0.4.1'));
    const answers = { revision: asked.status_updated_at, launcher_version: '0.4.1', game_build: 'base013' };
    assert.equal((await net.call('incident.feedback', { ...first, ...answers, result: 'fixed' })).test_feedback, 'fixed');
    const stored = await (await net.admin(`/${first.ticket}`)).json();
    assert.equal(stored.player_feedback, 'fixed');
    assert.equal(stored.status, 'awaiting_player_test');
    const again = await net.setStatus(second.ticket, awaiting('Please test'));
    assert.equal((await net.call('incident.feedback', { ...second, revision: again.status_updated_at, result: 'not_fixed' })).test_feedback, 'not_fixed');
    assert.deepEqual((await (await net.admin('')).json()).incidents.map((r) => r.player_feedback), ['not_fixed', 'fixed']);
  } finally {
    await net.server.close();
  }
});

test('WORKER-ADMIN E2E: changed instructions refuse the old answer, and a lost confirmation is recovered without a second answer', async () => {
  const net = await online();
  try {
    const mine = await net.file(1);
    const old = (await net.setStatus(mine.ticket, awaiting('Test 0.4.1'))).status_updated_at;
    const current = (await net.setStatus(mine.ticket, awaiting('Test 0.4.2'))).status_updated_at;
    assert.equal((await net.call('incident.feedback', { ...mine, revision: old, result: 'fixed' })).code, 'stale_request');
    assert.equal((await net.status(mine))[0].test_feedback, 'pending');
    assert.equal(await net.call('incident.feedback', { ...mine, revision: current, result: 'fixed' }, { lose: true }), null);
    const [seen] = await net.status(mine);
    assert.equal(seen.test_feedback, 'fixed');
    const repeated = await net.call('incident.feedback', { ...mine, revision: current, result: 'fixed' });
    assert.equal(repeated.test_feedback_at, seen.test_feedback_at);
  } finally {
    await net.server.close();
  }
});

test('WORKER-ADMIN E2E: a removed report is gone for its player while the others stay', async () => {
  const net = await online();
  try {
    const [gone, kept] = [await net.file(1), await net.file(2)];
    assert.equal((await net.admin(`/${gone.ticket}`, { method: 'DELETE', token: 'x'.repeat(20) })).status, 401);
    assert.equal((await net.admin(`/${gone.ticket}`, { method: 'DELETE' })).status, 200);
    assert.deepEqual((await net.status(gone, kept)).map((r) => r.ticket), [kept.ticket]);
    assert.equal((await net.call('incident.read', gone)).code, 'not_found');
    assert.equal((await net.call('incident.read', kept)).report.log_text, report().log_text);
  } finally {
    await net.server.close();
  }
});

test('WORKER-ADMIN E2E: a 0.4.0 database opens in the new service, is answered, and keeps the answer over a restart', async () => {
  const folder = mkdtempSync(join(tmpdir(), 'ssf2t-reports-'));
  const db = join(folder, 'lobby.sqlite');
  let net;
  try {
    oldDatabase(db).close();
    net = await online({ db });
    assert.equal((await net.status(OLD))[0].player_message, 'Thanks');
    assert.equal((await net.call('incident.read', OLD)).report.description, 'An old report');
    const { status_updated_at: revision } = await net.setStatus(OLD.ticket, awaiting('Test 0.4.1'));
    assert.equal((await net.call('incident.feedback', { ...OLD, revision, result: 'not_fixed' })).code, 'ok');
    await net.server.close();
    net = null;
    net = await online({ db });
    assert.equal((await net.status(OLD))[0].test_feedback, 'not_fixed');
    const listed = await (await net.admin('')).json();
    assert.deepEqual(listed.incidents.map((r) => [r.ticket, r.status, r.player_feedback]), [[OLD.ticket, 'awaiting_player_test', 'not_fixed']]);
  } finally {
    await net?.server.close();
    rmSync(folder, { recursive: true, force: true });
  }
});

test('WORKER-ADMIN E2E: a report is retested twice, closed by the developer only, and then deleted', async () => {
  const folder = mkdtempSync(join(tmpdir(), 'ssf2t-reports-'));
  const db = join(folder, 'lobby.sqlite');
  let net;
  try {
    net = await online({ db });
    const mine = await net.file(1);
    const answer = (revision, result) => net.call('incident.feedback', { ...mine, revision, result });
    const stored = async () => (await net.admin(`/${mine.ticket}`)).json();
    const first = (await net.setStatus(mine.ticket, awaiting('Test 0.4.1'))).status_updated_at;
    assert.equal((await answer(first, 'not_fixed')).code, 'ok');
    assert.equal((await stored()).status, 'awaiting_player_test');
    const second = (await net.setStatus(mine.ticket, awaiting('Test 0.4.2'))).status_updated_at;
    assert.equal((await net.status(mine))[0].test_feedback, 'pending');
    assert.equal((await answer(second, 'fixed')).test_feedback, 'fixed');
    assert.equal((await stored()).status, 'awaiting_player_test');
    await net.setStatus(mine.ticket, { status: 'closed', fixed_version: '', player_message: 'Thanks' });
    assert.equal((await answer(second, 'fixed')).code, 'stale_request');
    await net.server.close();
    net = null;
    net = await online({ db });
    const [closed] = await net.status(mine);
    assert.equal(closed.status, 'closed');
    assert.equal('test_feedback' in closed, false);
    assert.equal((await stored()).player_feedback_last.result, 'fixed');
    assert.equal((await net.admin(`/${mine.ticket}`, { method: 'DELETE' })).status, 200);
    assert.deepEqual(await net.status(mine), []);
    assert.equal((await answer(second, 'fixed')).code, 'not_found');
  } finally {
    await net?.server.close();
    rmSync(folder, { recursive: true, force: true });
  }
});

test('WORKER-ADMIN: the answer to a 0.4.0 launcher keeps its shape for the statuses it knows', () => {
  const env = makeHub();
  const mine = filed(env);
  env.hub.setIncidentStatus(mine.ticket, { status: 'fixed', fixed_version: '0.4.1', player_message: 'Update' });
  assert.deepEqual(Object.keys(statusOf(env, mine)).sort(), ['fixed_version', 'player_message', 'status', 'status_updated_at', 'ticket']);
  assert.equal(INCIDENT.statusBatch, 30);
});

test('WORKER-ADMIN: a 0.4.0 launcher is told of a test request with a status it knows', () => {
  const KNOWN = ['new', 'investigating', 'fixed', 'cannot_reproduce', 'duplicate', 'not_a_bug', 'closed'];
  const env = makeHub();
  const mine = filed(env);
  for (const status of INCIDENT_STATUSES) {
    const { status_updated_at: revision } = env.hub.setIncidentStatus(mine.ticket, { status, fixed_version: '', player_message: `Now ${status}` });
    const told = statusOf(env, mine);
    assert.ok(KNOWN.includes(told.status), `${status} is told as ${told.status}`);
    assert.deepEqual([told.current_status ?? told.status, told.status_updated_at, told.player_message], [status, revision, `Now ${status}`]);
    assert.equal(env.hub.incidentForAdmin(mine.ticket).status, status);
  }
});
