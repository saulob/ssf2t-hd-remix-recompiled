// Bug report SSF2-9VLGXF: two copies of the recompiled game in a real online match. Each is a process of its own
// (tests/fight_player.cpp); this program is their players, the local lobby and the network between them, and compares
// both fights frame by frame. Everything stays on this computer. Exits 77 without the game files.
//
// Run: node tests/fight_match.mjs --image base013|tu023 --scenario <name> --player <ssf2t_fight_player>
//      node tests/fight_match.mjs --image base013|tu023 --defect <name>[,<name>] --player <ssf2t_fight_player_defect>
// The scenarios and defects results... are for ssf2t_results_match_player, whose players go through the game's own menus.
// A match between Windows and Linux, of any scenario or defect: --host windows|linux --distro <WSL name>
//      --linux-player <its path there> --linux-node <node> --linux-source <the source tree there>
import { spawn, spawnSync } from 'node:child_process';
import { mkdtempSync, rmSync } from 'node:fs';
import { networkInterfaces, tmpdir } from 'node:os';
import { dirname, join } from 'node:path';
import { createInterface } from 'node:readline';
import { parseArgs } from 'node:util';

import { CALM, Network, Router } from './fight_network.mjs';
import { startMatchLobby } from './match_lobby.mjs';
import { Ending } from './player_ending.mjs';

const PUBLIC = ['198.51.100.10:11609', '198.51.100.20:7002'];  // the first is the PC of the report
const FRAME_MS = 6;  // of the players, who run faster than the game's own 60 frames a second
const LOBBY_REST_MS = 40_000;  // on its clock: it allows two new Online Matches in that time
const MEBIBYTE = 2 ** 20;
const UNCONFIRMED = 10;  // frames at the end of a fight that the other player's inputs may still change
const FULL_HEALTH = 144;
const RYU = 0, KEN = 4, AKUMA = 16, EVIL_RYU = 17, VIOLENT_KEN = 18;  // as the online service counts them
const ALL_SECRETS = 'akuma,evil,violent';
// The port's moves (HostMoveKind) that only one of its fighters has.
const RAGING_DEMON = 2;
const OWN_MOVES = { [EVIL_RYU]: [1, RAGING_DEMON, 3], [VIOLENT_KEN]: [4, 5, 6] };
const MOVES_SHOWN_IN = ['evil_violent', 'violent_evil', 'evil_evil', 'violent_violent', 'evil_ryu', 'akuma_evil', 'demon'];
const SCENE = { select: 0, roundStart: 1, round: 2, over: 3 };
// The games keep their files by player name under the temporary folder: each run has its own.
const RUN_DIRECTORY = mkdtempSync(join(tmpdir(), 'ssf2t_fight_'));
const TEMPORARY = { ...process.env, TMP: RUN_DIRECTORY, TEMP: RUN_DIRECTORY, TMPDIR: RUN_DIRECTORY };
process.on('exit', () => {
  try {
    rmSync(RUN_DIRECTORY, { recursive: true, force: true });
  } catch {
    // A game that is still closing keeps its files.
  }
});

const BEAT = { walk: 0, cross: 1, fireball: 2, guard: 3, answer: 4, lateGuard: 5 };

const PLANS = {
  full: { fighters: [RYU, KEN], wins: [2, 1] },
  short: { fighters: [RYU, KEN], wins: [1, 0] },
  revenge: { fighters: [KEN, RYU], wins: [0, 1] },
  natural: { fighters: [RYU, KEN], wins: null },
  evil_violent: { who: [EVIL_RYU, VIOLENT_KEN], needs: 2 },
  violent_evil: { who: [VIOLENT_KEN, EVIL_RYU], needs: 1 },
  evil_evil: { who: [EVIL_RYU, EVIL_RYU], needs: 1 },
  violent_violent: { who: [VIOLENT_KEN, VIOLENT_KEN], needs: 1 },
  evil_ryu: { who: [EVIL_RYU, RYU], needs: 1 },
  violent_ken: { who: [VIOLENT_KEN, KEN], needs: 1 },
  akuma_evil: { who: [AKUMA, EVIL_RYU], needs: 1 },
  akuma_violent: { who: [AKUMA, VIOLENT_KEN], needs: 1 },
  clock: { who: [EVIL_RYU, VIOLENT_KEN], clock: true },
  super: { who: [RYU, EVIL_RYU], needs: 1, spends: 1 },
  demon: { who: [EVIL_RYU, KEN], needs: 1, spends: 1, ends: RAGING_DEMON },
};
const planOf = (plan) => PLANS[plan.split(' ')[0]];

const CHECK = {
  friends: 'two players become friends and see each other online',
  invited: 'an invite reaches the friend and opens a match',
  path: 'a match gets a connection, or the relay where there is none',
  same: 'both players use the same kind of connection',
  right: 'a match is direct only where the two routers let it',
  linked: 'both games are connected',
  start: 'the fight starts for both players',
  inputs: "every input reaches the other game once, on its own frame",
  state: 'both games hold the same fight on every frame',
  end: 'the fight goes on to its end on both sides',
  fight: 'the fighters walk, jump over, hit, guard, answer and win rounds',
  natural: 'a fight nobody interferes with goes from full health to a knockout',
  rollback: 'frames that were guessed wrong are played again, a knockout included',
  result: 'both games and the online service have the same winner',
  fresh: 'a new fight has nothing of the last one',
  one_way: 'a match uses only the connection it chose',
  quiet: 'nothing of a match goes on after it',
  free: 'a player whose match ended is free for the next one',
  alone: "a match ends for a player whose friend is gone",
  back: 'a player whose online service went away is back by itself',
  again: 'an Online Match whose match never connected is open again',
  refused: 'an invite can be declined or cancelled, and the next one opens a match',
  steady: 'a game and the service hold no more after many matches than after the first ones',
  gone: 'no process of a closed or killed game is left',
  closes: 'a game that is closed ends by itself, at any moment of a match',
  secrets: 'only the extra fighters both players turned on are offered, to both alike',
  who: 'the extra fighters fight, and are reported, as themselves',
  moves: 'the extra fighters play their own moves in a match',
  clock: 'rounds end in a draw on time, in a double knockout and by time',
  super: 'a super ends a fight',
  stuck: 'a fight that cannot start ends the match for both, in a limited time',
  told: 'a player is told why a match was closed',
  menus: "a match goes from the lobby to the game's own Results, the lobby and a rematch, and counts once",
  recorded: 'a match counts once in the record of both games, for the winner and the fighters that played it',
};

class CheckFailed extends Error {
  constructor(check, detail) {
    super(detail);
    this.check = check;
  }
}
class Broken extends Error {}
class NoGameFiles extends Error {}

const passed = new Set();
let checks = 0;
function must(ok, check, detail) {
  if (!ok) throw new CheckFailed(check, detail);
  ++checks;
  passed.add(check);
}

const sleep = (ms) => new Promise((done) => setTimeout(done, ms));

class Player {
  constructor({ name, token, command, args, cwd }) {
    this.name = name;
    this.token = token;
    this.fights = [];
    this.reports = [];
    this.facts = {};
    this.log = [];
    this.waiting = new Set();
    this.exit = null;
    this.child = spawn(command, args, { cwd, env: TEMPORARY, stdio: ['pipe', 'pipe', 'pipe'], windowsHide: true });
    this.ending = new Ending(this.child);
    this.child.stdin.on('error', () => {});
    this.child.on('error', (error) => this.ended(`did not start: ${error.message}`));
    this.child.on('close', (code, signal) => this.ended(code ?? signal));
    createInterface({ input: this.child.stdout }).on('line', (line) => this.read(line));
    createInterface({ input: this.child.stderr }).on('line', (line) => this.note(line));
  }

  ended(code) {
    this.exit ??= { code };
    this.changed();
  }
  note(line) {
    this.log.push(line);
    if (this.log.length > 80) this.log.shift();
  }

