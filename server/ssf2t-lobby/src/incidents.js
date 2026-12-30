// Problem reports filed from the launcher's Bug Report page (docs/online.md, Bug reports). A filed report holds only the
// fields below, all of them shown to the player first; who filed it and from where stay apart, in a quota whose keys are
// salted hashes and whose rows are gone after a day.
import { digestsMatch, sha256Hex } from './sha256.js';

export const INCIDENT = {
  frameChars: 160 * 1024,
  descriptionChars: 500,
  descriptionMinChars: 10,
  logBytes: 64 * 1024,
  metadataChars: 64,
  previewChars: 140,
  perAccountPerHour: 2,
  perAccountPerDay: 10,
  // Above an account's own limit, so one player cannot lock out the others behind the same shared address.
  perAddressPerDay: 30,
  perDay: 300,
  kept: 500,
  messageChars: 500,
  statusBatch: 30,
  statusKept: 5000,
  // Matches kMostDumpBytes and kDumpChunkBytes in src/crash_dump_file.h.
  dumpBytes: 8 * 1024 * 1024,
  dumpMinBytes: 32,
  dumpChunkBytes: 64 * 1024,
  dumpsKept: 100,
  // A free-plan Durable Object holds 1 GB and refuses every write once it is full, the lobby's included.
  dumpTotalBytes: 256 * 1024 * 1024,
  // Announced by uploads still unfinished, on top of the finished ones.
  dumpPendingBytes: 128 * 1024 * 1024,
  dumpsPerDay: 60,
  dumpPendingMs: 24 * 3600 * 1000,
};

// A binary message that carries crash dump bytes: "DI", version, type, then the bytes themselves.
export const DUMP_FRAME = { magic: [0x44, 0x49], version: 1, chunk: 1, headerBytes: 4 };
const MINIDUMP = { magic: 0x504d444d, version: 0xa793, headerBytes: 32, entryBytes: 12, mostStreams: 1024 };

export const INCIDENT_STATUSES = ['new', 'investigating', 'awaiting_player_test', 'fixed', 'cannot_reproduce', 'duplicate',
  'not_a_bug', 'closed'];
export const AWAITING_TEST = 'awaiting_player_test';
export const TEST_RESULTS = ['fixed', 'not_fixed'];

// Answer code of a refused report, and the abuse counter it adds to.
export const INCIDENT_LIMITED = {
  incident_hourly_limit: 'incident_hourly_limited',
  incident_daily_limit: 'incident_daily_limited',
  limit: 'incident_limited',
};

export const INCIDENT_OPS = ['incident.file', 'incident.status', 'incident.read', 'incident.feedback', 'incident.dump',
  'incident.dump_end'];
export const INCIDENT_FILE_PREFIX = '{"op":"incident.file"';

const HOUR_MS = 3600 * 1000;
const DAY_MS = 24 * HOUR_MS;
const ENVELOPE = new Set(['op', 'seq']);
const DUMP_KEYS = new Set(['dump_file', 'dump_bytes']);
const LOG_FILE = /^ssf2t_hd_remix_[0-9]{3,10}\.log$/;
const VERSION = /^[0-9A-Za-z][0-9A-Za-z.+-]{0,31}$/;
const PLATFORM = /^[A-Za-z0-9 ._+-]{1,16}$/;
const GUEST_IMAGES = ['base013', 'tu023'];
const TICKET = /^SSF2-[A-HJ-NP-Z2-9]{6}$/;
const RECEIPT = /^[0-9a-f]{64}$/;
const STATUS_FIELDS = new Set(['status', 'fixed_version', 'player_message']);
const FEEDBACK_FIELDS = new Set(['ticket', 'receipt', 'revision', 'result', 'launcher_version', 'game_build']);
// The block src/crash_report.cpp appends to the log of the session that crashed.
const CRASH_HEADER = /\[error\] \[core\] \[t\d+\] CRASH REPORT$/;
const CRASH_CAUSE = /\] (Exception code: .*)$/;
const SESSION_END_LINE_CHARS = 300;

const TICKET_ALPHABET = 'ABCDEFGHJKLMNPQRSTUVWXYZ23456789';

