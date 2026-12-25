// Runs a list of defects against a temporary copy of the Worker: each one puts one defect into the sources, and the named
// test must then fail on an assertion. The healthy copy runs first. A crash, a time-out, a syntax error or any other
// failing test does not count. The checkout is only read.
import { spawnSync } from 'node:child_process';
import { cpSync, existsSync, mkdirSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { fileURLToPath } from 'node:url';

const lobby = fileURLToPath(new URL('..', import.meta.url));
const repo = join(lobby, '..', '..');
let work;
let copy;
const quoted = (text) => text.replace(/[.*+?^${}()|[\]\\/]/g, '\\$&');

function run(file, only) {
  const args = ['--test', '--test-reporter=tap', ...(only ? [`--test-name-pattern=^${quoted(only)}`] : []), file];
  const done = spawnSync(process.execPath, args, { cwd: copy, encoding: 'utf8', timeout: 120000 });
  const output = `${done.stdout ?? ''}${done.stderr ?? ''}`;
  // A failed test is "not ok N - name" at the outermost level, followed by its YAML block.
  const failed = output.split(/^(?=(?:not )?ok \d+ - )/m).filter((part) => part.startsWith('not ok '))
    .map((part) => ({ name: part.slice(part.indexOf(' - ') + 3, part.indexOf('\n')), assertion: /code: '?ERR_ASSERTION/.test(part) }));
  const passed = [...output.matchAll(/^ok \d+ - (.*)$/gm)].length;
  return { finished: done.status !== null && !done.error, failed, passed, output };
}

function check(defect) {
  const path = join(copy, defect.file);
  const healthy = readFileSync(path, 'utf8');
  const text = healthy.replaceAll('\r\n', '\n');
  if (text.split(defect.find).length !== 2) return `the source no longer holds exactly one: ${defect.find}`;
  try {
    writeFileSync(path, text.replace(defect.find, () => defect.replace));
    const result = run(defect.in, defect.test);
    if (!result.finished) return 'the tests did not finish';
    if (result.failed.length !== 1) return `${result.failed.length} tests failed instead of one\n${result.output.slice(-1500)}`;
    if (!result.failed[0].name.startsWith(defect.test)) return `another test failed: ${result.failed[0].name}`;
    return result.failed[0].assertion ? '' : `the test failed without an assertion\n${result.output.slice(-1500)}`;
  } finally {
    writeFileSync(path, healthy);
  }
}

// `defects`: { id, file, in, test, find, replace }; `test` is the start of the name of the test in the file `in`. The number
// of defects that were not caught.
export function runCounterproofs(defects) {
  let bad = 0;
  work = mkdtempSync(join(tmpdir(), 'ssf2t-counterproofs-'));
  copy = join(work, 'server', 'ssf2t-lobby');
  try {
    cpSync(lobby, copy, { recursive: true, filter: (path) => !/[\\/](node_modules|\.wrangler)([\\/]|$)/.test(path) });
    if (existsSync(join(repo, 'src'))) {
      mkdirSync(join(work, 'src'));
      cpSync(join(repo, 'src'), join(work, 'src'), { recursive: true });
    }
    for (const folder of ['icons', 'windows']) {
      cpSync(join(repo, 'packaging', folder), join(work, 'packaging', folder), { recursive: true });
    }
    for (const file of new Set(defects.map((defect) => defect.in))) {
      const healthy = run(file);
      if (healthy.finished && !healthy.failed.length && healthy.passed) continue;
      console.log(`FAIL the healthy sources do not pass ${file}\n${healthy.output.slice(-2000)}`);
      bad++;
    }
    if (!bad) {
      for (const defect of defects) {
        const problem = check(defect);
        console.log(problem ? `FAIL ${defect.id}: ${problem}` : `caught: ${defect.id}`);
        if (problem) bad++;
      }
      console.log(`${defects.length - bad} of ${defects.length} defects caught`);
    }
  } finally {
    rmSync(work, { recursive: true, force: true });
  }
  return bad;
}