  read(line) {
    if (!line.startsWith('@')) return this.note(line);
    const [verb, ...words] = line.slice(1).trimEnd().split(' ');
    if (!'fs'.includes(verb)) this.note(line);
    const fields = Object.fromEntries(words.filter((word) => word.includes('=')).map((word) => word.split('=')));
    this.current ??= { frames: [], inputs: [] };
    switch (verb) {
      case 'f': return void this.current.frames.push(words);
      case 's': return void this.current.inputs.push(...words.map((word) => parseInt(word, 16)));
      case 'traffic': return void (this.current.traffic = words.map(Number));
      case 'over':
        this.fights.push({ ...fields, ...this.current });
        this.current = null;
        break;
      case 'started': this.current.started = true; break;
      case 'report':
        this.reports.push(words[0]);
        this.reported = words[1];
        break;
      case 'match':
        this.facts.match = fields.generation ? fields : null;
        this.facts.way = fields.transport ?? this.facts.way;
        break;
      case 'ready': Object.assign(this.facts, fields, { ready: true }); break;
      default: this.facts[verb] = words.join(' ') || (['done', 'bye', 'accepted', 'no_game_files'].includes(verb) ? 'yes' : '');
    }
    if (verb === 'bye') this.ending.saidGoodbye();
    this.changed();
  }

  changed() {
    for (const look of [...this.waiting]) look();
  }

  say(line) {
    this.child.stdin.write(`${line}\n`);
  }

  // False when `done` stays false for `seconds`. A game that ends meanwhile is never an answer.
  until(done, seconds) {
    return new Promise((resolve, reject) => {
      const finish = (settle, value) => {
        clearTimeout(timer);
        this.waiting.delete(look);
        settle(value);
      };
      const look = () => {
        if (this.facts.no_game_files) finish(reject, new NoGameFiles());
        else if (done()) finish(resolve, true);
        else if (this.exit) finish(reject, new Broken(`${this.name}'s game ended by itself (${this.exit.code})`));
      };
      const timer = setTimeout(() => finish(resolve, false), seconds * 1000);
      this.waiting.add(look);
      look();
    });
  }

  async close(seconds = 25) {
    if (this.exit) return this.exit;
    this.say('quit');
    this.child.stdin.end();
    if (await this.ending.within(seconds) !== 'ended') {
      this.stuck = this.ending.describe();
      this.kill();
    }
    return this.exit;
  }
  kill() {
    this.child.kill('SIGKILL');
  }

  // Threads, handles and bytes of its own.
  async load() {
    this.facts.load = '';
    this.say('load');
    if (!await this.until(() => this.facts.load, 10)) throw new Broken(`${this.name}'s game does not say what it holds`);
    const [threads, handles, memory] = this.facts.load.split(' ').map(Number);
    return { threads, handles, memory };
  }
}

const both = async (players, done, seconds) =>
  (await Promise.all(players.map((player) => player.until(() => done(player), seconds)))).every(Boolean);

// ---- What two fights must have in common -------------------------------------------------------------------------

const COLUMNS = ['frame', 'input 1', 'input 2', 'pad 1', 'pad 2', 'state', 'x 1', 'x 2', 'health 1', 'health 2', 'phase', 'round',
  'wins 1', 'wins 2', 'winner', 'first winner', 'scene', 'beat', 'replays', 'y 1', 'y 2', 'picture 1', 'picture 2', 'boxes 1',
  'boxes 2', 'walk 1', 'walk 2', 'who 1', 'who 2', 'move 1', 'move 2', 'meter 1', 'meter 2', 'time over', 'random'];
const AT = Object.fromEntries(COLUMNS.map((name, index) => [name, index]));
const OF_ONE_SIDE = [AT['first winner'], AT.replays];
const number = (record, name) => Number(record[AT[name]]);
const word = (record, side) => parseInt(record[AT[`input ${side + 1}`]], 16);

function checkInputs(fights, last, where, unconfirmed = UNCONFIRMED) {
  const compared = Math.min(...fights.map((fight) => fight.frames.length)) - unconfirmed;
  for (const game of [0, 1]) {
    for (const side of [0, 1]) {
      const pressed = fights[side].inputs;
      const wrong = [];
      for (let frame = 1; frame < compared; ++frame) if (word(fights[game].frames[frame], side) !== pressed[frame - 1]) wrong.push(frame);
      const seen = (frame) => word(fights[game].frames[frame], side);
      const kind = wrong.length === 0 ? '' :
        last && seen(wrong[0]) && seen(wrong[0]) === last[side].inputs[wrong[0] - 1] ? 'comes from the last fight' :
          wrong.every((frame) => frame > 1 && seen(frame) === pressed[frame - 2]) ? 'is there twice' : 'is lost';
      must(!wrong.length, CHECK.inputs, `${where}: in game ${game + 1}, an input of player ${side + 1} ${kind} ` +
        `(${wrong.length} frames, first ${wrong[0]}: ${wrong.length && seen(wrong[0]).toString(16)} for ${pressed[wrong[0] - 1]?.toString(16)})`);
    }
  }
  // After the comparison: a fight cut short by wrong inputs is named by them.
  must(compared > 60, CHECK.start, `${where}: only ${compared + unconfirmed} frames`);
  return compared;
}

function checkStates(fights, compared, where) {
  for (let frame = 0; frame < compared; ++frame) {
    const [one, two] = fights.map((fight) => fight.frames[frame]);
    const other = one.findIndex((value, column) => value !== two[column] && !OF_ONE_SIDE.includes(column));
    must(other < 0, CHECK.state, `${where}: frame ${frame}, ${COLUMNS[other]} is ${one[other]} and ${two[other]}`);
  }
}

function checkFullFight(frames, where) {
  const beat = (index) => frames.filter((record) => number(record, 'scene') === SCENE.round && number(record, 'round') === 0 &&
    number(record, 'beat') === index);
  const range = (records, name) => {
    const values = records.map((record) => number(record, name));
    return Math.max(...values) - Math.min(...values);
  };
  const lost = (index, side) => FULL_HEALTH - Math.min(...beat(index).map((record) => number(record, `health ${side}`)));
  must(Object.values(BEAT).every((index) => beat(index).length), CHECK.fight, `${where}: a part of the first round is missing`);
  const walk = beat(BEAT.walk);
  must(range(walk, 'x 1') > 20 && range(walk, 'x 2') > 20, CHECK.fight, `${where}: they do not walk`);
  const cross = beat(BEAT.cross);
  must(number(cross[0], 'x 1') < number(cross[0], 'x 2') && cross.some((record) => number(record, 'x 1') > number(record, 'x 2')),
    CHECK.fight, `${where}: nobody jumps over the other`);
  const hit = lost(BEAT.fireball, 2), guarded = lost(BEAT.guard, 2);
  must(hit > 0 && guarded < hit, CHECK.fight, `${where}: a fireball takes ${hit}, and ${guarded} from who guards`);
  const answer = beat(BEAT.answer);
  must(lost(BEAT.answer, 1) > 0, CHECK.fight, `${where}: the second player's punch does not hit (x ${number(answer.at(-1), 'x 1')} ` +
    `and ${number(answer.at(-1), 'x 2')}, pads ${[...new Set(answer.map((record) => record[AT['pad 2']]))].join(' ')})`);
  const rounds = new Set(frames.map((record) => number(record, 'round')));
  must(rounds.size === 3, CHECK.fight, `${where}: ${rounds.size} rounds`);
}

// Only blows take health and only the fighters move, from the game's own places to the end of the round.
function checkNaturalFight(frames, where) {
  const round = frames.filter((record) => number(record, 'scene') === SCENE.round);
  const of = (name) => round.map((record) => number(record, name));
  const steps = (values) => values.slice(1).map((value, index) => value - values[index]);
  const health = [of('health 1'), of('health 2')], places = [of('x 1'), of('x 2')];
  must(health.every((values) => values[0] === FULL_HEALTH), CHECK.natural, `${where}: they start with ${health.map((values) => values[0])}`);
  must(places[1][0] - places[0][0] > 60, CHECK.natural, `${where}: they start at ${places.map((values) => values[0])}`);
  for (const side of [0, 1]) {
    const refilled = steps(health[side]).findIndex((step) => step > 0);
    must(refilled < 0, CHECK.natural, `${where}: fighter ${side + 1} gets health on frame ${refilled + 1} of the round`);
    const moved = steps(places[side]).findIndex((step) => Math.abs(step) > 100);
    must(moved < 0, CHECK.natural, `${where}: fighter ${side + 1} is moved on frame ${moved + 1} of the round`);
  }
  const blows = health.map((values) => steps(values).filter((step) => step < 0).length);
  must(Math.max(...blows) >= 3, CHECK.natural, `${where}: ${blows.join(' and ')} blows`);
  must(Math.min(...health.flat()) < 0, CHECK.natural, `${where}: nobody is knocked out`);
}

