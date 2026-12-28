// Bug report SSF2-9VLGXF: players who lose their connection between friends' rooms, invites and matches, on the real hub
// with a clock the test moves.
import assert from 'node:assert/strict';
import { test } from 'node:test';

import { LocalHost, sqliteStore } from '../local/host.js';
import { Hub } from '../src/hub.js';
import { SAMPLE_MS } from '../src/metrics.js';
import { CAPABILITIES, LIMITS, PROTOCOL, encodeRelayFrame } from '../src/protocol.js';
import { Hub as PublicHub } from './public_0_4_0/hub.js';
import { Client, befriend, identity, makeHub } from './harness.js';

const TABLES = ['player_matches', 'invites', 'matches', 'match_telemetry', 'match_fights'];
const frame = (token, seq = 1) => encodeRelayFrame(token, seq, Uint8Array.of(7, 1, 2, 3));
const rows = (env, table) => env.host.sql.get(`SELECT COUNT(*) AS n FROM ${table}`).n;
const held = (env) => Object.fromEntries(TABLES.map((table) => [table, rows(env, table)]));
const NOTHING = Object.fromEntries(TABLES.map((table) => [table, 0]));

let runs = 0;

// One run of the game: every connection it makes says so.
class Game {
  constructor(env, n, options = {}) {
    this.env = env;
    this.n = n;
    this.options = options;
    this.run = (++runs).toString(16).padStart(16, '0');
    this.attempt = 0;
    this.connect();
  }
  get id() {
    return identity(this.n).player;
  }
  connect(attempt = ++this.attempt) {
    this.client = this.env.connect(identity(this.n), { ip: `203.0.113.${this.n}`, ...this.options });
    this.greeting = this.client.hello({ relay: true, recovery: { run: this.run, attempt } });
    return this.greeting;
  }
  restart() {
    this.client.drop();
    return new Game(this.env, this.n, this.options);
  }
  back() {
    this.client.drop();
    return this.connect();
  }
  call(op, body) {
    return this.client.call(op, body);
  }
  events(name) {
    return this.client.events(name);
  }
  host() {
    return this.call('pm.host', {}).session;
  }
  invite(friend) {
    return this.call('invite.send', { player: friend.id }).invite;
  }
}

function friends(count = 2, options = {}) {
  const env = makeHub();
  const games = Array.from({ length: count }, (_, i) => new Game(env, i + 1, options));
  games.forEach((a, i) => games.slice(i + 1).forEach((b) => befriend(a.client, b.client)));
  env.advance(60000);
  for (const game of games) game.client.inbox = [];
  return [env, ...games];
}

function started(options) {
  const [env, a, b, ...rest] = friends(2, options);
  const session = a.host();
  const joined = b.call('pm.join', { session });
  return { env, a, b, rest, session, joined, match: joined.match };
}

test('RECOVERY: a join whose answer was lost gives the same match again', () => {
  const { env, a, b, session, joined } = started();
  assert.equal(a.events('match.created').length, 1);
  assert.equal(b.back().recovery.match.session, session);
  const again = b.call('pm.join', { session });
  assert.deepEqual([again.code, again.match, again.role, again.relay_token], ['ok', joined.match, 'join', joined.relay_token]);
  assert.deepEqual(['match.created', 'match.peer_lost', 'match.peer_back', 'relay.closed', 'match.ended'].map((ev) => a.events(ev).length),
    [0, 1, 1, 0, 0]);
  assert.equal(rows(env, 'matches'), 1);
  a.call('match.endpoint', { match: joined.match, port: 7001 });
  b.call('match.endpoint', { match: joined.match, port: 7002 });
  assert.equal(a.events('match.peer').length, 1);
  assert.equal(b.events('match.peer').length, 1);
});

test('RECOVERY: the same join sent twice opens one match', () => {
  const { env, a, b, session, joined } = started();
  const again = b.call('pm.join', { session });
  assert.deepEqual([again.code, again.match], ['ok', joined.match]);
  assert.equal(a.events('match.created').length, 1);
  assert.equal(rows(env, 'matches'), 1);
});

