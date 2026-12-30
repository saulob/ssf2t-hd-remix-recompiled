// Which changes take back the result of a validation step (tools/step-keys.mjs), over a small checkout made here.
// Run: node tests/step_keys_tests.mjs [--defect=<name in DEFECTS>]
import { mkdirSync, mkdtempSync, readFileSync, rmSync, utimesSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import path from 'node:path';
import { fileURLToPath, pathToFileURL } from 'node:url';

const TOOL = path.join(path.dirname(fileURLToPath(import.meta.url)), '..', 'tools', 'step-keys.mjs');
const FOLDER = mkdtempSync(path.join(tmpdir(), 'ssf2t_step_keys_'));
process.on('exit', () => rmSync(FOLDER, { recursive: true, force: true }));

const DEFECTS = {
  libraries_ignored: { from: "const parts = ['libraries', 'game',", to: "const parts = ['game',", fails: ['a library'] },
  source_reads_missed: { from: 'composes = true;', to: 'composes = false;', fails: ['a source the suite reads', 'a source of a suite that is not understood'] },
  names_alone_compared: {
    from: '`${path.relative(this.root, file)}|${hashFile(file)}`', to: 'file',
    fails: ['the program', 'a library', 'a built file the suite names', 'a source the suite reads', 'a source of a suite that is not understood', 'a game file', 'a program the suite starts',
      'a file that changes while the steps run'],
  },
  arguments_ignored: { from: '`definition=${short(definition)}`', to: '`definition=${short("")}`', fails: ['the arguments'] },
  build_folder_taken_for_source: {
    from: 'rest === built || rest.startsWith(`${built}/`)', to: 'false',
    fails: ['something else that is built', 'a program the suite starts', 'a file that changes while the steps run'],
  },
  change_during_run_unseen: { from: 'checkout.contents(part) !== parts[part].hash', to: 'false', fails: ['a file that changes while the steps run'] },
};

const SUITE = 'ssf2t_reader_tests', PLAIN = 'ssf2t_plain_tests', ODD = 'ssf2t_odd_tests', STARTER = 'ssf2t_starter_tests';

// Where the build of Windows and that of Linux are.
const BUILDS = ['build', 'out/build/parity'];

// A program that names the same files whatever its other contents are.
const plainProgram = (root, build, rest) => `program\0${root}/tests/plain_tests.cpp\0${root}/${build}\0${root}/${build}/data.bin\0${rest}`;

function checkout(name, build) {
  const root = path.join(FOLDER, name).replaceAll('\\', '/');
  const write = (file, text) => {
    mkdirSync(path.dirname(path.join(root, file)), { recursive: true });
    writeFileSync(path.join(root, file), text);
  };
  write(`${build}/CMakeCache.txt`, `CMAKE_HOME_DIRECTORY:INTERNAL=${root}\r\n`);
  write(`${build}/${SUITE}.exe`, `program\0${root}\0more`);
  write(`${build}/${PLAIN}.exe`, plainProgram(root, build, 'more'));
  write(`${build}/data.bin`, 'data');
  write(`${build}/${ODD}.exe`, `program\0${root}\0more`);
  write(`${build}/${STARTER}.exe`, 'program\0ssf2t_helper.exe\0more');
  write(`${build}/ssf2t_helper.exe`, 'helper');
  write(`${build}/runtime.dll`, 'library');
  write('tests/reader_tests.cpp', '#include "reader.h"\n');
  write('tests/reader.h', 'const auto file = fs::path(SSF2T_SOURCE_DIR) / "src" / "a.cpp";\n');
  write('tests/plain_tests.cpp', 'int main() {}\n');
  write('tests/odd_tests.cpp', 'const std::string root = SSF2T_SOURCE_DIR;\n');
  write('src/a.cpp', 'source');
  write('docs/a.md', 'document');
  write('game/extracted/default.xex', 'image');
  write('game/references/notes.txt', 'notes');
  const program = (exe) => path.join(root, build, `${exe}.exe`);
  const request = {
    root, build: path.join(root, build), libraries: [path.join(root, build)],
    steps: [{ id: 'reads', definition: 'a', programs: [program(SUITE)], suite: true }, { id: 'plain', definition: 'a', programs: [program(PLAIN)], suite: true },
      { id: 'odd', definition: 'a', programs: [program(ODD)], suite: true }, { id: 'starts', definition: 'a', programs: [program(STARTER)], suite: true },
      { id: 'script', definition: 'a', reads: ['source'] }, { id: 'gone', definition: 'a', programs: [program('ssf2t_gone_tests')], suite: true }],
  };
  return { root, build, write, request };
}

const SUITES = ['reads', 'plain', 'odd', 'starts'];
// What changes, and the steps that must run again: no more and no fewer.
const CHANGES = {
  'nothing': { change: () => {}, again: [] },
  'only the time of a file': { change: ({ root }) => utimesSync(path.join(root, 'src/a.cpp'), new Date(0), new Date(0)), again: [] },
  'the program': { change: ({ root, build, write }) => write(`${build}/${PLAIN}.exe`, plainProgram(root, build, 'other')), again: ['plain'] },
  'a library': { change: ({ build, write }) => write(`${build}/runtime.dll`, 'another'), again: [...SUITES, 'script'] },
  'a source the suite reads': { change: ({ write }) => write('src/a.cpp', 'another'), again: ['reads', 'odd', 'script'], only: ['reads'] },
  'a source of a suite that is not understood': { change: ({ write }) => write('docs/a.md', 'another'), again: ['odd', 'script'], only: ['odd'] },
  'a source of a script': { change: ({ write }) => write('docs/b.md', 'new'), again: ['odd', 'script'], only: ['script'] },
  'a game file': { change: ({ write }) => write('game/extracted/default.xex', 'another'), again: [...SUITES, 'script'] },
  'notes nothing reads': { change: ({ write }) => write('game/references/notes.txt', 'another'), again: [] },
  'a program the suite starts': { change: ({ build, write }) => write(`${build}/ssf2t_helper.exe`, 'another'), again: ['starts'] },
  'something else that is built': { change: ({ build, write }) => write(`${build}/CMakeFiles/other.o`, 'object'), again: [] },
  'a built file the suite names': { change: ({ build, write }) => write(`${build}/data.bin`, 'another'), again: ['plain'] },
  'the arguments': { change: ({ request }) => { request.steps[1].definition = 'b'; }, again: ['plain'] },
  'a setting of the environment': { change: () => {}, environment: { SSF2T_OTHER: '1' }, again: [...SUITES, 'script'] },
};

async function failing({ keysOf, changedSince }, name) {
  const failed = [];
  const expect = (what, seen, wanted) => {
    if (seen.join() === wanted.join()) return;
    console.log(`  ${what}: ${seen.join(', ') || 'nothing'} runs again, wanted ${wanted.join(', ') || 'nothing'}`);
    if (!failed.includes(what)) failed.push(what);
  };
  let index = 0;
  for (const build of BUILDS) for (const [what, { change, again, only, environment = {} }] of Object.entries(CHANGES)) {
    const place = checkout(`${name}-${++index}`, build);
    const before = keysOf(place.request, {}).keys;
    if ('gone' in before) expect('a program that is not there', ['a key'], []);
    change(place);
    const after = keysOf(place.request, environment).keys;
    const changed = Object.keys(before).filter((id) => before[id] !== after[id]);
    // With a defect, only the step the change is about says which rule is broken.
    expect(what, only ? changed.filter((id) => only.includes(id)) : changed, only ?? again);
    if (!name.startsWith('defect')) expect(what, changed, again);
  }
  for (const build of BUILDS) {
    const place = checkout(`${name}-${++index}`, build);
    const { state } = keysOf(place.request, {});
    const kept = JSON.parse(JSON.stringify(state));
    utimesSync(path.join(place.root, 'src/a.cpp'), new Date(0), new Date(0));
    expect('a file that is only touched while the steps run', changedSince(kept), []);
    place.write(`${build}/ssf2t_helper.exe`, 'another');
    expect('a file that changes while the steps run', changedSince(kept), ['starts']);
  }
  return failed;
}

const name = process.argv[2]?.replace(/^--defect=/, '');
if (name && !DEFECTS[name]) {
  console.log(`unknown defect ${name}`);
  process.exit(2);
}
const healthy = await failing(await import(pathToFileURL(TOOL)), 'healthy');
let ok = !healthy.length;
if (name && ok) {
  const { from, to, fails } = DEFECTS[name];
  const text = readFileSync(TOOL, 'utf8');
  const file = path.join(FOLDER, 'defective.mjs');
  writeFileSync(file, text.replace(from, () => to));
  console.log('with the defect');
  const seen = text.split(from).length === 2 ? await failing(await import(pathToFileURL(file)), 'defect') : ['the defect does not apply'];
  ok = seen.sort().join() === [...fails].sort().join();
  console.log(ok ? 'the defect is detected' : 'the defect was not detected exactly');
} else {
  console.log(`${BUILDS.length * (Object.keys(CHANGES).length + 2)} checks, ${healthy.length} failures`);
}
process.exit(ok ? 0 : 1);