function checkExtraFighters({ who, clock, spends }, frames, where) {
  const rounds = frames.filter((record) => number(record, 'scene') === SCENE.round);
  for (const side of [1, 2]) {
    // Between rounds the fighter is cleared for a moment: who fights is read while the fight runs.
    const fighting = rounds.filter((record) => number(record, 'phase') === 10);
    const seen = [...new Set(fighting.map((record) => number(record, `who ${side}`)))];
    must(seen.join() === `${who[side - 1]}`, CHECK.who, `${where}: fighter ${side} is ${seen.join(' and ')}, wanted ${who[side - 1]}`);
  }
  // A round's first frame still holds the result of the one before it.
  const of = (round) => {
    const its = rounds.filter((record) => number(record, 'round') === round);
    return its.slice(Math.max(0, its.findIndex((record) => number(record, 'phase') === 10)));
  };
  if (clock) {
    const [even, down, last] = [0, 1, 2].map(of);
    const seenIn = (round) => ['winner', 'time over', 'health 1', 'health 2', 'phase']
      .map((name) => `${name} ${[...new Set(round.map((record) => number(record, name)))].slice(-6).join('/')}`).join(', ');
    must(even.some((record) => number(record, 'time over')) && even.some((record) => number(record, 'winner') === 255), CHECK.clock, `${where}: no draw on time`);
    must(down.some((record) => number(record, 'winner') === 255) && !down.some((record) => number(record, 'time over')), CHECK.clock, `${where}: no double knockout in ${down.length} frames (${seenIn(down)}); the round before: ${seenIn(even)}`);
    must(last.some((record) => number(record, 'time over')) && !last.some((record) => number(record, 'winner') === 255), CHECK.clock, `${where}: no win by time in ${last.length} frames (${seenIn(last)})`);
  } else if (spends) {
    const meters = rounds.map((record) => number(record, `meter ${spends}`));
    must(meters.some((meter, index) => index && meter < meters[index - 1]), CHECK.super, `${where}: the meter is never spent`);
  }
}

// Each extra fighter with moves of his own, and Akuma with the pictures of his own tables.
function checkOwnMoves(plan, { who, ends }, frames, akuma, where) {
  const fighting = frames.filter((record) => number(record, 'scene') === SCENE.round && number(record, 'phase') === 10);
  for (const side of [1, 2]) {
    const fighter = who[side - 1];
    if (fighter === AKUMA) {
      const [first, afterFirst, fourth] = (akuma ?? '').split(' ').map((address) => parseInt(address, 16));
      const pictures = fighting.map((record) => parseInt(record[AT[`picture ${side}`]], 16));
      const own = pictures.filter((at) => (at >= first && at < afterFirst) || (at >= fourth && at < fourth + 0x10000));
      must(own.length > pictures.length * 0.9, CHECK.moves, `${where}: ${own.length} of Akuma's ${pictures.length} pictures are his`);
    } else if (OWN_MOVES[fighter] && MOVES_SHOWN_IN.includes(plan.split(' ')[0])) {
      const seen = [...new Set(frames.map((record) => number(record, `move ${side}`)))].filter(Boolean);
      must(seen.some((move) => OWN_MOVES[fighter].includes(move)), CHECK.moves, `${where}: fighter ${side} plays none of his own (${seen.join()})`);
    }
  }
  if (!ends) return;
  const end = frames.findIndex((record) => number(record, 'winner') && number(record, 'scene') === SCENE.round);
  must(end > 0 && frames.slice(Math.max(0, end - 90), end + 1).some((record) => number(record, 'move 1') === ends), CHECK.super,
    `${where}: the round does not end by the super`);
}

const movesIn = (frames, side) => frames.some((record) => number(record, `move ${side}`));

const winsOf = (frames) => [1, 2].map((side) => Math.max(...frames.map((record) => number(record, `wins ${side}`))));

// ---- Two players, their lobby and their network ----------------------------------------------------------------------

class Match {
  constructor(setup) {
    this.setup = setup;
    this.players = [];
    this.last = null;  // the fight before, of the same match
  }

  async open() {
    this.lobby = await this.setup.openLobby();
    this.network = await Network.open(this.setup.sides.map((side, index) => ({ ...side.network, public: PUBLIC[index] })));
    this.players = [this.spawn(0), this.spawn(1)];
    await this.arrive(this.players);
    must(this.players[0].facts.heap === this.players[1].facts.heap && this.players[0].facts.block === this.players[1].facts.block,
      CHECK.fresh, 'the two games did not boot alike');
    const [one, two] = this.players;
    one.say(`friend ${two.facts.signed_in}`);
    must(await both(this.players, (player) => player.facts.friends === '1', 20), CHECK.friends, 'no friendship');
  }

  spawn(index) {
    const { player, network } = this.setup.sides[index];
    const name = `Player${index + 1}`;
    const token = `${index + 1}`.repeat(64);
    const args = [...player.args, this.setup.image, `--lobby=${this.lobby.url}`, `--name=${name}`, `--token=${token}`,
      ...this.network.optionsFor(index), `--port=${7001 + index}`];
    if (network.behindFirewall) args.push('--any-interface');
    if (this.setup.defect) args.push(`--defect=${this.setup.defect}`);
    if (this.secrets?.[index]) args.push(`--secrets=${this.secrets[index]}`);
    return new Player({ name, token, command: player.command, args, cwd: player.cwd });
  }

  async arrive(players) {
    if (!await both(players, (player) => player.facts.ready, 120)) throw new Broken('a game did not start');
    for (const player of players) {
      const index = this.players.indexOf(player);
      this.network.attach(index, this.setup.sides[index].network.game, Number(player.facts.port));
    }
    must(await both(players, (player) => player.facts.signed_in, 30), CHECK.friends, 'a player did not reach the online service');
  }

  // From the invite to two connected games. `expected` is "direct" or "relay".
  // `first` is what the two do between the Online Match and its invite.
  async meet(host, expected, where, first = async () => {}) {
    const guest = 1 - host;
    const [hosting, joining] = [this.players[host], this.players[guest]];
    this.last = null;
    this.where = where;
    must(await both(this.players, ({ facts }) => !facts.match && !facts.hosting && facts.in_match !== '1' && facts.friends === '1', 20),
      CHECK.free, `${where}: before the match`);
    hosting.say('host');
    must(await hosting.until(() => hosting.facts.hosting, 15), CHECK.free, `${where}: the Online Match does not open`);
    for (const player of this.players) player.facts.way = undefined;
    await first(hosting, joining);
    hosting.say(`invite ${joining.facts.id}`);
    must(await joining.until(() => joining.facts.invite === hosting.facts.hosting, 15), CHECK.invited, `${where}: no invite`);
    joining.say('accept');
    must(await both(this.players, ({ facts }) => facts.in_match === '1', 15), CHECK.invited, `${where}: no match`);
    if (expected === null) return;
    const given = await Promise.race(this.players.map((player) => player.until(() => player.facts.way, 25)));
    const state = () => this.players.map(({ facts }) => `${facts.in_match ?? '-'}/${facts.link ?? '-'}`).join(' and ');
    must(given, CHECK.path, `${where}: no connection (in a match and link: ${state()})`);
    await both(this.players, (player) => player.facts.way, 4);
    const kinds = this.players.map(({ facts }) => facts.way ?? 'none');
    must(kinds[0] === kinds[1], CHECK.same, `${where}: ${kinds.join(' and ')}`);
    must(kinds[0] === expected, CHECK.right, `${where}: ${kinds[0]}`);
    must(this.players[host].facts.match?.host === '1' && this.players[guest].facts.match?.host === '0', CHECK.right, `${where}: who hosts`);
    must(await both(this.players, ({ facts }) => facts.link === 'connected', 15), CHECK.linked, where);
    this.host = host;
    this.transport = expected;
    this.network.forget();
  }

  begin(plan) {
    for (const player of this.players) {
      player.current = null;
      player.say(`fight ${plan}`);
    }
    return both(this.players, (player) => player.current?.started || player.fights.length > player.seen || player.facts.failed, 30);
  }