test('RECOVERY: the old connection closing late does not take the seat from the new one', () => {
  const { a, b, session, joined } = started();
  const old = b.client;
  b.connect();
  assert.equal(old.closedWith.code, 4001);
  assert.equal(b.call('pm.join', { session }).match, joined.match);
  a.client.inbox = [];
  old.drop();
  assert.deepEqual([a.events('match.peer_lost').length, a.events('friend.offline').length], [0, 0]);
  assert.equal(b.call('match.endpoint', { match: joined.match, port: 7002 }).code, 'ok');
});

test('RECOVERY: a host that never heard of its match is told when it comes back', () => {
  const { env, a, b, session, joined } = started();
  const { recovery } = a.back();
  assert.deepEqual([recovery.match.match, recovery.match.role, recovery.match.session], [joined.match, 'host', session]);
  const resumed = a.call('match.resume', { match: joined.match });
  assert.deepEqual([resumed.code, resumed.session, resumed.relay_token], ['ok', session, joined.relay_token]);
  assert.equal(b.events('relay.closed').length, 0);
  assert.equal(rows(env, 'matches'), 1);
});

test('RECOVERY: both players come back to their match', () => {
  const { env, a, b, session, joined } = started();
  a.client.drop();
  b.client.drop();
  env.advance(LIMITS.recoveryMs - 1000);
  b.connect();
  assert.equal(b.call('pm.join', { session }).match, joined.match);
  assert.equal(a.connect().recovery.match.match, joined.match);
  assert.equal(a.call('match.resume', { match: joined.match }).code, 'ok');
  env.advance(LIMITS.recoveryMs);
  assert.equal(rows(env, 'matches'), 1);
});

test('RECOVERY: a relay chosen while the friend was away reaches the friend who comes back', () => {
  const { a, b, session, joined, match } = started();
  b.client.drop();
  assert.equal(a.call('match.transport', { match, transport: 'relay' }).code, 'ok');
  assert.deepEqual(a.client.relay(frame(joined.relay_token)).filter((m) => m.ev === 'relay.closed'), []);
  b.connect();
  b.call('pm.join', { session });
  assert.deepEqual(b.events('match.transport').map((e) => e.transport), ['relay']);
  a.client.relay(frame(joined.relay_token, 2));
  b.client.relay(frame(joined.relay_token, 3));
  assert.deepEqual([a.client.binary.length, b.client.binary.length], [1, 1]);
});

test('RECOVERY: a relay in use ends with its connection', () => {
  const { a, b, match } = started();
  b.call('match.endpoint', { match, port: 7002 });
  b.client.drop();
  assert.deepEqual(a.events('relay.closed').map((e) => e.reason), ['peer_disconnected']);
  assert.equal(a.call('match.transport', { match, transport: 'relay' }).code, 'relay_unavailable');
});

test('RECOVERY: only the same player gets a match back', () => {
  const [env, a, b, c] = friends(3);
  const session = a.host();
  const { match } = b.call('pm.join', { session });
  b.client.drop();
  c.client.drop();
  c.run = b.run;
  assert.equal(c.connect(9).recovery.match, undefined);
  assert.equal(c.call('match.resume', { match }).code, 'not_found');
  assert.equal(c.call('pm.join', { session }).code, 'not_found');
  const forged = env.connect(identity(2));
  const token = identity(3).token;
  assert.equal(forged.hello({ token, recovery: { run: b.run, attempt: 9 } }).code, 'unauthorized');
  b.connect();
  assert.equal(b.call('pm.join', { session }).match, match);
});

test('RECOVERY: a game that starts again does not keep what the last one left', () => {
  const { env, a, b, match } = started();
  const again = b.restart();
  assert.equal(again.greeting.recovery.match, undefined);
  assert.deepEqual(a.events('match.ended').map((e) => [e.match, e.reason]), [[match, 'disconnect']]);
  assert.deepEqual(held(env), NOTHING);
  a.host();
  const other = a.restart();
  assert.equal(rows(env, 'player_matches'), 0);
  assert.equal(other.call('pm.join', { session: again.host() }).code, 'ok');
});