// SSF2-XXXXXX from six random bytes; the alphabet has 32 letters, so each byte maps without bias.
export const ticketCode = (bytes) => `SSF2-${Array.from(bytes.subarray(0, 6), (b) => TICKET_ALPHABET[b % 32]).join('')}`;

export const isTicket = (text) => typeof text === 'string' && TICKET.test(text);

// Built from the two validated names only, so nothing the client sent beyond them reaches a header.
export function logDownloadName(incident) {
  if (!isTicket(incident.ticket)) return 'ssf2t-hd-remix-report.log';
  return LOG_FILE.test(incident.log_file) ? `${incident.ticket}-${incident.log_file}` : `${incident.ticket}.log`;
}

// The dump of a log is named after it; the launcher's word for the name is never taken.
export const dumpNameOf = (logFile) => `${logFile.slice(0, -4)}.dmp`;

export function dumpDownloadName(incident) {
  if (!isTicket(incident.ticket)) return 'ssf2t-hd-remix-report.dmp';
  return LOG_FILE.test(incident.log_file) ? `${incident.ticket}-${dumpNameOf(incident.log_file)}` : `${incident.ticket}.dmp`;
}

const view = (bytes) => new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);

export const startsLikeMinidump = (bytes) => bytes.length >= 4 && view(bytes).getUint32(0, true) === MINIDUMP.magic;

// Whether a file of `size` bytes is a whole minidump: every stream its directory names lies inside it. `read(at, length)`
// gives bytes of the file, or null past its end.
export function isWholeMinidump(size, read) {
  const head = read(0, MINIDUMP.headerBytes);
  if (!head || !startsLikeMinidump(head) || (view(head).getUint32(4, true) & 0xffff) !== MINIDUMP.version) return false;
  const streams = view(head).getUint32(8, true);
  const directory = view(head).getUint32(12, true);
  const length = streams * MINIDUMP.entryBytes;
  if (streams === 0 || streams > MINIDUMP.mostStreams || directory + length > size) return false;
  const entries = read(directory, length);
  if (!entries) return false;
  for (let at = 0; at < length; at += MINIDUMP.entryBytes) {
    const bytes = view(entries).getUint32(at + 4, true);
    if (bytes > 0 && view(entries).getUint32(at + 8, true) + bytes > size) return false;
  }
  return true;
}

// How the session of a log ended, from the log alone.
export function sessionEndOf(logText) {
  const lines = typeof logText === 'string' ? logText.split('\n') : [];
  const header = lines.findIndex((line) => CRASH_HEADER.test(line));
  if (header < 0) return { session_end: 'none', session_end_line: '' };
  const cause = lines.slice(header).map((line) => CRASH_CAUSE.exec(line)?.[1]).find(Boolean) ?? 'CRASH REPORT';
  return { session_end: 'crash', session_end_line: cause.slice(0, SESSION_END_LINE_CHARS) };
}

const utf8Bytes = (text) => new TextEncoder().encode(text).length;

// What the launcher's filter leaves in text: line feeds and tabs, no other control characters, no carriage returns.
// eslint-disable-next-line no-control-regex
const HAS_FORBIDDEN = /[\u0000-\u0008\u000b-\u001f\u007f-\u009f]/;
// eslint-disable-next-line no-control-regex
const HAS_CONTROL = /[\u0000-\u001f\u007f-\u009f]/;

class Refusal extends Error {
  constructor(code, detail) {
    super(detail);
    this.code = code;
  }
}

// Fields are stored as received or refused, never rewritten, so the stored report is the one the player previewed.
function text(msg, field, maxChars) {
  const value = msg[field];
  if (typeof value !== 'string' || HAS_CONTROL.test(value) || value !== value.trim()) throw new Refusal('bad_request', field);
  if (Array.from(value).length > maxChars) throw new Refusal('too_large', field);
  return value;
}

function description(msg) {
  const value = msg.description;
  if (typeof value !== 'string' || HAS_FORBIDDEN.test(value) || value.includes('\r')) throw new Refusal('bad_request', 'description');
  const length = Array.from(value.trim()).length;
  if (length < INCIDENT.descriptionMinChars) throw new Refusal('bad_request', 'description too short');
  if (Array.from(value).length > INCIDENT.descriptionChars) throw new Refusal('too_large', 'description');
  return value;
}