  async fight(plan, where = '') {
    where = [this.where, where, plan].filter(Boolean).join(', ');
    must(await both(this.players, ({ facts }) => facts.link === 'connected', 15), CHECK.linked, where);
    const host = this.players[this.host], guest = this.players[1 - this.host];
    const [reports, others] = [host.reports.length, guest.reports.length];
    for (const player of this.players) player.seen = player.fights.length;
    const started = await this.begin(plan);
    this.menusAreFine(where);
    must(started && this.players.every((player) => player.current?.started), CHECK.start, where);
    const finished = await both(this.players, (player) => player.fights.length > player.seen, 150);
    if (!finished) throw new Broken(`${where}: a game neither goes on nor gives up`);
    // The host is the first fighter, whichever player that is.
    const fights = [this.host, 1 - this.host].map((index) => this.players[index].fights.at(-1));
    // In a fight that stopped short, an input still missing at its end never arrived.
    if (!fights.every((fight) => fight.reason === 'over')) checkInputs(fights, this.last, where, 1);
    const compared = checkInputs(fights, this.last, where);
    checkStates(fights, compared, where);
    must(fights.every((fight) => fight.reason === 'over'), CHECK.end, `${where}: ${fights.map((fight) => fight.reason).join(' and ')}`);
    const frames = fights[0].frames.slice(0, compared);
    must(number(frames.at(-1), 'scene') === SCENE.over, CHECK.end, `${where}: the compared frames end before the match`);
    if (plan === 'full') checkFullFight(frames, where);
    if (plan === 'natural') checkNaturalFight(frames, where);
    if (planOf(plan).who) {
      checkExtraFighters(planOf(plan), frames, where);
      checkOwnMoves(plan, planOf(plan), frames, host.facts.akuma, where);
    }
    await this.checkResult(plan, fights, frames, reports, where);
    must(guest.reports.length === others, CHECK.result, `${where}: the guest reports too`);
    this.checkFresh(frames, where);
    this.checkWay(fights, where);
    this.last = fights;
    console.log(`  ${where}: ${compared} frames alike, ${fights.map((fight) => this.replays(fight)).join(' and ')} played again`);
    return fights;
  }

  // After a fight the game's own menus show the result, go back to the lobby and say what they counted.
  async results(plan, fights) {
    const where = `${this.where}, ${plan}`;
    await both(this.players, ({ facts }) => facts.results || facts.failed, 60);
    this.menusAreFine(where);
    const won = winsOf(fights[0].frames.slice(0, -UNCONFIRMED));
    const said = this.players.map(({ facts }) => (facts.results ?? '').split(' ').map(Number));
    for (const [index, [winner, ...counts]] of said.entries()) {
      const who = `${where}, ${this.players[index].name}`;
      must(counts.length === 12, CHECK.menus, `${who}: no result`);
      must(winner === (won[0] > won[1] ? 0 : 1), CHECK.menus, `${who}: the winner is ${winner + 1}`);
    }
    must(said[0].join() === said[1].join(), CHECK.menus, `${where}: the two games count ${said.map((counts) => counts.join(' ')).join(' and ')}`);
  }
  menusAreFine(where) {
    for (const { name, facts } of this.players) must(!facts.failed, CHECK.menus, `${where}, ${name}: ${facts.failed}`);
  }

  replays(fight) {
    return fight.frames.reduce((sum, record) => sum + number(record, 'replays'), 0);
  }

  async checkResult(plan, fights, frames, reports, where) {
    const { fighters, wins, who, needs, clock } = planOf(plan);
    const host = this.players[this.host];
    must(who || fights.every((fight) => fight.fighters === fighters.join(',')), CHECK.result, `${where}: fighters ${fights.map((fight) => fight.fighters).join(' and ')}`);
    const won = winsOf(frames);
    const fair = wins ? won.join() === wins.join() : clock ? won[0] === won[1] + 1 :
      Math.max(...won) === (needs ?? 1) && Math.min(...won) < Math.max(...won);
    must(fair, CHECK.result, `${where}: ${won.join(':')} rounds`);
    await host.until(() => host.reports.length > reports, 5);
    const winner = won[0] > won[1] ? 'p1' : 'p2';
    must(host.reports.slice(reports).join() === winner, CHECK.result, `${where}: the service hears "${host.reports.slice(reports).join()}" for ${winner}`);
    must(!who || host.reported === who.join(), CHECK.who, `${where}: the service hears ${host.reported} for ${who?.join()}`);
  }

  // What both games keep of the match, after the frames that were guessed wrong and taken back.
  checkRecord(plan, fights) {
    const { who } = planOf(plan);
    const won = winsOf(fights[0].frames.slice(0, -UNCONFIRMED));
    const winner = won[0] > won[1] ? 0 : 1;
    for (const player of this.players) {
      const [side, won1, lost1, extra1, won2, lost2, extra2] = (player.facts.record ?? '').split(' ').map(Number);
      const where = `${this.where}, ${plan}, ${player.name}`;
      must(won1 + lost1 === 1 && won2 + lost2 === 1, CHECK.recorded, `${where}: ${won1 + lost1} and ${won2 + lost2} matches`);
      must(side === winner && won1 === 1 - winner && won2 === winner, CHECK.recorded, `${where}: the winner is ${side + 1}, not ${winner + 1}`);
      const extras = [0, 1].map((index) => ([EVIL_RYU, VIOLENT_KEN].includes(who?.[index]) ? 1 : 0));
      must(extra1 === extras[0] && extra2 === extras[1], CHECK.recorded, `${where}: ${extra1} and ${extra2} matches of extra fighters`);
    }
  }

  checkFresh(frames, where) {
    const first = frames.find((record) => number(record, 'scene') === SCENE.round);
    must(number(frames[0], 'scene') === SCENE.select && winsOf([frames[0], first]).join() === '0,0' &&
      number(first, 'round') === 0, CHECK.fresh, where);
  }

  checkWay(fights, where) {
    for (const { traffic: [sent, received, relayed, relays, rejected] } of fights) {
      const text = `${where}: ${sent}/${received} direct, ${relayed}/${relays} relayed, ${rejected} refused`;
      must(this.transport === 'relay' ? relayed > 0 && relays > 0 : sent > 0 && received > 0 && relayed + relays === 0, CHECK.one_way, text);
    }
    must(this.transport !== 'relay' || this.network.gameDatagrams === 0, CHECK.one_way,
      `${where}: ${this.network.gameDatagrams} direct datagrams in a relayed match`);
  }

  // `leaving` are the players who say so. The match must be over for both, and stay over.
  async leave(leaving, where = this.where) {
    for (const index of leaving) this.players[index].say('leave');
    const gone = ({ facts }) => !facts.match && facts.in_match !== '1' && (facts.link ?? 'none') === 'none';
    must(await both(this.players, gone, 12), CHECK.quiet, `${where}: the match does not end for both`);
    await this.staysQuiet(where);
  }
  async staysQuiet(where) {
    await sleep(300);
    this.network.forget();
    await sleep(1000);
    must(this.network.gameDatagrams === 0, CHECK.quiet, `${where}: ${this.network.gameDatagrams} datagrams after the match`);
  }

  async once(host, routers, expected, plans, where) {
    this.network.routers(...routers);
    await this.meet(host, expected, where);
    for (const plan of plans) await this.fight(plan);
    await this.leave([host]);
  }

  // Between two matches of a run with many.
  async rest() {
    await this.lobby.advance(LOBBY_REST_MS);
  }

  // A match and what belongs to it end a moment after its players leave.
  async serviceHoldsNothing(where) {
    let kept = NaN;
    for (let turn = 0; turn < 20 && kept !== 0; ++turn) {
      if (turn) await sleep(250);
      kept = await this.lobby.kept();
    }
    must(kept === 0, CHECK.steady, `${where}: the service still holds ${kept} rows of rooms, invites and matches`);
  }

  // Its process, and on Linux whatever that started there.
  async isGone(index, where) {
    const player = this.players[index];
    let left = 1;
    for (let turn = 0; turn < 60 && left; ++turn) {
      if (turn) await sleep(250);
      left = (player.exit ? 0 : 1) + this.setup.sides[index].player.processes(player.token, this.lobby.url);
    }
    must(left === 0, CHECK.gone, `${where}: ${left} processes of ${player.name}'s game`);
  }

  async close() {
    for (const player of this.players) {
      const code = (await player.close())?.code;
      must(!player.stuck && code === 0 && player.facts.bye, CHECK.closes, `${player.name}: ${player.stuck ?? code}`);
    }
  }

  async end() {
    await Promise.all(this.players.map(async (player) => { if (!player.exit) await player.close(4); }));
    this.network?.close();
    await this.lobby?.close();
  }