test('RECOVERY: a seat nobody takes again is free after the window, and the friend is told once', () => {
  const { env, a, b, session, match } = started();
  b.client.drop();
  env.advance(LIMITS.graceMs - 1);
  assert.equal(a.events('match.ended').length, 0);
  env.advance(1);
  env.advance(5000);
  assert.deepEqual(a.events('match.ended').map((e) => [e.match, e.reason]), [[match, 'disconnect']]);
  b.connect();
  assert.equal(b.call('pm.join', { session }).code, 'not_found');
  assert.ok(b.host());
  assert.ok(a.host());
});

test('RECOVERY: a player whose seat is empty enters another room at once', () => {
  const [env, a, b, c] = friends(3);
  b.call('pm.join', { session: a.host() });
  const other = c.host();
  b.back();
  assert.equal(b.call('pm.join', { session: other }).code, 'ok');
  assert.deepEqual(a.events('match.ended').map((e) => e.reason), ['disconnect']);
  assert.equal(rows(env, 'matches'), 1);
});

test('ROOM: the host comes back to the same room and its invites', () => {
  const [env, a, b] = friends();
  const session = a.host();
  const invite = a.invite(b);
  a.client.drop();
  assert.deepEqual(b.call('pm.search').sessions, []);
  assert.equal(b.call('friends.list').friends[0].online, false);
  assert.equal(b.call('pm.join', { session, invite }).code, 'host_away');
  env.advance(LIMITS.recoveryMs - 1);
  a.connect();
  assert.deepEqual(b.call('pm.search').sessions, []);
  assert.equal(b.call('friends.list').friends[0].state, 'online');
  assert.equal(a.host(), session);
  assert.equal(b.events('invite.ended').length, 0);
  assert.equal(b.call('pm.join', { session, invite }).code, 'ok');
});

test('ROOM: it closes when its host does not come back, and the friend is told once', () => {
  const [env, a, b] = friends();
  const session = a.host();
  const invite = a.invite(b);
  a.client.drop();
  env.advance(LIMITS.recoveryMs);
  env.advance(5000);
  assert.deepEqual(b.events('invite.ended').map((e) => [e.invite, e.reason]), [[invite, 'host_left']]);
  assert.deepEqual(held(env), NOTHING);
  a.connect();
  assert.notEqual(a.host(), session);
  assert.equal(b.call('pm.join', { session, invite }).code, 'not_found');
});

test('ROOM: a cancelled room does not come back', () => {
  const [env, a, b] = friends();
  const session = a.host();
  const invite = a.invite(b);
  a.call('pm.cancel');
  assert.deepEqual(b.events('invite.ended').map((e) => [e.invite, e.reason]), [[invite, 'cancelled']]);
  a.back();
  b.back();
  assert.deepEqual(b.greeting.recovery.invites, []);
  assert.notEqual(a.host(), session);
  assert.equal(b.call('pm.join', { session, invite }).code, 'not_found');
  assert.equal(rows(env, 'invites'), 0);
});

test('ROOM: a player who leaves on purpose leaves nothing waiting', () => {
  const [env, a, b, c] = friends(3);
  a.host();
  const invite = a.invite(b);
  const toA = (c.host(), c.invite(a));
  assert.equal(a.call('session.end').code, 'ok');
  a.client.drop();
  assert.deepEqual(b.events('invite.ended').map((e) => [e.invite, e.reason]), [[invite, 'host_left']]);
  assert.deepEqual(c.events('invite.ended').map((e) => [e.invite, e.reason, e.player]), [[toA, 'target_left', a.id]]);
  c.call('pm.cancel');
  assert.deepEqual(held(env), NOTHING);
});

test('INVITE: it outlives the lost connection of the player it was sent to', () => {
  const [env, a, b] = friends();
  const session = a.host();
  const invite = a.invite(b);
  b.client.drop();
  env.advance(10000);
  const open = b.connect().recovery.invites;
  assert.deepEqual(open.map((i) => [i.id, i.session, i.player, i.left]), [[invite, session, a.id, LIMITS.inviteMs - 10000]]);
  assert.equal(a.events('invite.ended').length, 0);
  assert.equal(b.call('invite.accept', { invite }).code, 'ok');
  assert.equal(b.call('pm.join', { session, invite }).code, 'ok');
});

