// What the result of a validation step rests on, as text of the form "part=hash;part=hash". The same text means that an
// earlier PASS still holds. Every hash is of contents; a file whose use is not understood counts as used.
//
//   node tools/step-keys.mjs REQUEST STATE     print "id<TAB>key" for each step, and keep in STATE what they were made from
//   node tools/step-keys.mjs --changed STATE   print the ids whose files are no longer the same
//
// REQUEST: { root, build, libraries: [folder], steps: [{ id, definition, programs: [file], suite: bool, reads: [part] }] }
// Parts to read: "source" (the whole checkout), "source/<folder>" and "game".
import { createHash } from 'node:crypto';
import { closeSync, existsSync, lstatSync, openSync, readdirSync, readFileSync, readSync, realpathSync, statSync, writeFileSync } from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

// Made by a build, a download or a program, never by hand; "game" is a part of its own.
const NOT_SOURCE = new Set(['.git', '.vs', '.vscode', '.claude', 'node_modules', '__pycache__', 'out', 'AppDir', 'dist', 'game', 'user_data',
  'rexglue-sdk-src', 'appimage-runtime', 'tools/rexglue', 'tools/appimage', 'tools/node']);
const NOT_A_RESULT = /^SSF2T_(PROGRESS|RUN_OWNER|WSL_DISTRO|WORK)$/;
const GAME = 'ssf2t_hd_remix';  // no suite starts it; its name is also the one of its settings
const CODE = /\.(c|cc|cpp|h|hpp|inc|inl)$/i;

const short = (text) => createHash('sha256').update(text).digest('hex').slice(0, 16);

function walk(folder, leaveOut = () => false, found = []) {
  if (!existsSync(folder)) return found;
  for (const name of readdirSync(folder).sort()) {
    const file = path.join(folder, name);
    if (leaveOut(file)) continue;
    const kind = lstatSync(file);
    if (kind.isSymbolicLink()) {
      const target = existsSync(file) && statSync(file);
      if (target) target.isDirectory() ? walk(realpathSync(file), leaveOut, found) : found.push(file);
    } else if (kind.isDirectory()) walk(file, leaveOut, found);
    else if (kind.isFile()) found.push(file);
  }
  return found;
}

function hashFile(file) {
  const hash = createHash('sha256');
  const block = Buffer.allocUnsafe(4 << 20);
  const input = openSync(file, 'r');
  try {
    for (let read; (read = readSync(input, block, 0, block.length, null)) > 0;) hash.update(block.subarray(0, read));
  } finally {
    closeSync(input);
  }
  return hash.digest('hex');
}

export class Checkout {
  constructor({ root, build, libraries = [] }) {
    Object.assign(this, { root, build, libraries });
    this.known = new Map();
  }

  files(part) {
    const [kind, name = ''] = [part.split(':')[0], part.slice(part.indexOf(':') + 1)];
    const notSource = (file) => {
      const within = path.relative(this.root, file).replaceAll('\\', '/');
      return NOT_SOURCE.has(within) || NOT_SOURCE.has(path.basename(file)) || /^build(-|$)/.test(within);
    };
    if (kind === 'program') return [name];
    if (kind === 'built') {
      const at = path.join(this.build, name);
      return statSync(at).isFile() ? [at] : walk(at);
    }
    if (part === 'libraries') {
      return [...this.libraries.flatMap((folder) => existsSync(folder) ? readdirSync(folder).filter((file) => /\.(dll|so(\.\d+)*)$/i.test(file)).sort()
        .map((file) => path.join(folder, file)) : []), ...walk(path.join(this.build, 'assets'))];
    }
    if (part === 'game') {
      const game = path.join(this.root, 'game');
      return existsSync(game) ? walk(realpathSync(game), (file) => path.basename(file) === 'references') : [];
    }
    if (part === 'system') return ['/etc/os-release', '/var/lib/dpkg/status'].filter((file) => existsSync(file));
    if (part === 'source') return walk(this.root, notSource);
    if (part.startsWith('source/')) {
      const at = path.join(this.root, part.slice('source/'.length));
      return existsSync(at) && statSync(at).isFile() ? [at] : walk(at, notSource);
    }
    throw new Error(`unknown part ${part}`);
  }

  // Sizes and times only say which contents have to be read again.
  stamp(part) {
    return short(this.files(part).map((file) => {
      const { size, mtimeNs } = statSync(file, { bigint: true });
      return `${file}|${size}|${mtimeNs}`;
    }).join('\n'));
  }
  contents(part) {
    return short(this.files(part).map((file) => `${path.relative(this.root, file)}|${hashFile(file)}`).join('\n'));
  }

  // The stamp is taken first: a change while the contents are read shows as one.
  part(name) {
    if (!this.known.has(name)) this.known.set(name, { stamp: this.stamp(name), hash: this.contents(name) });
    return this.known.get(name).hash;
  }

  // The checkout as the compiler was given it, which a program compares with nothing else.
  get compiledRoot() {
    const cache = path.join(this.build, 'CMakeCache.txt');
    return existsSync(cache) ? /^CMAKE_HOME_DIRECTORY:INTERNAL=(.+?)\r?$/m.exec(readFileSync(cache, 'utf8'))?.[1] : undefined;
  }