  // Both games again, with what `secrets` turns on.
  async restart() {
    await this.close();
    this.players = [this.spawn(0), this.spawn(1)];
    await this.arrive(this.players);
    must(await both(this.players, (player) => player.facts.friends === '1', 20), CHECK.friends, 'after a restart');
  }

  async comesBack(index) {
    this.players[index] = this.spawn(index);
    await this.arrive([this.players[index]]);
    await this.rest();
  }

  explain() {
    for (const player of this.players) {
      console.log(`---- ${player.name}${player.exit ? `, ended with ${player.exit.code}` : ''}`);
      for (const line of player.log) console.log(`    ${line}`);
    }
  }
}

// ---- The scenarios -----------------------------------------------------------------------------------------------------

const HOUSES = [Router.cone, Router.cone];

const SCENARIOS = {
  // A whole match, its rematch with the fighters changed, back to the lobby, and another match with the other host.
  async direct(match) {
    match.network.repeatsLastFight = true;
    match.network.routers(...HOUSES);
    await match.meet(0, 'direct', 'two houses');
    await match.fight('full');
    await match.fight('revenge', 'rematch');
    must(match.network.oldInputs > 0, CHECK.fresh, 'no input of the last fight was repeated');
    await match.fight('short', 'another rematch');
    await match.leave([0]);
    await match.once(1, HOUSES, 'direct', ['revenge', 'short'], 'the other player hosts');
  },

  async delays(match) {
    for (const frames of [1, 4, 8]) {
      match.network.condition = { ...CALM, delay: frames * FRAME_MS };
      match.network.routers(...HOUSES);
      await match.meet(frames === 4 ? 1 : 0, 'direct', `${frames} frames away`);
      const fights = await match.fight('short');
      // At 4 frames the game that runs behind may get every input in time; at 8 neither does.
      const guessed = fights.filter((fight) => match.replays(fight) > 0).length;
      if (frames >= 4) must(guessed >= (frames === 8 ? 2 : 1), CHECK.rollback, `${frames} frames away: nothing is played again`);
      if (frames === 8) {
        must(fights.some((fight) => fight.frames.some((record) => number(record, 'first winner') && !number(record, 'winner'))), CHECK.rollback,
          'no knockout was guessed and taken back');
        await match.fight('revenge', 'rematch');
      }
      await match.leave([0, 1]);
    }
  },

  async rough(match) {
    match.network.condition = { delay: 12, jitter: 24, loss: 0.05, repeats: 0.03 };
    match.network.routers(...HOUSES);
    await match.meet(0, 'direct', 'a bad connection');
    await match.fight('full');
    must(match.network.lost > 10, CHECK.rollback, 'nothing was lost on the way');

    match.where = 'a connection that stops for a second';
    const fight = match.fight('short');
    fight.catch(() => {});  // it is awaited below
    await match.players[0].until(() => match.players[0].current?.started, 30);
    await sleep(700);
    match.network.cut = true;
    await sleep(1000);
    match.network.cut = false;
    await fight;

    match.where = 'a connection that never returns';
    for (const player of match.players) player.seen = player.fights.length;
    must(await match.begin('full'), CHECK.start, match.where);
    await sleep(1000);
    match.network.cut = true;
    must(await both(match.players, (player) => player.fights.length > player.seen, 20), CHECK.alone, match.where);
    must(match.players.every((player) => player.fights.at(-1).reason === 'match_ended'), CHECK.alone, match.where);
    match.network.cut = false;
    match.network.condition = CALM;
    await match.leave([]);
    await match.once(1, HOUSES, 'direct', ['short'], 'after it');
  },

  async transports(match) {
    const { open, cone, carrier, filtered, blocked } = Router;
    // Connection test approved, a UPnP mapping, local port 7001, and a WAN address that is not the one STUN sees.
    await match.once(0, [carrier, cone], 'relay', ['short', 'revenge'], 'the PC of the report hosts');
    await match.once(1, [carrier, cone], 'relay', ['short'], 'the PC of the report joins');
    await match.once(0, [carrier, open], 'direct', ['short'], 'the PC of the report and a friend anyone can reach');
    await match.once(1, [carrier, carrier], 'relay', ['short'], "both behind a carrier's NAT");
    await match.once(0, [filtered, cone], 'relay', ['short'], 'a direct way that never answers');
    await match.once(1, [blocked, blocked], 'relay', ['full'], 'no UDP at all');
    await match.once(0, HOUSES, 'direct', ['short'], 'a direct match after the relayed ones');
  },

  async stability(match) {
    const { network, players, lobby } = match;
    for (let turn = 0; turn < 4; ++turn) {
      network.routers(...HOUSES);
      await match.meet(turn % 2, 'direct', `match ${turn + 1}`);
      await match.fight(turn % 2 ? 'revenge' : 'short');
      await match.leave(turn === 1 ? [0, 1] : [turn % 2]);
    }

    network.routers(Router.blocked, Router.blocked);
    await match.meet(0, 'relay', 'the online service stops');
    for (const player of players) player.seen = player.fights.length;
    must(await match.begin('full'), CHECK.start, match.where);
    await sleep(500);
    await lobby.stop();
    must(await both(players, (player) => player.fights.length > player.seen, 20), CHECK.alone, match.where);
    await lobby.start();
    must(await both(players, ({ facts }) => facts.signed_in && facts.friends === '1', 60), CHECK.back, match.where);
    await match.once(1, HOUSES, 'direct', ['short'], 'after the online service returned');

    network.routers(...HOUSES);
    await match.meet(0, 'direct', "the friend's game is killed");
    for (const player of players) player.seen = player.fights.length;
    must(await match.begin('full'), CHECK.start, match.where);
    await sleep(500);
    players[1].kill();
    must(await players[0].until(() => players[0].fights.length > players[0].seen && !players[0].facts.match, 20), CHECK.alone, match.where);
    await match.staysQuiet(match.where);
    players[1] = match.spawn(1);
    await match.arrive([players[1]]);
    await match.once(1, HOUSES, 'direct', ['short'], 'after the friend came back');

    // Closed while the two games look for a way to each other, then in the middle of a fight.
    await match.meet(0, null, 'a game is closed before the match has a connection');
    must((await players[1].close())?.code === 0 && players[1].facts.bye, CHECK.closes, match.where);
    must(await players[0].until(() => players[0].facts.in_match !== '1' && players[0].facts.hosting, 25), CHECK.again, match.where);
    players[0].say('cancel');
    players[1] = match.spawn(1);
    await match.arrive([players[1]]);
    network.routers(...HOUSES);
    await match.meet(1, 'direct', 'both games are closed in a fight');
    for (const player of players) player.seen = player.fights.length;
    must(await match.begin('full'), CHECK.start, match.where);
    await sleep(500);
    const ends = await Promise.all(players.map((player) => player.close()));
    must(ends.every((end, index) => end?.code === 0 && players[index].facts.bye), CHECK.closes, match.where);
  },

  // One fight that nobody interferes with, and the same with the inputs late.
  async natural(match) {
    await match.once(0, HOUSES, 'direct', ['natural'], 'a fight from its start to a knockout');
    match.network.condition = { delay: 4 * FRAME_MS, jitter: FRAME_MS, loss: 0.02, repeats: 0.02 };
    await match.once(1, HOUSES, 'direct', ['natural'], '4 frames away');
  },

  // An evening of two friends: rematches, the other one hosts, an invite declined, one cancelled, a match that never
  // connects, and a game that dies in a fight.
  async evening(match) {
    const { network, players } = match;
    network.routers(...HOUSES);
    await match.meet(0, 'direct', 'the first match');
    for (const plan of ['natural', 'revenge', 'short']) await match.fight(plan);
    await match.leave([0]);
    await match.rest();

    await match.meet(1, 'direct', 'an invite declined, then accepted', async (hosting, joining) => {
      await declines(hosting, joining, match.players);
    });
    await match.fight('short');
    await match.leave([1]);
    await match.rest();

    players[0].say('host');
    must(await players[0].until(() => players[0].facts.hosting, 15), CHECK.free, 'an Online Match to cancel');
    players[0].say(`invite ${players[1].facts.id}`);
    must(await players[1].until(() => players[1].facts.invite === players[0].facts.hosting, 15), CHECK.invited, 'an invite to cancel');
    players[0].say('cancel');
    must(await players[1].until(() => !players[1].facts.invite, 15), CHECK.refused, 'a cancelled invite stays');
    await match.once(0, HOUSES, 'direct', ['revenge'], 'after the cancelled one');
    await match.rest();

    await match.meet(0, null, 'the friend dies before the match has a connection');
    players[1].kill();
    must(await players[0].until(() => players[0].facts.in_match !== '1', 60), CHECK.free, match.where);
    await match.isGone(1, match.where);
    players[0].say('cancel');
    await match.comesBack(1);

    network.routers(Router.carrier, Router.carrier);
    await match.meet(1, 'relay', 'a game dies in a fight on the relay');
    for (const player of players) player.seen = player.fights.length;
    must(await match.begin('full'), CHECK.start, match.where);
    await sleep(500);
    players[0].kill();
    must(await players[1].until(() => players[1].fights.length > players[1].seen && !players[1].facts.match, 60), CHECK.alone, match.where);
    await match.isGone(0, match.where);
    await match.staysQuiet(match.where);
    await match.comesBack(0);
    await match.once(0, HOUSES, 'direct', ['short'], 'the last match');
    await match.serviceHoldsNothing('after the last match');
    await match.close();
    for (const index of [0, 1]) await match.isGone(index, 'at the end');
  },

  resources: (match) => holdsNoMore(match, 3, 8),

  // A frame one game cannot save ends the match for both at once, not when the other game gives up on it.
  async fault(match) {
    match.network.routers(...HOUSES);
    await match.meet(0, 'direct', 'a game that cannot save a frame');
    for (const player of match.players) player.seen = player.fights.length;
    must(await match.begin('full'), CHECK.start, match.where);
    await sleep(500);
    match.players[1].say('spoil');
    must(await both(match.players, (player) => player.fights.length > player.seen, 3), CHECK.alone, match.where);
    must(match.players.every((player) => player.fights.at(-1).reason === 'match_ended'), CHECK.alone, match.where);
    await match.leave([]);
    await match.rest();
    await match.once(1, HOUSES, 'direct', ['short'], 'the match after it');
  },

  // The extra fighters against each other, themselves, Akuma and the guest's own, in both styles, after different
  // histories, with late inputs, through the relay, and with either player as the host.
  async secrets(match) {
    match.secrets = [ALL_SECRETS, ALL_SECRETS];
    await match.restart();
    const [one, two] = match.players;
    one.say('alone arcade');
    must(await one.until(() => one.facts.alone, 60), CHECK.fight, 'a fight alone before the match');
    match.network.condition = { delay: 4 * FRAME_MS, jitter: FRAME_MS, loss: 0.02, repeats: 0.02 };
    match.network.routers(...HOUSES);
    await match.meet(0, 'direct', 'one of them played the Arcade first');
    const [fight] = await match.fight('evil_violent');
    must(movesIn(fight.frames, 1) && movesIn(fight.frames, 2), CHECK.moves, match.where);
    must(match.replays(fight) + match.replays(match.last[1]) > 0, CHECK.rollback, match.where);
    must(match.players.every(({ facts }) => facts.secrets === '7'), CHECK.secrets, match.where);
    await match.fight('akuma_evil', 'rematch');
    await match.fight('evil_ryu classic', 'another rematch');
    await match.leave([0]);
    await match.rest();
    two.say('alone training');
    must(await two.until(() => two.facts.alone, 60), CHECK.fight, 'a fight alone between two matches');
    match.network.condition = CALM;
    await match.once(1, [Router.carrier, Router.cone], 'relay', ['violent_evil classic', 'akuma_violent'], 'the other one trained, on the relay');
    await match.rest();
    await match.once(0, HOUSES, 'direct', ['evil_evil', 'violent_violent', 'violent_ken classic', 'short'], 'mirrors, then no extra fighter');
  },

  // Rounds without a winner, by time and by a super, and nothing of them in the next fight.
  async endings(match) {
    match.secrets = [ALL_SECRETS, ALL_SECRETS];
    await match.restart();
    match.network.condition = { ...CALM, delay: 4 * FRAME_MS };
    await match.once(0, HOUSES, 'direct', ['clock', 'super', 'clock classic', 'short'], 'time, double knockout and super');
  },

  // What only one of the two turned on, or has the files of, is not in the match.
  async one_sided(match) {
    for (const [index, [first, second, offered]] of [[ALL_SECRETS, 'evil', '2'], ['akuma', 'evil,violent', '0'], [ALL_SECRETS, '', '0']].entries()) {
      match.secrets = [first, second];
      await match.restart();
      match.network.routers(...HOUSES);
      await match.meet(index % 2, 'direct', `"${first}" and "${second}"`);
      await match.fight(offered === '2' ? 'evil_ryu' : 'short');
      const seen = match.players.map(({ facts }) => facts.secrets);
      must(seen.every((secrets) => secrets === offered), CHECK.secrets, `${match.where}: ${seen.join(' and ')}, wanted ${offered}`);
      await match.leave([0]);
      await match.rest();
    }
  },

  // The two games cannot agree on the first frame, whichever of them is the odd one.
  async refused(match) {
    for (const odd of [0, 1]) {
      match.network.routers(...HOUSES);
      await match.meet(0, 'direct', `player ${odd + 1} starts differently`);
      for (const player of match.players) {
        player.seen = player.fights.length;
        player.facts.notice = '';
      }
      match.players[odd].say('differ');
      for (const player of match.players) player.say('fight short');
      must(await both(match.players, (player) => player.fights.length > player.seen, 12), CHECK.stuck, match.where);
      const reasons = match.players.map((player) => player.fights.at(-1).reason);
      must(reasons.every((reason) => reason === 'match_ended'), CHECK.stuck, `${match.where}: ${reasons.join(' and ')}`);
      must(await match.players[0].until(() => match.players.some(({ facts }) => /could not start/.test(facts.notice ?? '')), 3), CHECK.told, match.where);
      must(match.players.every(({ facts }) => facts.signed_in && facts.friends === '1'), CHECK.back, match.where);
      await match.leave([]);
      await match.rest();
    }
    await match.once(1, HOUSES, 'direct', ['short'], 'the match after it');
  },

  async secrets_cross(match) {
    match.secrets = [ALL_SECRETS, ALL_SECRETS];
    await match.restart();
    match.players[0].say('alone training');
    must(await match.players[0].until(() => match.players[0].facts.alone, 60), CHECK.fight, 'a fight alone before the match');
    match.network.condition = { delay: 4 * FRAME_MS, jitter: FRAME_MS, loss: 0.02, repeats: 0.02 };
    await match.once(0, HOUSES, 'direct', ['evil_violent', 'akuma_evil classic', 'clock'], 'Windows and Linux');
    await match.once(1, [Router.carrier, Router.cone], 'relay', ['violent_evil'], 'Windows and Linux through the relay');
  },

  async cross(match) {
    await match.once(0, HOUSES, 'direct', ['full', 'revenge'], 'Windows and Linux');
    match.network.condition = { delay: 4 * FRAME_MS, jitter: FRAME_MS, loss: 0.02, repeats: 0.02 };
    await match.once(1, HOUSES, 'direct', ['short'], 'Windows and Linux, 4 frames away');
    await match.once(0, [Router.carrier, Router.cone], 'relay', ['short', 'revenge'], 'Windows and Linux through the relay');
  },
};