test('INVITE: the player who sent it learns that the friend did not come back', () => {
  const [env, a, b] = friends();
  a.host();
  const invite = a.invite(b);
  b.client.drop();
  env.advance(LIMITS.recoveryMs);
  env.advance(LIMITS.inviteMs);
  assert.deepEqual(a.events('invite.ended').map((e) => [e.invite, e.reason, e.player]), [[invite, 'target_left', b.id]]);
  assert.deepEqual(b.connect().recovery.invites, []);
});

test('INVITE: the player who sent it learns that it was declined, once', () => {
  const [, a, b] = friends();
  a.host();
  const invite = a.invite(b);
  b.call('invite.decline', { invite });
  b.call('invite.decline', { invite });
  assert.deepEqual(a.events('invite.ended').map((e) => [e.invite, e.reason, e.player]), [[invite, 'declined', b.id]]);
  b.back();
  assert.deepEqual(b.greeting.recovery.invites, []);
});

test('EXPIRY: an invite opens its room until its last moment', () => {
  const [env, a, b] = friends();
  const session = a.host();
  const invite = a.invite(b);
  env.clock.now += LIMITS.inviteMs - 1;
  assert.equal(b.call('pm.join', { session, invite }).code, 'ok');
});

for (const [when, late] of [['at its last moment', 0], ['after it', 1]]) {
  test(`EXPIRY: an invite is refused ${when}, before any cleanup runs`, () => {
    const [env, a, b] = friends();
    const session = a.host();
    const invite = a.invite(b);
    env.clock.now += LIMITS.inviteMs + late;
    assert.equal(b.call('pm.join', { session, invite }).code, 'invite_expired');
    assert.equal(rows(env, 'matches'), 0);
    assert.equal(b.call('invite.accept', { invite }).code, 'invite_ended');
    env.advance(1000);
    assert.equal(a.events('invite.ended').length, 1);
    assert.equal(b.events('invite.ended').length, 1);
  });
}

test('EXPIRY: an invite that ends while its player is away does not come back', () => {
  const [env, a, b] = friends();
  const session = a.host();
  const invite = a.invite(b);
  env.advance(LIMITS.inviteMs - 5000);
  b.client.drop();
  env.clock.now += 5000;
  assert.deepEqual(b.connect().recovery.invites, []);
  assert.equal(b.call('pm.join', { session, invite }).code, 'invite_ended');
});

test('EXPIRY: accepting in time gives the game time to leave its menus, once', () => {
  const [env, a, b] = friends();
  const session = a.host();
  const invite = a.invite(b);
  env.clock.now += LIMITS.inviteMs - 1000;
  assert.equal(b.call('invite.accept', { invite }).left, LIMITS.acceptedInviteMs);
  env.advance(LIMITS.acceptedInviteMs - 1);
  assert.equal(b.call('invite.accept', { invite }).left, 1);
  assert.equal(b.call('pm.join', { session, invite }).code, 'ok');

  const [env2, a2, b2] = friends();
  const second = a2.host();
  const late = a2.invite(b2);
  env2.clock.now += LIMITS.inviteMs - 1000;
  b2.call('invite.accept', { invite: late });
  env2.clock.now += LIMITS.acceptedInviteMs;
  assert.equal(b2.call('pm.join', { session: second, invite: late }).code, 'invite_expired');
});

test('EXPIRY: a used invite does not open another match', () => {
  const [env, a, b] = friends();
  const first = a.host();
  const invite = a.invite(b);
  const { match } = b.call('pm.join', { session: first, invite });
  b.call('match.leave', { match });
  assert.equal(b.call('pm.join', { session: first, invite }).code, 'not_found');
  const next = a.host();
  assert.equal(b.call('pm.join', { session: next, invite }).code, 'invite_ended');
  assert.equal(rows(env, 'matches'), 0);
});

test('EXPIRY: an invite to another player is refused', () => {
  const [env, a, b, c] = friends(3);
  const session = a.host();
  const invite = a.invite(b);
  assert.equal(c.call('pm.join', { session, invite }).code, 'invite_ended');
  assert.equal(c.call('invite.accept', { invite }).code, 'invite_ended');
  assert.equal(rows(env, 'matches'), 0);
  assert.equal(b.call('pm.join', { session, invite }).code, 'ok');
});