  // What a suite uses while it runs, by the names its program holds: folders of the checkout, and other built programs.
  readsOf(program) {
    if (!this.compiledRoot) return ['source'];
    const root = Buffer.from(this.compiledRoot).toString('latin1');
    const text = readFileSync(program).toString('latin1');
    const built = `/${path.relative(this.compiledRoot, this.build).replaceAll('\\', '/')}`;
    const own = path.basename(program).replace(/\.exe$/i, '');
    const reads = new Set();
    let composes = false;
    const add = (name) => {
      if (name && existsSync(path.join(this.build, name))) reads.add(`built:${name}`);
    };
    for (const [, name] of text.matchAll(/\b((?:ssf2t|trg)[\w-]+)/g)) if (name !== own && name !== GAME) { add(name); add(`${name}.exe`); }
    for (let at = text.indexOf(root); at >= 0; at = text.indexOf(root, at + root.length)) {
      const rest = /^[^\0"\r\n]*/.exec(text.slice(at + root.length, at + root.length + 400))[0];
      if (rest === '' || rest === '/') composes = true;
      else if (rest[0] !== '/' || CODE.test(rest)) continue;
      else if (rest === built || rest.startsWith(`${built}/`)) add(rest.slice(built.length + 1));
      else reads.add(`source/${rest.split('/')[1]}`);
    }
    for (const folder of composes ? this.composedBy(path.basename(program)) : []) reads.add(folder ? `source/${folder}` : 'source');
    reads.delete('source/game');
    return [...reads];
  }

  // What the test's own sources add to the checkout's folder; '' when that is not a plain name.
  composedBy(program) {
    const tests = path.join(this.root, 'tests');
    const all = existsSync(tests) ? readdirSync(tests) : [];
    let sources = [];
    for (let name = program.replace(/^ssf2t_/, '').replace(/\.exe$/i, ''); name && !sources.length; name = name.replace(/_?[^_]*$/, '')) {
      sources = all.filter((file) => file.startsWith(name.replace(/_tests$/, '')) && CODE.test(file));
    }
    if (!sources.length) return [''];
    const seen = new Set();
    const folders = new Set();
    for (const queue = [...sources]; queue.length;) {
      const file = queue.pop();
      if (seen.has(file) || !existsSync(path.join(tests, file))) continue;
      seen.add(file);
      const text = readFileSync(path.join(tests, file), 'utf8');
      for (const [, included] of text.matchAll(/#include "([^"]+)"/g)) queue.push(included);
      for (const [, name] of text.matchAll(/\bSSF2T_SOURCE_DIR\)?\s*(?:[/+]\s*)?(?:"\/?([\w.-]+))?/g)) folders.add(name ?? '');
    }
    return folders.size ? [...folders] : [''];
  }
}

export function keysOf(request, environment = process.env) {
  const checkout = new Checkout(request);
  const variables = Object.keys(environment).filter((name) => name.startsWith('SSF2T_') && !NOT_A_RESULT.test(name)).sort()
    .map((name) => `${name}=${environment[name]}`);
  const machine = short([os.platform(), os.arch(), os.release(), process.version, checkout.part('system'), ...variables].join('\n'));
  const keys = {};
  const uses = {};
  for (const { id, definition, programs = [], suite = false, reads = [] } of request.steps) {
    if (!programs.every((file) => existsSync(file))) continue;
    const parts = ['libraries', 'game', ...programs.map((file) => `program:${file}`), ...reads, ...(suite ? programs.flatMap((file) => checkout.readsOf(file)) : [])];
    uses[id] = [...new Set(parts.includes('source') ? parts.filter((part) => !part.startsWith('source/')) : parts)].sort();
    keys[id] = [`definition=${short(definition)}`, `machine=${machine}`,
      ...uses[id].map((part) => `${part.startsWith('program:') ? path.basename(part) : part}=${checkout.part(part)}`)].join(';');
  }
  const { root, build, libraries } = request;
  return { keys, state: { root, build, libraries, parts: Object.fromEntries(checkout.known), uses } };
}

export function changedSince({ parts, uses, ...where }) {
  const checkout = new Checkout(where);
  const changed = new Set(Object.keys(parts).filter((part) => {
    try {
      return checkout.stamp(part) !== parts[part].stamp && checkout.contents(part) !== parts[part].hash;
    } catch {
      return true;
    }
  }));
  return Object.keys(uses).filter((id) => uses[id].some((part) => changed.has(part)));
}

if (process.argv[1] && realpathSync(process.argv[1]) === realpathSync(fileURLToPath(import.meta.url))) {
  const [first, second] = process.argv.slice(2);
  if (!second) {
    console.error('see the top of tools/step-keys.mjs');
    process.exit(2);
  }
  if (first === '--changed') {
    for (const id of changedSince(JSON.parse(readFileSync(second, 'utf8')))) console.log(id);
  } else {
    const { keys, state } = keysOf(JSON.parse(readFileSync(first, 'utf8')));
    writeFileSync(second, JSON.stringify(state));
    for (const id of Object.keys(keys)) console.log(`${id}\t${keys[id]}`);
  }
}