async function declines(hosting, joining, players) {
  hosting.say(`invite ${joining.facts.id}`);
  must(await joining.until(() => joining.facts.invite === hosting.facts.hosting, 15), CHECK.invited, 'an invite to decline');
  joining.say('decline');
  must(await joining.until(() => !joining.facts.invite, 15), CHECK.refused, 'a declined invite stays');
  must(players.every(({ facts }) => facts.in_match !== '1'), CHECK.refused, 'a declined invite opens a match');
}

// The first matches fill caches and thread pools. A leak grows with every batch of matches; what the system's own network
// library opens late does not, so only growth in two batches in a row fails.
async function holdsNoMore(match, warm, cycles) {
  const plansOf = (turn) => (turn % 2 ? ['revenge', 'short'] : ['short']);
  let played = 0;
  const turn = async () => {
    const index = played++;
    await match.once(index % 2, HOUSES, 'direct', plansOf(index), `match ${index + 1}`);
    await match.rest();
    return plansOf(index).length;
  };
  const grows = async () => {
    const before = await Promise.all(match.players.map((player) => player.load()));
    let fights = 0;
    for (let index = 0; index < cycles; ++index) fights += await turn();
    const most = { threads: 2, handles: cycles - 1, memory: fights * MEBIBYTE };
    let over = '';
    for (const [index, player] of match.players.entries()) {
      let grown = [];
      for (let tries = 0; tries < 8; ++tries) {
        if (tries) await sleep(1000);
        const now = await player.load();
        grown = Object.keys(most).map((what) => ({ what, by: now[what] - before[index][what] }));
        if (grown.every(({ what, by }) => by <= most[what])) break;
      }
      const text = grown.map(({ what, by }) => `${what} ${by > 0 ? '+' : ''}${what === 'memory' ? `${(by / MEBIBYTE).toFixed(1)} MB` : by}`).join(', ');
      console.log(`  ${player.name} after ${cycles} more matches: ${text}`);
      if (grown.some(({ what, by }) => by > most[what])) over ||= `${player.name} after ${cycles} more matches: ${text}`;
    }
    return over;
  };
  while (played < warm) await turn();
  const over = await grows() && await grows();
  must(!over, CHECK.steady, over);
  await match.serviceHoldsNothing(`after ${played} matches`);
}

