// The network between two players of tests/fight_match.mjs: a STUN server, two routers and the way between them, all on
// this computer's own addresses. A router has two public ports for each neighbour: the one STUN sees, and the one a
// carrier's NAT uses towards anyone else.
import { createSocket } from 'node:dgram';

const STUN_MAGIC = 0x2112a442;
const SESSION_MAGIC_BYTES = 4;
const HEADER = { type: 5, fight: 6, session: 8, bytes: 16 };
const INPUT = 3;
const KEPT_INPUTS = 50;

export const Router = {
  open: 'open',        // a public port anyone can reach
  cone: 'cone',        // one public port, open only to those the player has sent to
  carrier: 'carrier',  // another public port for each destination, as a double or carrier-grade NAT gives
  filtered: 'filtered',  // STUN answers, but nothing from another player gets through
  blocked: 'blocked',  // no UDP at all
};

export const CALM = { delay: 0, jitter: 0, loss: 0, repeats: 0 };

// The same numbers in every run.
function* chances(seed) {
  let state = seed;
  while (true) {
    state = (Math.imul(state, 1664525) + 1013904223) >>> 0;
    yield state / 2 ** 32;
  }
}

function bind(address) {
  return new Promise((resolve, reject) => {
    const socket = createSocket('udp4');
    socket.once('error', reject);
    socket.bind(0, address, () => {
      socket.removeAllListeners('error');
      socket.on('error', () => {});  // a player who is gone
      resolve(socket);
    });
  });
}

const isInput = (data) => data.length > HEADER.bytes && data[HEADER.type] === INPUT;
const isPunch = (data) => data.length <= 1 || data.toString('latin1', 0, SESSION_MAGIC_BYTES) === 'SFPN';

export class Network {
  // `sides` holds, for each player, the address of this computer the player can reach and the public address STUN gives.
  static async open(sides) {
    const network = new Network();
    for (const side of sides) {
      network.sides.push({
        ...side, game: null, router: Router.cone, flows: new Set(), stun: await bind(side.address), silent: await bind(side.address),
        neighbour: { stun: await bind(side.address), other: await bind(side.address) },
      });
    }
    network.sides.forEach((side, index) => {
      side.stun.on('message', (data) => network.answerStun(side, data));
      side.silent.on('message', () => {});
      for (const kind of ['stun', 'other']) side.neighbour[kind].on('message', (data, from) => network.route(index, kind, data, from));
    });
    network.keepOpen = setInterval(() => network.openWays(), 2000);
    return network;
  }

  constructor() {
    this.sides = [];
    this.condition = CALM;
    this.cut = false;
    this.repeatsLastFight = false;
    this.waiting = [];
    this.chance = chances(20261227);
    this.lastFight = [null, null];
    this.forget();
  }

  forget() {
    this.delivered = 0;
    this.lost = 0;
    this.gameDatagrams = 0;
    this.oldInputs = 0;
  }

  // The options that make this player part of the network.
  optionsFor(index) {
    const side = this.sides[index];
    const other = this.sides[1 - index];
    const at = (socket) => `${side.address}:${socket.address().port}`;
    return [`--stun=${at(side.stun)}`, `--silent=${side.silent.address().port}`,
      `--door=${other.public}=${at(side.neighbour.stun)}`];
  }

  // Where the player's game listens, once it says so.
  attach(index, host, port) {
    this.sides[index].game = { host, port };
    this.openWays();
  }

  routers(one, two) {
    this.sides[0].router = one;
    this.sides[1].router = two;
    for (const side of this.sides) side.flows.clear();
  }

  // A datagram from every port the player will hear from, so that a firewall between the two systems lets the answers in.
  openWays() {
    for (const side of this.sides) {
      if (!side.game || !side.behindFirewall) continue;
      for (const socket of [side.stun, side.neighbour.stun, side.neighbour.other]) socket.send(Buffer.of(0), side.game.port, side.game.host);
    }
  }

  answerStun(side, request) {
    if (!side.game || request.length < 20 || side.router === Router.blocked) return;
    const [ip, port] = side.public.split(':');
    const address = ip.split('.').reduce((all, part) => all * 256 + Number(part), 0);
    const answer = Buffer.alloc(32);
    answer.writeUInt16BE(0x0101, 0);
    answer.writeUInt16BE(12, 2);
    request.copy(answer, 4, 4, 20);
    answer.writeUInt16BE(0x0020, 20);
    answer.writeUInt16BE(8, 22);
    answer.writeUInt16BE(1, 24);
    answer.writeUInt16BE(Number(port) ^ (STUN_MAGIC >>> 16), 26);
    answer.writeUInt32BE((address ^ STUN_MAGIC) >>> 0, 28);
    side.stun.send(answer, side.game.port, side.game.host);
  }

  // From a player to the `kind` public port of the other one.
  route(from, kind, data, sender) {
    const source = this.sides[from];
    const target = this.sides[1 - from];
    if (!source.game || !target.game || sender.port !== source.game.port) return;
    const out = source.router === Router.carrier ? 'other' : 'stun';
    source.flows.add(`${out}>${kind}`);
    const stopped = [source, target].some(({ router }) => router === Router.blocked || router === Router.filtered);
    if (stopped || (target.router !== Router.open && !target.flows.has(`${kind}>${out}`))) return;
    if (!isPunch(data)) ++this.gameDatagrams;
    const deliver = (bytes) => target.neighbour[out].send(bytes, target.game.port, target.game.host);
    for (const old of this.oldInputsBefore(from, data)) deliver(old);
    this.send(data, deliver);
  }

  // The inputs of the fight before, again, as a slow way may still bring them when the next fight has begun.
  oldInputsBefore(from, data) {
    if (!isInput(data)) return [];
    const fight = data.readUInt16BE(HEADER.fight);
    const session = data.readUInt32BE(HEADER.session);
    let known = this.lastFight[from];
    if (!known || known.session !== session || known.fight !== fight) {
      known = { session, fight, inputs: [], count: 0, before: known?.session === session ? known.inputs : [] };
      this.lastFight[from] = known;
    }
    if (known.inputs.length < KEPT_INPUTS) known.inputs.push(Buffer.from(data));
    if (!this.repeatsLastFight || ++known.count > 10) return [];
    this.oldInputs += known.before.length;
    return known.before;
  }

  send(data, deliver) {
    const { delay, jitter, loss, repeats } = this.condition;
    const chance = () => this.chance.next().value;
    if (this.cut || (loss && chance() < loss)) {
      ++this.lost;
      return;
    }
    const copies = repeats && chance() < repeats ? 2 : 1;
    for (let i = 0; i < copies; ++i) {
      if (!delay && !jitter) deliver(data);
      else this.waiting.push({ due: performance.now() + delay + jitter * chance(), data, deliver });
    }
    this.delivered += copies;
    if (this.waiting.length) this.wake();
  }

  // Timers are too coarse for a few milliseconds.
  wake() {
    if (this.awake) return;
    this.awake = true;
    const turn = () => {
      if (this.closed) return;
      const now = performance.now();
      const due = this.waiting.filter((datagram) => datagram.due <= now).sort((one, two) => one.due - two.due);
      if (due.length) this.waiting = this.waiting.filter((datagram) => datagram.due > now);
      for (const { data, deliver } of due) deliver(data);
      this.awake = this.waiting.length > 0;
      if (this.awake) setImmediate(turn);
    };
    setImmediate(turn);
  }

  close() {
    this.closed = true;
    clearInterval(this.keepOpen);
    for (const side of this.sides) for (const socket of [side.stun, side.silent, ...Object.values(side.neighbour)]) socket.close();
  }
}