function logText(msg) {
  const value = msg.log_text;
  if (typeof value !== 'string') throw new Refusal('bad_request', 'log_text');
  if (utf8Bytes(value) > INCIDENT.logBytes) throw new Refusal('too_large', 'log_text');
  if (HAS_FORBIDDEN.test(value) || value.includes('\r')) throw new Refusal('bad_request', 'log_text');
  if (!value.trim()) throw new Refusal('bad_request', 'empty log');
  return value;
}

function matching(msg, field, pattern) {
  const value = text(msg, field, INCIDENT.metadataChars);
  if (!pattern.test(value)) throw new Refusal('bad_request', field);
  return value;
}

function yesNo(msg, field) {
  if (msg[field] !== 'yes' && msg[field] !== 'no') throw new Refusal('bad_request', field);
  return msg[field];
}

function oneOf(msg, field, choices) {
  if (!choices.includes(msg[field])) throw new Refusal('bad_request', field);
  return msg[field];
}

const READERS = {
  description,
  launcher_version: (msg) => matching(msg, 'launcher_version', VERSION),
  guest: (msg) => oneOf(msg, 'guest', GUEST_IMAGES),
  platform: (msg) => matching(msg, 'platform', PLATFORM),
  operating_system: (msg) => matching(msg, 'operating_system', /./),
  runtime: (msg) => text(msg, 'runtime', INCIDENT.metadataChars),
  log_file: (msg) => matching(msg, 'log_file', LOG_FILE),
  log_clipped: (msg) => yesNo(msg, 'log_clipped'),
  log_text: logText,
};

// The announced crash dump of a report, or null for a report without one.
function readDump(msg, logFile) {
  const named = Object.hasOwn(msg, 'dump_file');
  if (!named && !Object.hasOwn(msg, 'dump_bytes')) return null;
  if (!named || msg.dump_file !== dumpNameOf(logFile)) throw new Refusal('bad_request', 'dump_file');
  const bytes = msg.dump_bytes;
  if (!Number.isInteger(bytes) || bytes < INCIDENT.dumpMinBytes) throw new Refusal('bad_request', 'dump_bytes');
  if (bytes > INCIDENT.dumpBytes) throw new Refusal('too_large', 'dump_bytes');
  return { file: msg.dump_file, bytes };
}

// The stored fields of a request, or { code, detail } for the answer. Nothing here trusts a size the client states, and
// a field the page could not have shown is refused rather than dropped.
export function readIncident(msg) {
  for (const key of Object.keys(msg)) {
    if (!ENVELOPE.has(key) && !DUMP_KEYS.has(key) && !Object.hasOwn(READERS, key)) return { code: 'bad_request', detail: key };
  }
  try {
    const incident = {};
    for (const [field, read] of Object.entries(READERS)) incident[field] = read(msg);
    return { incident, dump: readDump(msg, incident.log_file) };
  } catch (error) {
    if (error instanceof Refusal) return { code: error.code, detail: error.message };
    throw error;
  }
}

// One report's receipt from a lookup, or null. Nothing here says whether the report exists.
export function readClaim(entry) {
  if (entry === null || typeof entry !== 'object' || Array.isArray(entry)) return null;
  const { ticket, receipt } = entry;
  return isTicket(ticket) && typeof receipt === 'string' && RECEIPT.test(receipt) ? { ticket, receipt } : null;
}

// The claim of an `incident.read`, `incident.dump` or `incident.dump_end` request, or null.
export function readReadClaim(msg) {
  if (Object.keys(msg).some((key) => !ENVELOPE.has(key) && key !== 'ticket' && key !== 'receipt')) return null;
  return readClaim(msg);
}

// The claims of an `incident.status` request, or null when it is malformed or too long.
export function readClaims(msg) {
  if (Object.keys(msg).some((key) => !ENVELOPE.has(key) && key !== 'reports')) return null;
  const { reports } = msg;
  if (!Array.isArray(reports) || reports.length > INCIDENT.statusBatch) return null;
  const claims = reports.map(readClaim);
  return claims.includes(null) ? null : claims;
}