const one = (plans, routers = HOUSES, expected = 'direct') => async (match) => {
  match.network.repeatsLastFight = true;
  await match.once(0, routers, expected, plans, 'counterproof');
};
const noUdp = one(['short'], [Router.blocked, Router.blocked], 'relay');

const extra = (...plans) => async (match) => {
  match.secrets = [ALL_SECRETS, ALL_SECRETS];
  await match.restart();
  match.network.condition = { ...CALM, delay: 4 * FRAME_MS };
  await match.once(0, HOUSES, 'direct', plans, 'counterproof');
};

// What each defect of the ssf2t_fight_player_defect breaks: exactly one check, and what it says about it.
const fourFramesAway = async (match) => {
  match.network.condition = { ...CALM, delay: 4 * FRAME_MS };
  await match.once(0, HOUSES, 'direct', ['short'], 'counterproof');
};

// Matches that end while the other player's inputs are eight frames away, and what both games record of them.
const recorded = (...plans) => async (match) => {
  match.secrets = [ALL_SECRETS, ALL_SECRETS];
  await match.restart();
  match.network.condition = { ...CALM, delay: 8 * FRAME_MS };
  match.network.routers(...HOUSES);
  await match.meet(0, 'direct', 'results guessed eight frames ahead');
  let takenBack = false;
  for (const plan of plans) {
    for (const player of match.players) player.facts.record = '';
    const fights = await match.fight(`${plan} record`);
    match.checkRecord(plan, fights);
    takenBack ||= fights.some((fight) => fight.frames.some((record) => number(record, 'first winner') && !number(record, 'winner')));
  }
  must(takenBack, CHECK.rollback, 'no result was guessed and taken back');
  await match.leave([0]);
};
SCENARIOS.record = recorded('short', 'super', 'demon', 'violent_ken', 'akuma_evil', 'short');

// Knockouts a player saw on guessed inputs, in the middle of a round that went on without them.
function knockoutsTakenBack({ frames }) {
  const inRound = (record) => number(record, 'scene') === SCENE.round;
  const end = frames.findIndex((record) => inRound(record) && number(record, 'winner'));
  const guessed = frames.slice(0, Math.max(0, end)).map((record) => inRound(record) && number(record, 'phase') === 10 &&
    number(record, 'first winner') > 0 && number(record, 'replays') > 0);
  return guessed.filter((now, index) => now && !guessed[index - 1]).length;
}

// Whole visits to a lobby in the game's own menus, eight frames apart: [who hosts, the matches of that lobby].
const throughTheMenus = (...lobbies) => Object.assign(async (match) => {
  match.network.condition = { ...CALM, delay: 8 * FRAME_MS };
  match.network.routers(...HOUSES);
  let takenBack = 0;
  for (const [host, ...plans] of lobbies) {
    await match.meet(host, 'direct', `player ${host + 1} hosts`);
    for (const plan of plans) {
      for (const { facts } of match.players) facts.results = '';
      const fights = await match.fight(plan);
      await match.results(plan, fights);
      if (plan !== 'short') continue;
      // His opponent's late guard waits for the host's guesses, so the host always sees one.
      const seen = knockoutsTakenBack(fights[0]);
      must(seen > 0, CHECK.rollback, `${match.where}, ${plan}: no result was guessed and taken back`);
      console.log(`  ${match.where}, ${plan}: ${seen} knockouts guessed by the host and taken back, one result counted`);
      takenBack += seen;
    }
    for (const { facts } of match.players) facts.home = '';
    await match.leave([host]);
    const home = await both(match.players, ({ facts }) => facts.home || facts.failed, 30);
    match.menusAreFine(match.where);
    must(home, CHECK.menus, `${match.where}: a player does not get back to the main menu`);
    await match.rest();
  }
  must(takenBack > 0, CHECK.rollback, 'no result was guessed and taken back');
  await match.serviceHoldsNothing('after the lobbies');
}, { secrets: [ALL_SECRETS, ALL_SECRETS] });
SCENARIOS.results = throughTheMenus([0, 'short', 'violent_evil', 'demon classic'], [1, 'akuma_evil', 'revenge classic', 'super']);
SCENARIOS.results_cross = throughTheMenus([0, 'evil_violent', 'short', 'super classic'], [1, 'akuma_violent', 'short', 'violent_evil', 'revenge']);
const RESULTS_COUNTERPROOF = throughTheMenus([0, 'violent_evil', 'short']);

const DEFECTS = {
  one_never_starts: { walk: one(['short']), check: CHECK.start },
  // The game left without the relay may fail before the other one names its connection.
  transport_differs: { walk: noUdp, check: [CHECK.same, CHECK.path], says: /relay and none|none and relay|no connection/ },
  relay_ignored: { walk: noUdp, check: CHECK.path },
  input_lost: { walk: one(['full']), check: CHECK.inputs, says: /is lost/ },
  input_applied_twice: { walk: one(['full']), check: CHECK.inputs, says: /is there twice/ },
  wrong_state_restored: { walk: fourFramesAway, check: CHECK.state },
  last_fight_kept: { walk: one(['short', 'short']), check: CHECK.state, says: /frame 0,/ },
  // What the last fight left may stop the rematch before its first frame.
  last_fight_played_again: { walk: one(['short', 'revenge']), check: [CHECK.inputs, CHECK.start], says: /comes from the last fight|revenge($|:)/ },
  original_moves: { walk: extra('evil_violent'), check: CHECK.moves, says: /none of his own/ },
  original_moves_violent: { walk: extra('violent_evil'), defect: 'original_moves', check: CHECK.moves, says: /fighter 1 plays none of his own/ },
  results_guess_counted: { walk: RESULTS_COUNTERPROOF, defect: 'predicted_result_kept', check: CHECK.menus, says: /counts once for each player/ },
  results_for_the_loser: { walk: RESULTS_COUNTERPROOF, defect: 'result_for_the_loser', check: CHECK.menus, says: /go to the right players/ },
  results_lobby_blocked: { walk: RESULTS_COUNTERPROOF, defect: 'lobby_blocked', check: CHECK.menus, says: /lead back to the lobby/ },
  results_rematch_keeps_winner: { walk: RESULTS_COUNTERPROOF, defect: 'rematch_keeps_winner', check: CHECK.menus, says: /without the winner of the one before/ },
  results_session_outlives_match: { walk: RESULTS_COUNTERPROOF, defect: 'session_outlives_match', check: CHECK.quiet },
  report_differs: { walk: one(['short']), check: CHECK.result, says: /"p2" for p1/ },
  time_over_reported_wrong: { walk: extra('clock'), check: CHECK.result, says: /for p[12]/ },
  result_reported_twice: { walk: one(['short']), check: CHECK.result, says: /p1,p1/ },
  fault_keeps_match: { walk: SCENARIOS.fault, check: CHECK.alone },
  refusal_holds: { walk: SCENARIOS.refused, check: CHECK.stuck },
  different_start_accepted: { walk: SCENARIOS.refused, check: [CHECK.stuck, CHECK.told] },
  tables_differ: { walk: extra('evil_violent'), check: CHECK.state },
  identity_lost: { walk: extra('evil_ryu'), check: CHECK.who },
  session_outlives_match: { walk: one(['short']), check: CHECK.quiet },
  predicted_result_kept: { walk: recorded('short'), check: CHECK.recorded, says: /2 and 2 matches/ },
  natural_fight_helped: { walk: one(['natural']), check: CHECK.natural, says: /gets health/ },
  rollback_buffers_pile_up: { walk: (match) => holdsNoMore(match, 2, 4), check: CHECK.steady, says: /memory \+/ },
  // Only between Windows and Linux: what one of the two does differently.
  platform_sends_inputs_swapped: { walk: one(['short']), check: CHECK.inputs },
  platform_rolls_back_differently: { walk: fourFramesAway, check: CHECK.state },
};

