// The launcher reads the result from the exit status. launchd owns the lobby across game and launcher restarts.
import { spawnSync } from 'node:child_process';
import { mkdirSync, mkdtempSync, rmSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { setTimeout as delay } from 'node:timers/promises';

import { PROTOCOL, SERVICE } from '../src/protocol.js';

const label = 'org.ssf2t-hd-remix.local-lobby';
const domain = `gui/${process.getuid()}`;
const target = `${domain}/${label}`;
const [action, profile] = process.argv.slice(2);
const [stopped, running, external, occupied, failed] = [0, 10, 11, 12, 13];
const launchctl = (...args) => spawnSync('/bin/launchctl', args, { encoding: 'utf8', timeout: 3000 });

async function status() {
  try {
    const response = await fetch('http://127.0.0.1:8791/health', { signal: AbortSignal.timeout(700), redirect: 'error' });
    if (!response.ok) return occupied;
    const body = await response.json();
    if (body.service !== SERVICE || body.protocol !== PROTOCOL) return occupied;
    return launchctl('print', target).stdout?.includes('state = running') ? running : external;
  } catch (error) {
    return error.cause?.code === 'ECONNREFUSED' ? stopped : occupied;
  }
}

async function manage() {
  const before = await status();
  if (action === 'status') return before;
  if (action === 'stop') {
    if (before !== running) return before;
    if (launchctl('bootout', target).status !== 0) return failed;
  } else if (action === 'start') {
    if (before !== stopped) return before;
    mkdirSync(profile, { recursive: true });
    const dir = mkdtempSync(join(tmpdir(), 'ssf2t-lobby-'));
    try {
      const plist = join(dir, 'lobby.plist');
      const log = join(profile, 'local-lobby.log');
      const job = { Label: label, ProgramArguments: [process.execPath, join(import.meta.dirname, 'server.js'),
        '--db', join(profile, 'local-lobby.sqlite')], RunAtLoad: true, StandardErrorPath: log, StandardOutPath: log };
      const write = spawnSync('/usr/bin/plutil', ['-convert', 'xml1', '-o', plist, '-'], { input: JSON.stringify(job) });
      if (write.status !== 0) return failed;
      // A crashed, one-shot job stays registered until the login session ends.
      if (launchctl('print', target).stdout?.includes('state = not running')) launchctl('bootout', target);
      const result = launchctl('bootstrap', domain, plist);
      if (result.status !== 0 && launchctl('print', target).status !== 0) return failed;
    } finally {
      rmSync(dir, { recursive: true, force: true });
    }
  } else {
    return failed;
  }
  for (let i = 0; i < 40; ++i) {
    await delay(100);
    const after = await status();
    if (action === 'stop' ? after === stopped : after !== stopped) return after;
  }
  return failed;
}

try {
  process.exitCode = await manage();
} catch (error) {
  console.error(error.message);
  process.exitCode = failed;
}