// An admin's change: { change } or { detail }. A fixed version exists only on a Fixed report, so a stale one never shows.
export function readStatusChange(body) {
  if (body === null || typeof body !== 'object' || Array.isArray(body)) return { detail: 'body' };
  for (const key of Object.keys(body)) if (!STATUS_FIELDS.has(key)) return { detail: key };
  const { status, fixed_version: version = '', player_message: message = '' } = body;
  if (!INCIDENT_STATUSES.includes(status)) return { detail: 'status' };
  if (typeof version !== 'string' || (status === 'fixed' && version && !VERSION.test(version))) return { detail: 'fixed_version' };
  if (typeof message !== 'string' || HAS_FORBIDDEN.test(message) || message.includes('\r')) return { detail: 'player_message' };
  if (Array.from(message).length > INCIDENT.messageChars) return { detail: 'player_message' };
  return { change: { status, fixed_version: status === 'fixed' ? version : '', player_message: message.trim() } };
}

// A player's answer to a test request: { feedback } or { detail } naming the field, never its value. Whether the revision
// is the open request's is IncidentDesk.answer's question.
export function readFeedback(msg) {
  if (Object.keys(msg).some((key) => !ENVELOPE.has(key) && !FEEDBACK_FIELDS.has(key))) return { detail: 'fields' };
  const claim = readClaim(msg);
  if (!claim) return { detail: 'receipt' };
  if (!Number.isSafeInteger(msg.revision) || msg.revision <= 0) return { detail: 'revision' };
  if (!TEST_RESULTS.includes(msg.result)) return { detail: 'result' };
  const launcher = msg.launcher_version ?? '';
  if (typeof launcher !== 'string' || (launcher && !VERSION.test(launcher))) return { detail: 'launcher_version' };
  const build = msg.game_build ?? '';
  if (build !== '' && !GUEST_IMAGES.includes(build)) return { detail: 'game_build' };
  return { feedback: { claim, revision: msg.revision, result: msg.result, launcher_version: launcher, game_build: build } };
}

// '' while no test request is open, else pending, fixed or not_fixed. An answer belongs to the request time it was given
// for, so a newer request reads as pending while the older answer stays stored. feedbackOf is the same rule.
const FEEDBACK_SQL = `CASE WHEN t.status = '${AWAITING_TEST}' THEN
  CASE WHEN t.feedback_revision = t.status_ms AND t.feedback IN ('fixed', 'not_fixed') THEN t.feedback ELSE 'pending' END
  ELSE '' END`;

const LIST_COLUMNS = `incidents.ticket AS ticket, ms, launcher_version, guest, platform, operating_system, runtime, log_file,
  log_clipped, substr(description, 1, ${INCIDENT.previewChars}) AS preview, COALESCE(t.status, 'new') AS status,
  COALESCE(t.status_ms, ms) AS status_updated_at, COALESCE(${FEEDBACK_SQL}, '') AS player_feedback,
  COALESCE((SELECT CASE complete WHEN 1 THEN 'stored' ELSE 'uploading' END FROM incident_dumps d
    WHERE d.ticket = incidents.ticket), 'none') AS dump_status`;

const answered = (row) => TEST_RESULTS.includes(row.feedback);

const feedbackOf = (row) => {
  if (row.status !== AWAITING_TEST) return '';
  return row.feedback_revision === row.status_ms && answered(row) ? row.feedback : 'pending';
};

// The last stored answer, for the dashboard; it may belong to an earlier request.
const lastFeedbackOf = (row) => (answered(row) ? {
  player_feedback_last: {
    result: row.feedback,
    revision: row.feedback_revision,
    current: row.status === AWAITING_TEST && row.feedback_revision === row.status_ms,
    at: row.feedback_ms,
    launcher_version: row.feedback_launcher_version,
    game_build: row.feedback_game_build,
  },
} : {});