test('EXPIRY: an invite sent again answers for the one it replaced', () => {
  const [env, a, b] = friends();
  const session = a.host();
  const old = a.invite(b);
  env.advance(LIMITS.inviteMs - 1000);
  a.host();
  assert.notEqual(a.invite(b), old);
  env.advance(2000);
  assert.equal(b.events('invite.ended').length, 0);
  assert.equal(b.call('pm.join', { session, invite: old }).code, 'ok');
});

test('RACE: an older connection of the game does not replace a newer one', () => {
  const [env, a, b] = friends();
  a.attempt = 5;
  a.back();
  const session = a.host();
  const late = env.connect(identity(1));
  assert.equal(late.hello({ recovery: { run: a.run, attempt: 2 } }).code, 'replaced');
  assert.equal(a.client.closedWith, null);
  late.drop();
  assert.equal(b.call('pm.search').sessions[0].session, session);
  assert.equal(b.call('pm.join', { session }).code, 'ok');
});

test('RACE: the old connection closing does not close the room of the new one', () => {
  const [, a, b] = friends();
  const session = a.host();
  const invite = a.invite(b);
  const old = a.client;
  a.connect();
  assert.equal(a.host(), session);
  old.drop();
  assert.equal(b.events('invite.ended').length, 0);
  assert.equal(b.call('pm.join', { session, invite }).code, 'ok');
});

test('RACE: the room of the last game does not outlive a newer game when its connection closes', () => {
  const [env, a, b] = friends();
  const session = a.host();
  const old = a.client;
  const next = new Game(env, 1);
  old.drop();
  assert.equal(rows(env, 'player_matches'), 0);
  assert.equal(b.call('pm.join', { session }).code, 'not_found');
  assert.ok(next.host());
});

test('RACE: two friends who join each other share one match', () => {
  const [env, a, b] = friends();
  const rooms = [a.host(), b.host()];
  const invites = [b.invite(a), a.invite(b)];
  const first = a.call('pm.join', { session: rooms[1], invite: invites[0] });
  const second = b.call('pm.join', { session: rooms[0], invite: invites[1] });
  assert.deepEqual([first.code, second.code], ['ok', 'not_found']);
  assert.deepEqual([rows(env, 'matches'), rows(env, 'player_matches'), rows(env, 'invites')], [1, 0, 0]);
});

test('RACE: a cancel and a join in either order leave one outcome', () => {
  const [env, a, b] = friends();
  const session = a.host();
  a.call('pm.cancel');
  assert.equal(b.call('pm.join', { session }).code, 'not_found');
  const { match } = b.call('pm.join', { session: a.host() });
  a.call('pm.cancel');
  a.call('match.leave', { match });
  assert.deepEqual(b.events('match.ended').map((e) => e.reason), ['left']);
  assert.deepEqual(held(env), NOTHING);
});

test('NOTICE: a match that never connected says so to a client that knows the word', () => {
  for (const [options, reason] of [[true, 'connect_failed'], [false, 'left']]) {
    const env = makeHub();
    const a = new Game(env, 1);
    const b = env.connect(identity(2));
    b.hello(options ? { recovery: { run: 'b'.repeat(16), attempt: 1 } } : {});
    befriend(a.client, b);
    const { match } = b.call('pm.join', { session: a.host() });
    a.call('match.leave', { match, why: 'connect_failed' });
    assert.deepEqual(b.events('match.ended').map((e) => e.reason), [reason]);
  }
});

test('RESTART: hibernation keeps rooms, invites and matches as they were', () => {
  const [env, a, b, c] = friends(3);
  const session = a.host();
  a.invite(b);
  for (let i = 0; i < 5; i++) env.restart({ keepSockets: true });
  assert.equal(c.call('pm.search').sessions[0].session, session);
  const { match } = b.call('pm.join', { session });
  env.restart({ keepSockets: true });
  assert.equal(b.call('match.endpoint', { match, port: 7002 }).code, 'ok');
  assert.equal(a.events('match.peer_lost').length, 0);
});

test('RESTART: a deploy loses the connections and nothing else', () => {
  const [env, a, b] = friends();
  const session = a.host();
  const invite = a.invite(b);
  env.restart();
  env.clock.now += 5000;
  env.restart();
  assert.equal(b.connect().recovery.invites[0].id, invite);
  a.connect();
  assert.equal(a.host(), session);
  const { match } = b.call('pm.join', { session, invite });
  env.restart();
  assert.equal(b.connect().recovery.match.match, match);
  assert.equal(a.connect().recovery.match.match, match);
});

