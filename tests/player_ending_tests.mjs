// The endings tests/fight_match.mjs must tell apart, with small programs in place of the game.
// Run: node tests/player_ending_tests.mjs [--defect=<name in DEFECTS>]
import { spawn } from 'node:child_process';
import { setTimeout as sleep } from 'node:timers/promises';

import { Ending } from './player_ending.mjs';

const LIMIT = 30;
// How long a state that must last is watched, once the program has proved it.
const LASTS = 1;
// Windows ends the children of a Node program with it, unless they are detached. This one learns from its input that the
// program is gone, and says so on the output it was left.
const HOLDER = `const held = () => console.log('@held'); process.stdin.once('end', held).once('error', held).resume();
  console.log('@holding'); setTimeout(() => {}, 60000)`;
const AFTER_ORDER = (then) => `process.stdin.once('data', () => { ${then} })`;
const PROGRAMS = {
  ends: { code: `console.log('@bye'); ${AFTER_ORDER('process.exit(0)')}`, order: '@bye', state: 'ended', says: /^its process ended with 0, \d+\.\d s after its goodbye$/ },
  'ends with an error': { code: `console.log('@bye'); ${AFTER_ORDER('process.exit(3)')}`, order: '@bye', state: 'ended', says: /ended with 3, \d/ },
  'ends without a goodbye': { code: ';', state: 'ended', says: /ended with 0, without a goodbye$/ },
  'leaves its output to another program': {
    code: `const c = require('node:child_process').spawn(process.execPath, ['-e', ${JSON.stringify(HOLDER)}],
             { stdio: ['pipe', 'inherit', 'ignore'], detached: true, windowsHide: true });
           console.log('@pid ' + c.pid); ${AFTER_ORDER("process.stdout.write('@bye\\n', () => process.exit(0))")}`,
    order: '@holding', proof: '@held', state: 'output held', says: /ended with 0, .* later something still holds its output$/,
  },
  'stays after its goodbye': { code: `console.log('@bye'); ${AFTER_ORDER("console.log('@alive')")}; setInterval(() => {}, 1000)`, order: '@bye', proof: '@alive', state: 'running', says: /has not ended, .* after its goodbye; \d+ threads: \S/ },
};

class GoodbyeIsAnEnd extends Ending {
  saidGoodbye() {
    super.saidGoodbye();
    this.code ??= 0;
    this.mark('exited');
    this.mark('closed');
  }
}
class ExitIsAnEnd extends Ending {
  mark(stage) {
    super.mark(stage);
    if (stage === 'exited') super.mark('closed');
  }
}
class OnlyTheOutputCounts extends Ending {
  get state() {
    return this.at.closed ? 'ended' : 'running';
  }
}
const DEFECTS = {
  goodbye_taken_for_the_end: { kind: GoodbyeIsAnEnd, fails: {
    'ends with an error': /^ended: its process ended with 0,/, 'leaves its output to another program': /^ended: /, 'stays after its goodbye': /^ended: / } },
  held_output_unseen: { kind: ExitIsAnEnd, fails: { 'leaves its output to another program': /^ended: its process ended with 0,/ } },
  held_output_taken_for_a_hang: { kind: OnlyTheOutputCounts, fails: { 'leaves its output to another program': /^running: its process has not ended,/ } },
};

async function fails(kind, { code, order, proof, state, says }) {
  const child = spawn(process.execPath, ['-e', code], { stdio: ['pipe', 'pipe', 'inherit'], windowsHide: true });
  const ending = new kind(child);
  const exited = new Promise((resolve) => child.once('exit', resolve));
  const closed = new Promise((resolve) => child.once('close', () => resolve(true)));
  let holder = 0, text = '', look = () => {};
  child.stdin.on('error', () => {});
  child.stdout.on('data', (data) => {
    text += data;
    holder = Number(/@pid (\d+)\s/.exec(text)?.[1] ?? 0);
    if (text.includes('@bye') && !ending.at.goodbye) ending.saidGoodbye();
    if (order && text.includes(order)) { order = ''; child.stdin.write('go\n'); }
    look();
  });
  const proved = proof && Promise.race([
    new Promise((resolve) => { look = () => { if (text.includes(proof)) resolve(true); }; }), sleep(LIMIT * 1000, false, { ref: false })]);
  try {
    if (proof && !await proved) return `never said ${proof}, after: ${text.trim().replaceAll(/\s+/g, ' ')}`;
    if (state === 'output held') await exited;
    const seen = await ending.within(proof ? LASTS : LIMIT);
    const said = ending.describe();
    return seen === state && says.test(said) ? '' : `${seen}: ${said}`;
  } finally {
    child.kill('SIGKILL');
    if (holder) try { process.kill(holder, 'SIGKILL'); } catch { /* it has ended */ }
    if (!await Promise.race([closed, sleep(LIMIT * 1000, false, { ref: false })])) throw new Error(`process ${child.pid} or ${holder} still holds the output`);
  }
}

async function failing(kind) {
  const names = Object.keys(PROGRAMS);
  const results = await Promise.all(names.map((name) => fails(kind, PROGRAMS[name])));
  names.forEach((name, index) => { if (results[index]) console.log(`  a program that ${name} is seen as ${results[index]}`); });
  return Object.fromEntries(names.map((name, index) => [name, results[index]]).filter(([, result]) => result));
}

const name = process.argv[2]?.replace(/^--defect=/, '');
if (name && !DEFECTS[name]) {
  console.log(`unknown defect ${name}`);
  process.exit(2);
}
const healthy = Object.keys(await failing(Ending)).length;
let ok = healthy === 0;
if (name && ok) {
  console.log('with the defect');
  const seen = await failing(DEFECTS[name].kind);
  const wanted = DEFECTS[name].fails;
  ok = Object.keys(seen).join() === Object.keys(wanted).join() && Object.keys(wanted).every((program) => wanted[program].test(seen[program]));
  console.log(ok ? 'the defect is detected' : 'the defect was not detected exactly');
} else {
  console.log(`${Object.keys(PROGRAMS).length} checks, ${healthy} failures`);
}
process.exit(ok ? 0 : 1);