// What the player's launcher learns of an open test request; nothing for any other status.
const testState = (row) => {
  if (row.status !== AWAITING_TEST) return {};
  const feedback = feedbackOf(row);
  return { test_feedback: feedback, ...(feedback === 'pending' ? {} : { test_feedback_at: row.feedback_ms }) };
};

const statusOf = (row) => ({
  status: row.status,
  status_updated_at: row.status_ms,
  fixed_version: row.fixed_version,
  player_message: row.player_message,
  player_feedback: feedbackOf(row),
  ...lastFeedbackOf(row),
});

// Added to incident_tracking after it shipped; a row from before reads as never answered.
const FEEDBACK_COLUMNS = [
  ['feedback', "TEXT NOT NULL DEFAULT ''"],
  ['feedback_revision', 'INTEGER NOT NULL DEFAULT 0'],
  ['feedback_ms', 'INTEGER NOT NULL DEFAULT 0'],
  ['feedback_launcher_version', "TEXT NOT NULL DEFAULT ''"],
  ['feedback_game_build', "TEXT NOT NULL DEFAULT ''"],
];

// The report store. `sql` as in the hub's host.
export class IncidentDesk {
  constructor(sql, salt) {
    this.sql = sql;
    this.salt = salt;
    sql.run(`CREATE TABLE IF NOT EXISTS incidents (ticket TEXT PRIMARY KEY, ms INTEGER NOT NULL,
      launcher_version TEXT NOT NULL, guest TEXT NOT NULL, platform TEXT NOT NULL, operating_system TEXT NOT NULL,
      runtime TEXT NOT NULL, description TEXT NOT NULL, log_file TEXT NOT NULL, log_clipped TEXT NOT NULL,
      log_text TEXT NOT NULL)`);
    sql.run(`CREATE TABLE IF NOT EXISTS incident_quota (account_key TEXT NOT NULL, address_key TEXT NOT NULL,
      ms INTEGER NOT NULL)`);
    sql.run(`CREATE TABLE IF NOT EXISTS incident_tracking (ticket TEXT PRIMARY KEY, receipt_hash TEXT NOT NULL,
      submitted_ms INTEGER NOT NULL, status TEXT NOT NULL, status_ms INTEGER NOT NULL, fixed_version TEXT NOT NULL,
      player_message TEXT NOT NULL)`);
    const have = new Set(sql.all('PRAGMA table_info(incident_tracking)').map((column) => column.name));
    for (const [column, type] of FEEDBACK_COLUMNS) {
      if (!have.has(column)) sql.run(`ALTER TABLE incident_tracking ADD COLUMN ${column} ${type}`);
    }
    if (!sql.all('PRAGMA table_info(incident_quota)').some((column) => column.name === 'dump')) {
      sql.run('ALTER TABLE incident_quota ADD COLUMN dump INTEGER NOT NULL DEFAULT 0');
    }
    sql.run(`CREATE TABLE IF NOT EXISTS incident_dumps (ticket TEXT PRIMARY KEY, file TEXT NOT NULL, bytes INTEGER NOT NULL,
      complete INTEGER NOT NULL, ms INTEGER NOT NULL)`);
    sql.run(`CREATE TABLE IF NOT EXISTS incident_dump_chunks (ticket TEXT NOT NULL, pos INTEGER NOT NULL, data BLOB NOT NULL,
      PRIMARY KEY (ticket, pos)) WITHOUT ROWID`);
  }

  key(kind, value) {
    return sha256Hex(`${this.salt}|${kind}|${value}`).slice(0, 32);
  }

  // The key of INCIDENT_LIMITED that refuses a report now, or null. The windows roll: a report leaves them one hour and
  // one day after it was accepted. The account comes first, shortest window first, because that is the one to wait for.
  refusal(account, address, now) {
    this.sql.run('DELETE FROM incident_quota WHERE ms <= ?', now - DAY_MS);
    const accountKey = this.key('account', account);
    const used = this.sql.get(`SELECT COUNT(*) AS everyone, COALESCE(SUM(account_key = ?), 0) AS account_day,
      COALESCE(SUM(account_key = ? AND ms > ?), 0) AS account_hour, COALESCE(SUM(address_key = ?), 0) AS address
      FROM incident_quota`, accountKey, accountKey, now - HOUR_MS, this.key('address', address));
    if (used.account_hour >= INCIDENT.perAccountPerHour) return 'incident_hourly_limit';
    if (used.account_day >= INCIDENT.perAccountPerDay) return 'incident_daily_limit';
    if (used.everyone >= INCIDENT.perDay || used.address >= INCIDENT.perAddressPerDay) return 'limit';
    return null;
  }