test('RESTART: waking up does not make the window longer', () => {
  const [env, a, b] = friends();
  a.host();
  a.invite(b);
  env.restart();
  for (let i = 0; i < 5; i++) {
    env.clock.now += LIMITS.recoveryMs / 5;
    env.restart();
  }
  env.advance(0);
  assert.deepEqual(held(env), NOTHING);
});

test('RESTART: a connection whose end was never heard frees its player in time', () => {
  const { env, a, b, match } = started();
  env.host.conns.delete(b.client.conn);
  for (let i = 0; i < 3; i++) env.advance(SAMPLE_MS);
  assert.deepEqual(a.events('match.ended').map((e) => [e.match, e.reason]), [[match, 'disconnect']]);
  assert.deepEqual(held(env), NOTHING);
});

test('STORAGE: a join that cannot be stored leaves the room and the invite as they were', () => {
  const [env, a, b] = friends();
  const session = a.host();
  const invite = a.invite(b);
  const { sql } = env.host;
  const run = sql.run;
  sql.run = (query, ...args) => {
    if (query.includes('INSERT INTO match_telemetry')) throw new Error('disk full');
    return run(query, ...args);
  };
  assert.equal(b.call('pm.join', { session, invite }).code, 'internal');
  sql.run = run;
  assert.deepEqual([rows(env, 'matches'), rows(env, 'player_matches'), rows(env, 'invites')], [0, 1, 1]);
  assert.deepEqual([b.events('invite.ended').length, a.events('match.created').length], [0, 0]);
  assert.equal(b.call('pm.join', { session, invite }).code, 'ok');
});

test('GROWTH: nothing piles up over many matches, invites and lost connections', () => {
  const [env, a, b] = friends();
  const { hub, host } = env;
  const lists = () => [hub.relayRoutes.size, hub.relayMatches.size, hub.relayFaults.size, host.conns.size];
  const cycle = () => {
    env.advance(30000);
    const session = a.host();
    const invite = a.invite(b);
    a.back();
    b.back();
    assert.equal(a.host(), session);
    const { match, relay_token: token } = b.call('pm.join', { session, invite });
    a.call('match.transport', { match, transport: 'relay' });
    a.client.relay(frame(token));
    b.client.relay(frame(token));
    a.call('match.leave', { match });
    a.host();
    a.invite(b);
    env.advance(LIMITS.inviteMs);
    a.call('pm.cancel');
  };
  for (let i = 0; i < 5; i++) cycle();
  const warm = lists();
  for (let i = 0; i < 100; i++) cycle();
  assert.deepEqual(lists(), warm);
  assert.deepEqual(held(env), NOTHING);
});

test('GROWTH: relay frames and unchanged requests write nothing', () => {
  const { env, a, b, joined, match } = started();
  a.call('match.transport', { match, transport: 'relay' });
  a.client.relay(frame(joined.relay_token));
  const writes = [];
  const run = env.host.sql.run;
  env.host.sql.run = (query, ...args) => {
    writes.push(query);
    return run(query, ...args);
  };
  for (let i = 2; i < 200; i++) (i % 2 ? a : b).client.relay(frame(joined.relay_token, i));
  assert.deepEqual(writes, []);
});

// ---- clients up to 0.4.0, which never name their run ----
function publicClient(env, n) {
  const client = env.connect(identity(n), { ip: `203.0.113.${n}`, version: '0.4.0' });
  client.greeting = client.hello({ relay: true });
  return client;
}

test('PUBLIC: a 0.4.0 client is answered in the words it knows', () => {
  const env = makeHub();
  const b = publicClient(env, 2);
  const a = new Game(env, 1);
  befriend(a.client, b);
  assert.deepEqual([b.greeting.code, b.greeting.recovery, CAPABILITIES.protocol_version, PROTOCOL], ['ok', undefined, 3, 3]);
  const session = a.host();
  a.invite({ id: identity(2).player });
  a.client.drop();
  assert.equal(b.call('pm.join', { session }).code, 'offline');
  a.connect();
  a.host();
  assert.equal(b.call('pm.join', { session }).code, 'ok');
});

