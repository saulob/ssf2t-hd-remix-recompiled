// The fights of ssf2t_secret_determinism_tests on Windows and on Linux: one digest of every compared frame per fight, and
// both systems must print the same. With the defect of addresses that depend on the heap, the lists must part.
// Run: node tests/fight_digests.mjs --image base013|tu023 --windows FOLDER --distro NAME --linux FOLDER

import { spawn } from 'node:child_process';
import path from 'node:path';
import { parseArgs } from 'node:util';

const FIGHTS = 32;
const EXTRA = /\b(17|18)\b/; // Evil Ryu and Violent Ken as the suite numbers them

const { values: options } = parseArgs({
  options: { image: { type: 'string' }, windows: { type: 'string' }, distro: { type: 'string' }, linux: { type: 'string' } },
});
if (!options.image || !options.windows || !options.distro || !options.linux) {
  console.error('usage: node tests/fight_digests.mjs --image base013|tu023 --windows FOLDER --distro NAME --linux FOLDER');
  process.exit(2);
}

function digests(name, command, args) {
  return new Promise((resolve, reject) => {
    const child = spawn(command, args, { stdio: ['ignore', 'pipe', 'inherit'], windowsHide: true });
    let text = '';
    child.stdout.setEncoding('utf8').on('data', (part) => { text += part; });
    child.on('error', reject);
    child.on('close', (code) => {
      const fights = text.split(/\r?\n/).filter((line) => /^(Classic|Remix) .*: [0-9a-f]{16}$/.test(line));
      if (fights.length === FIGHTS) return resolve({ code, fights });
      reject(new Error(`${name} printed ${fights.length} fights, wanted ${FIGHTS}, and ended with ${code}:\n${text.slice(-2000)}`));
    });
  });
}

const onWindows = (target, mode) =>
  digests(`Windows ${mode}`, path.join(options.windows, `${target}.exe`), [options.image, mode]);
const onLinux = (target, mode) =>
  digests(`Linux ${mode}`, 'wsl.exe', ['-d', options.distro, '--cd', '/', '--exec', `${options.linux}/${target}`, options.image, mode]);

const [windows, linux] = await Promise.all([
  onWindows('ssf2t_secret_determinism_tests', '--print'),
  onLinux('ssf2t_secret_determinism_tests', '--print'),
]);
const parted = windows.fights.filter((fight, i) => fight !== linux.fights[i]);
for (const fight of parted) console.log(`FAIL Windows and Linux part in ${fight}`);
if (parted.length || windows.code !== 0 || linux.code !== 0) {
  console.log(`${parted.length} of ${FIGHTS} fights differ; Windows ended with ${windows.code}, Linux with ${linux.code}`);
  process.exit(1);
}
console.log(`${FIGHTS} fights, the same on Windows and on Linux`);

const defective = await onLinux('ssf2t_secret_determinism_defect_tests', '--print=addresses_from_heap');
const caught = defective.fights.filter((fight, i) => fight !== windows.fights[i]);
if (!caught.length || !caught.every((fight) => EXTRA.test(fight.split(':')[0]))) {
  console.log(`FAIL addresses from the heap: ${caught.length} fights differ, wanted some, all with Evil Ryu or Violent Ken`);
  process.exit(1);
}
console.log(`with addresses from the heap, ${caught.length} fights differ, all with Evil Ryu or Violent Ken`);