  // Whether the day's crash dumps leave room for one more; a report beyond them is taken without its dump.
  takesDump() {
    return this.sql.get('SELECT COALESCE(SUM(dump), 0) AS n FROM incident_quota').n < INCIDENT.dumpsPerDay;
  }

  file(incident, ticket, account, address, now, dump = null) {
    this.sql.run(`INSERT INTO incidents (ticket, ms, launcher_version, guest, platform, operating_system, runtime,
      description, log_file, log_clipped, log_text) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)`, ticket, now,
    incident.launcher_version, incident.guest, incident.platform, incident.operating_system, incident.runtime,
    incident.description, incident.log_file, incident.log_clipped, incident.log_text);
    this.sql.run('INSERT INTO incident_quota (account_key, address_key, ms, dump) VALUES (?, ?, ?, ?)', this.key('account', account),
      this.key('address', address), now, dump ? 1 : 0);
    this.sql.run(`DELETE FROM incidents WHERE rowid IN
      (SELECT rowid FROM incidents ORDER BY ms DESC, rowid DESC LIMIT -1 OFFSET ?)`, INCIDENT.kept);
    if (dump) {
      this.sql.run('INSERT INTO incident_dumps (ticket, file, bytes, complete, ms) VALUES (?, ?, ?, 0, ?)', ticket, dump.file,
        dump.bytes, now);
    }
    this.trimDumps(now);
  }

  // Only finished dumps push out finished ones: announcing an upload must cost no stored dump.
  trimDumps(now) {
    this.sql.run('DELETE FROM incident_dumps WHERE complete = 0 AND ms <= ?', now - INCIDENT.dumpPendingMs);
    this.sql.run('DELETE FROM incident_dumps WHERE ticket NOT IN (SELECT ticket FROM incidents)');
    let bytes = 0;
    let kept = 0;
    let pending = 0;
    this.sql.all('SELECT ticket, bytes, complete FROM incident_dumps ORDER BY ms DESC, rowid DESC').forEach((dump) => {
      if (dump.complete) {
        bytes += dump.bytes;
        if (++kept <= INCIDENT.dumpsKept && bytes <= INCIDENT.dumpTotalBytes) return;
      } else {
        pending += dump.bytes;
        if (pending <= INCIDENT.dumpPendingBytes) return;
      }
      this.sql.run('DELETE FROM incident_dumps WHERE ticket = ?', dump.ticket);
    });
    this.sql.run('DELETE FROM incident_dump_chunks WHERE ticket NOT IN (SELECT ticket FROM incident_dumps)');
  }

  // When the oldest unfinished upload is given up, or null.
  dumpDeadline() {
    const oldest = this.sql.get('SELECT MIN(ms) AS ms FROM incident_dumps WHERE complete = 0').ms;
    return oldest === null ? null : oldest + INCIDENT.dumpPendingMs;
  }

  dump(ticket) {
    return this.sql.get('SELECT * FROM incident_dumps WHERE ticket = ?', ticket) ?? null;
  }

  // Chunks are only ever appended, so the last one ends where the stored bytes do.
  dumpStored(ticket) {
    return this.sql.get(`SELECT pos + LENGTH(data) AS n FROM incident_dump_chunks WHERE ticket = ? ORDER BY pos DESC LIMIT 1`,
      ticket)?.n ?? 0;
  }

  // False once the bytes no longer belong there: the report was deleted, the dump finished or trimmed, or another
  // connection of the same launcher went on with the upload.
  appendDump(ticket, pos, bytes) {
    const dump = this.dump(ticket);
    if (!dump || dump.complete || pos !== this.dumpStored(ticket) || pos + bytes.length > dump.bytes) return false;
    this.sql.run('INSERT INTO incident_dump_chunks (ticket, pos, data) VALUES (?, ?, ?)', ticket, pos, bytes);
    return true;
  }