test('PUBLIC: a 0.4.0 client keeps the rules it was written for', () => {
  const env = makeHub();
  const a = publicClient(env, 1);
  const b = new Game(env, 2);
  befriend(a, b.client);
  a.call('pm.host', {});
  const { invite } = a.call('invite.send', { player: b.id });
  a.drop();
  assert.deepEqual(b.events('invite.ended').map((e) => [e.invite, e.reason]), [[invite, 'host_left']]);
  assert.deepEqual(held(env), NOTHING);
  const again = publicClient(env, 1);
  b.host();
  b.invite({ id: identity(1).player });
  again.drop();
  assert.deepEqual(b.events('invite.ended').map((e) => e.reason), ['target_left']);
});

for (const [host, guest] of [['0.4.0', 'new'], ['new', '0.4.0'], ['0.4.0', '0.4.0'], ['new', 'new']]) {
  test(`PUBLIC: ${host} host and ${guest} guest play on this service`, () => {
    const env = makeHub();
    const sit = (kind, n) => (kind === 'new' ? new Game(env, n) : publicClient(env, n));
    const [a, b] = [sit(host, 1), sit(guest, 2)];
    befriend(a.client ?? a, b.client ?? b);
    for (let i = 0; i < 3; i++) {
      env.advance(30000);
      const { session } = a.call('pm.host', {});
      a.call('invite.send', { player: identity(2).player });
      const { code, match, relay_token: token } = b.call('pm.join', { session });
      assert.equal(code, 'ok');
      a.call('match.endpoint', { match, port: 7001 });
      b.call('match.endpoint', { match, port: 7002 });
      assert.equal(a.call('match.transport', { match, transport: 'relay' }).code, 'ok');
      (a.client ?? a).relay(frame(token));
      assert.equal((b.client ?? b).binary.length, i + 1);
      b.call('match.leave', { match });
      assert.deepEqual(a.events('match.ended').map((e) => e.reason), ['left']);
    }
    assert.deepEqual(held(env), NOTHING);
  });
}

test('PUBLIC: this client plays on the 0.4.0 service', () => {
  const clock = { now: 1_700_000_000_000 };
  const host = new LocalHost(sqliteStore(), { now: () => clock.now });
  const hub = new PublicHub(host);
  const [a, b] = [1, 2].map((n) => new Client(hub, host, identity(n), { ip: `203.0.113.${n}` }));
  for (const [i, client] of [a, b].entries()) {
    const greeting = client.hello({ relay: true, recovery: { run: String(i).repeat(16), attempt: 1 } });
    assert.deepEqual([greeting.code, greeting.capabilities.match_recovery, greeting.recovery], ['ok', undefined, undefined]);
  }
  befriend(a, b);
  const { session } = a.call('pm.host', {});
  const { invite } = a.call('invite.send', { player: b.who.player });
  const { code, match } = b.call('pm.join', { session, invite });
  assert.equal(code, 'ok');
  assert.equal(b.call('match.leave', { match, why: 'connect_failed' }).code, 'ok');
  assert.deepEqual(a.events('match.ended').map((e) => e.reason), ['left']);
});

test('PUBLIC: the 0.4.0 database opens here, and this one opens there', () => {
  const sql = sqliteStore();
  const host = new LocalHost(sql, { now: () => 1_700_000_000_000 });
  const before = new PublicHub(host);
  const people = [1, 2].map((n) => new Client(before, host, identity(n), {}));
  for (const person of people) person.hello({ relay: true });
  befriend(...people);
  people[0].call('pm.host', {});
  const { match } = people[1].call('pm.join', { session: sql.get('SELECT id FROM player_matches').id });
  const hub = new Hub(host);
  for (const person of people) person.hub = hub;
  assert.deepEqual([hub.stats().players, hub.stats().friendships, hub.stats().matches], [2, 1, 1]);
  assert.equal(people[1].call('match.leave', { match }).code, 'ok');
  assert.equal(people[0].call('pm.host', {}).code, 'ok');
  host.conns.clear();
  const back = new PublicHub(host);
  assert.deepEqual([back.stats().players, back.stats().friendships, back.stats().player_matches], [2, 1, 0]);
});
