// WORKER-ADMIN: what the report system must leave alone: who the Worker is, the online protocol and the game itself.
import assert from 'node:assert/strict';
import { existsSync, readdirSync, readFileSync } from 'node:fs';
import { dirname, join } from 'node:path';
import { test } from 'node:test';
import { fileURLToPath } from 'node:url';

import { GAME_ID, PROTOCOL } from '../src/protocol.js';

const lobby = join(dirname(fileURLToPath(import.meta.url)), '..');
const src = join(lobby, '..', '..', 'src');
const read = (path) => readFileSync(path, 'utf8').replaceAll('\r\n', '\n');

test('WORKER-ADMIN: the Worker keeps its name, its Durable Object, its migration and its bindings', () => {
  const config = read(join(lobby, 'wrangler.toml')).split('\n').map((line) => line.trim()).filter((line) => line && !line.startsWith('#'));
  assert.deepEqual(config, ['name = "ssf2t-lobby"', 'main = "src/worker.js"', 'compatibility_date = "2025-09-01"',
    '[[durable_objects.bindings]]', 'name = "LOBBY"', 'class_name = "SSF2TLobby"', '[[migrations]]', 'tag = "v1"',
    'new_sqlite_classes = ["SSF2TLobby"]', '[[ratelimits]]', 'name = "WS_UPGRADE_LIMITER"', 'namespace_id = "2002"',
    'simple = { limit = 30, period = 60 }']);
});

test('WORKER-ADMIN: the online protocol version and game id are those of 0.4.0', () => {
  assert.equal(PROTOCOL, 3);
  assert.equal(GAME_ID, 'ssf2t-hd-remix-pc');
});

test('WORKER-ADMIN: fights, rollback and characters know nothing of reports', { skip: !existsSync(src) }, () => {
  const files = ['character', 'netplay'].flatMap((folder) => readdirSync(join(src, folder), { recursive: true })
    .filter((name) => /\.(cpp|h)$/.test(name)).map((name) => join(src, folder, name)));
  files.push(...readdirSync(src).filter((name) => /^(netplay|match_|player_match|fight_|guest_)\w*\.(cpp|h)$/.test(name)).map((name) => join(src, name)));
  assert.ok(files.length > 50);
  const touched = files.filter((file) => /report_tracker|report_history|bug_report|incident/.test(read(file)));
  assert.deepEqual(touched, []);
});