  // Bytes of the stored part of a dump, or null when it does not reach that far.
  dumpPart(ticket, at, length) {
    const out = new Uint8Array(length);
    let have = 0;
    for (const chunk of this.sql.all(`SELECT pos, data FROM incident_dump_chunks WHERE ticket = ? AND pos < ? AND pos > ?
      ORDER BY pos`, ticket, at + length, at - INCIDENT.dumpChunkBytes)) {
      const data = new Uint8Array(chunk.data).subarray(Math.max(0, at - chunk.pos), at + length - chunk.pos);
      out.set(data, Math.max(0, chunk.pos - at));
      have += data.length;
    }
    return have === length ? out : null;
  }

  // 'stored', 'incomplete' while bytes are missing, or 'invalid' for bytes that are no whole minidump, which are dropped.
  finishDump(ticket, now) {
    const dump = this.dump(ticket);
    if (dump.complete) return 'stored';
    if (this.dumpStored(ticket) !== dump.bytes) return 'incomplete';
    if (!isWholeMinidump(dump.bytes, (at, length) => this.dumpPart(ticket, at, length))) {
      this.sql.transaction(() => this.removeDump(ticket));
      return 'invalid';
    }
    this.sql.run('UPDATE incident_dumps SET complete = 1 WHERE ticket = ?', ticket);
    this.trimDumps(now);
    return 'stored';
  }

  removeDump(ticket) {
    this.sql.run('DELETE FROM incident_dumps WHERE ticket = ?', ticket);
    this.sql.run('DELETE FROM incident_dump_chunks WHERE ticket = ?', ticket);
  }

  // The bytes of a finished upload, or null.
  dumpContent(ticket) {
    const dump = this.dump(ticket);
    return dump?.complete ? this.dumpPart(ticket, 0, dump.bytes) : null;
  }

  dumpSummary(ticket) {
    const dump = this.dump(ticket);
    if (!dump) return { dump_status: 'none', dump_file: '', dump_bytes: 0, dump_stored_bytes: 0 };
    return { dump_status: dump.complete ? 'stored' : 'uploading', dump_file: dump.file, dump_bytes: dump.bytes,
      dump_stored_bytes: this.dumpStored(ticket) };
  }

  receiptHash(receipt) {
    return sha256Hex(`${this.salt}|receipt|${receipt}`);
  }

  // A status outlives the log it came with, so its table has a longer limit of its own.
  track(ticket, receipt, now) {
    this.sql.run(`INSERT INTO incident_tracking (ticket, receipt_hash, submitted_ms, status, status_ms, fixed_version, player_message)
      VALUES (?, ?, ?, 'new', ?, '', '')`, ticket, this.receiptHash(receipt), now, now);
    this.sql.run(`DELETE FROM incident_tracking WHERE rowid IN
      (SELECT rowid FROM incident_tracking ORDER BY submitted_ms DESC, rowid DESC LIMIT -1 OFFSET ?)`, INCIDENT.statusKept);
  }

  // Every claim costs the same hash, so a wrong receipt and an unknown ticket cannot be told apart. A status written
  // before any receipt exists has an empty hash, which no digest matches.
  claimed({ ticket, receipt }) {
    const hash = this.receiptHash(receipt);
    const row = this.sql.get('SELECT * FROM incident_tracking WHERE ticket = ?', ticket);
    return row && digestsMatch(row.receipt_hash, hash) ? row : null;
  }

  // What the launcher may know of the claimed reports; a claim that fails is left out. Launchers up to 0.4.0 drop a report,
  // message included, whose status they do not know, so a test request is told to them as investigating.
  statuses(claims) {
    return claims.map((claim) => this.claimed(claim)).filter(Boolean).map((row) => ({
      ticket: row.ticket,
      ...(row.status === AWAITING_TEST ? { status: 'investigating', current_status: row.status } : { status: row.status }),
      status_updated_at: row.status_ms,
      ...(row.fixed_version ? { fixed_version: row.fixed_version } : {}),
      ...(row.player_message ? { player_message: row.player_message } : {}),
      ...testState(row),
    }));
  }

