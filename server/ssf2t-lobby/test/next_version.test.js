// This release beside v0.4.0: the version text it sends, on this service and on the one v0.4.0 was released with.
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { test } from 'node:test';

import { LocalHost, sqliteStore } from '../local/host.js';
import { Hub } from '../src/hub.js';
import { Hub as PublicHub } from './public_0_4_0/hub.js';
import { Client, befriend, identity } from './harness.js';

const CMAKE = new URL('../../../CMakeLists.txt', import.meta.url);
const [, VERSION] = readFileSync(CMAKE, 'utf8').match(/^project\(ssf2t_hd_remix VERSION (\d+\.\d+\.\d+) /m);

for (const [service, Service] of [['this service', Hub], ['the 0.4.0 service', PublicHub]]) {
  test(`NEXT-VERSION: ${service} takes ${VERSION} beside 0.4.0, in the lobby, in friends and in the counts`, () => {
    const clock = { now: 1_700_000_000_000 };
    const host = new LocalHost(sqliteStore(), { now: () => clock.now });
    const hub = new Service(host);
    const [now, old] = [VERSION, '0.4.0'].map((version, i) => new Client(hub, host, identity(i + 1), { ip: `203.0.113.${i + 1}`, version }));
    for (const client of [now, old]) assert.equal(client.hello({ relay: true }).code, 'ok');
    befriend(now, old);
    assert.equal(now.call('lobby.publish', { visible: true }).code, 'ok');
    assert.deepEqual(old.call('lobby.list').players.map((row) => row.version), [VERSION]);
    const counted = hub.metricsSummary().live.version;
    assert.deepEqual([VERSION, '0.4.0', 'Other', 'Unknown'].map((value) => counted.find((row) => row.value === value)?.count), [1, 1, undefined, undefined]);
  });

  test(`NEXT-VERSION: ${service} stores a report of ${VERSION} with its version`, () => {
    const host = new LocalHost(sqliteStore(), { now: () => 1_700_000_000_000 });
    const hub = new Service(host);
    const client = new Client(hub, host, identity(1), { ip: '203.0.113.1', version: VERSION });
    client.hello({});
    const { code, ticket } = client.call('incident.file', { description: 'The game froze on the title screen.', launcher_version: VERSION,
      guest: 'base013', platform: 'Linux', operating_system: 'Ubuntu 24.04', runtime: 'ReXGlue SDK 0.16.1',
      log_file: 'ssf2t_hd_remix_001.log', log_clipped: 'no', log_text: 'a line\n' });
    assert.equal(code, 'ok');
    assert.equal(host.sql.get('SELECT launcher_version AS version FROM incidents WHERE ticket = ?', ticket).version, VERSION);
  });
}