// ---- Where the games run ---------------------------------------------------------------------------------------------

const local = (player) => ({
  player: { command: player, args: [], cwd: dirname(player), processes: () => 0 },
  network: { address: '127.0.0.1', game: '127.0.0.1' },
});

async function localLobby() {
  const lobby = await startMatchLobby();
  return { ...lobby, url: `ws://127.0.0.1:${lobby.port}/` };
}

// The control of a lobby in another process: one command at a time.
// WSL takes a moment to forward a port its distribution has just opened.
async function openSocket(url, attempts = 60) {
  for (let attempt = 1; ; ++attempt) {
    const socket = new WebSocket(url);
    const open = await new Promise((resolve) => {
      socket.onopen = () => resolve(true);
      socket.onerror = () => resolve(false);
    });
    if (open) return socket;
    if (attempt >= attempts) throw new Broken(`the lobby's control does not answer at ${url}`);
    await sleep(250);
  }
}

async function lobbyControl(url) {
  const socket = await openSocket(url);
  const waiting = [];
  socket.onmessage = ({ data }) => waiting.shift()?.resolve(JSON.parse(data));
  socket.onclose = () => { for (const { reject } of waiting.splice(0)) reject(new Broken("the lobby's control went away")); };
  const ask = async (command) => {
    const answer = new Promise((resolve, reject) => waiting.push({ resolve, reject }));
    socket.send(JSON.stringify(command));
    const said = await answer;
    if (said.error) throw new Broken(`the lobby refuses ${command.do}: ${said.error}`);
    return said;
  };
  return { ask, close: () => socket.close() };
}

// A distribution of WSL2 has a network of its own. Its lobby is reached from Windows on 127.0.0.1; datagrams go through
// the virtual network card that Windows has on the same network.
function linuxSide(options) {
  const inLinux = (...command) => ['-d', options.distro, '--cd', '/', '--exec', ...command];
  const said = spawnSync('wsl.exe', inLinux('hostname', '-I'), { encoding: 'utf8', windowsHide: true });
  const game = said.stdout?.trim().split(/\s+/)[0] ?? '';
  const asNumber = (ip) => ip.split('.').reduce((all, part) => (all * 256 + Number(part)) >>> 0, 0);
  const card = Object.values(networkInterfaces()).flat().find(({ family, address, netmask }) => family === 'IPv4' && game &&
    ((asNumber(address) ^ asNumber(game)) & asNumber(netmask)) === 0);
  if (!card) throw new Broken(`no network card of Windows reaches ${options.distro} (${game || said.stderr || 'no address'})`);
  // Another run may have the same player beside this one: the lobby tells them apart.
  const processes = (token, lobby) => {
    const found = spawnSync('wsl.exe', inLinux('pgrep', '-c', '-f', `^${options['linux-player']} .*--lobby=${lobby} .*--token=${token}`), { encoding: 'utf8', windowsHide: true });
    if (found.status !== 0 && found.status !== 1) throw new Broken(`pgrep in ${options.distro} ended with ${found.status}`);
    return Number(found.stdout.trim());
  };
  const made = spawnSync('wsl.exe', inLinux('mktemp', '-d', '/tmp/ssf2t_fight_XXXXXXXX'), { encoding: 'utf8', windowsHide: true });
  const folder = made.stdout?.trim() ?? '';
  if (!/^\/tmp\/ssf2t_fight_\w{8}$/.test(folder)) throw new Broken(`no folder for the game in ${options.distro} (${made.stderr || folder})`);
  process.on('exit', () => spawnSync('wsl.exe', inLinux('rm', '-rf', '--', folder), { windowsHide: true, timeout: 10000 }));
  return {
    side: { player: { command: 'wsl.exe', args: inLinux('env', `TMPDIR=${folder}`, options['linux-player']), processes }, network: { address: card.address, game, behindFirewall: true } },
    async openLobby() {
      const child = spawn('wsl.exe', inLinux(options['linux-node'], `${options['linux-source']}/tests/match_lobby.mjs`, '--port', '0', '--control', '0',
        '--until-stdin-ends'), { stdio: ['pipe', 'pipe', 'inherit'], windowsHide: true });
      const [url, control] = await new Promise((resolve, reject) => {
        createInterface({ input: child.stdout }).on('line', (line) => {
          const found = /players (ws:\S+) control (ws:\S+)/.exec(line);
          if (found) resolve(found.slice(1));
        });
        child.once('error', reject);
        child.once('close', (code) => reject(new Broken(`the lobby in ${options.distro} ended with ${code}`)));
      });
      const { ask, close } = await lobbyControl(control);
      return {
        url,
        advance: (ms) => ask({ do: 'advance', ms }),
        kept: async () => (await ask({ do: 'kept' })).kept,
        close: () => new Promise((done) => {
          close();
          child.once('close', done);
          child.stdin.end();
        }),
      };
    },
  };
}

// ---- The run ----------------------------------------------------------------------------------------------------------

async function play(setup, walk, closes = true) {
  const match = new Match(setup);
  match.secrets = walk.secrets;
  try {
    await match.open();
    await walk(match);
    if (closes && match.players.every((player) => !player.exit)) await match.close();
  } catch (error) {
    if (!(error instanceof NoGameFiles) && !(setup.defect && error instanceof CheckFailed)) match.explain();
    throw error;
  } finally {
    await match.end();
  }
}

// Defects of the same walk share the run without one.
async function prove(names, setup) {
  let healthy = null, all = true;
  for (const name of names) {
    if (healthy !== DEFECTS[name].walk) await play(setup, healthy = DEFECTS[name].walk);
    all = await isCaught(name, setup) && all;
  }
  return all;
}

async function isCaught(name, setup) {
  const { walk, defect = name, check, says } = DEFECTS[name];
  console.log(`with the defect ${name}, whose failure is expected`);
  try {
    await play({ ...setup, defect }, walk, false);
  } catch (error) {
    if (!(error instanceof CheckFailed)) throw error;
    console.log(`  caught ${error.check} (first at: ${error.message})`);
    const exact = [check].flat().includes(error.check) && (!says || says.test(error.message));
    console.log(exact ? 'the defect is detected' : 'the defect was not detected exactly');
    return exact;
  }
  console.log('the defect was not detected exactly');
  return false;
}

const { values: options } = parseArgs({
  options: Object.fromEntries(['image', 'scenario', 'defect', 'player', 'host', 'distro', 'linux-player', 'linux-node', 'linux-source']
    .map((name) => [name, { type: 'string' }])),
});
const defects = options.defect?.split(',') ?? [];
const known = defects.length ? defects.every((name) => DEFECTS[name]) : SCENARIOS[options.scenario];
if (!known || !options.player || !['base013', 'tu023'].includes(options.image)) {
  console.log('see the top of tests/fight_match.mjs');
  process.exit(2);
}

let status = 1;
try {
  const windows = local(options.player);
  let setup = { image: options.image, sides: [windows, windows], openLobby: localLobby };
  if (options.host) {
    const linux = linuxSide(options);
    setup = { ...setup, sides: options.host === 'linux' ? [linux.side, windows] : [windows, linux.side], openLobby: linux.openLobby };
  }
  if (options.defect) {
    status = await prove(defects, setup) ? 0 : 1;
  } else {
    await play(setup, known);
    for (const check of passed) console.log(`  ok ${check}`);
    console.log(`${checks} checks, 0 failures`);
    status = 0;
  }
} catch (error) {
  if (error instanceof NoGameFiles) {
    console.log('the game files are not here');
    status = 77;
  } else if (error instanceof CheckFailed) {
    console.log(`  FAIL ${error.check} (first at: ${error.message})`);
  } else {
    console.log(`  FAIL the two games run (first at: ${error instanceof Broken ? error.message : error.stack})`);
  }
}
process.stdout.write('', () => process.exit(status));