  // The first answer to a request is final: the same answer again changes nothing, another one is refused. Nothing here says
  // whether a report exists to someone without its receipt.
  answer({ claim, revision, result, launcher_version: launcher, game_build: build }, now) {
    const row = this.claimed(claim);
    if (!row) return { code: 'not_found' };
    if (row.status !== AWAITING_TEST || row.status_ms !== revision) return { code: 'stale_request' };
    const given = feedbackOf(row);
    if (given !== result) {
      if (given !== 'pending') return { code: 'already_answered' };
      this.sql.run(`UPDATE incident_tracking SET feedback = ?, feedback_revision = ?, feedback_ms = ?, feedback_launcher_version = ?,
        feedback_game_build = ? WHERE ticket = ?`, result, revision, now, launcher, build, row.ticket);
    }
    const stored = this.sql.get('SELECT * FROM incident_tracking WHERE ticket = ?', row.ticket);
    return { state: { ticket: row.ticket, revision, ...testState(stored) } };
  }

  // The stored report for its owner, or null once its log is gone.
  report(claim) {
    const row = this.claimed(claim);
    const stored = row && this.get(row.ticket);
    if (!stored) return null;
    const { ms, ...report } = stored;
    return { ...report, submitted_at: ms };
  }

  status(ticket) {
    const row = this.sql.get('SELECT * FROM incident_tracking WHERE ticket = ?', ticket);
    if (row) return statusOf(row);
    const stored = this.sql.get('SELECT ms FROM incidents WHERE ticket = ?', ticket);
    return stored ? { status: 'new', status_updated_at: stored.ms, fixed_version: '', player_message: '', player_feedback: '' } : null;
  }

  // The status after the change, or null for an unknown report. A save that changes nothing keeps its time. The time of a
  // change is a test request's revision, so it always moves forward, even for two saves in the same millisecond.
  setStatus(ticket, change, now) {
    const current = this.status(ticket);
    if (!current) return null;
    if (Object.keys(change).every((field) => current[field] === change[field])) return current;
    const submitted = this.sql.get('SELECT ms FROM incidents WHERE ticket = ?', ticket)?.ms ?? current.status_updated_at;
    const changedAt = Math.max(now, current.status_updated_at + 1);
    this.sql.run(`INSERT INTO incident_tracking (ticket, receipt_hash, submitted_ms, status, status_ms, fixed_version, player_message)
      VALUES (?, '', ?, ?, ?, ?, ?) ON CONFLICT(ticket) DO UPDATE SET status = excluded.status, status_ms = excluded.status_ms,
      fixed_version = excluded.fixed_version, player_message = excluded.player_message`, ticket, submitted, change.status, changedAt,
    change.fixed_version, change.player_message);
    return this.status(ticket);
  }

  // The whole report: its fields, log and crash dump, and the status, answer and receipt hash its owner looks it up with. False when
  // nothing was stored under the ticket.
  remove(ticket) {
    return this.sql.transaction(() => {
      const existed = this.taken(ticket);
      this.sql.run('DELETE FROM incidents WHERE ticket = ?', ticket);
      this.sql.run('DELETE FROM incident_tracking WHERE ticket = ?', ticket);
      this.removeDump(ticket);
      return existed;
    });
  }

  taken(ticket) {
    return Boolean(this.sql.get(`SELECT 1 AS x FROM incidents WHERE ticket = ?
      UNION ALL SELECT 1 AS x FROM incident_tracking WHERE ticket = ?`, ticket, ticket));
  }

  list() {
    return {
      incidents: this.sql.all(`SELECT ${LIST_COLUMNS} FROM incidents LEFT JOIN incident_tracking t ON t.ticket = incidents.ticket
        ORDER BY ms DESC, incidents.rowid DESC`),
      kept: INCIDENT.kept,
    };
  }

  get(ticket) {
    return this.sql.get('SELECT * FROM incidents WHERE ticket = ?', ticket) ?? null;
  }
}
