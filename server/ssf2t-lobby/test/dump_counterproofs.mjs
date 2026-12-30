// Counterproofs of the crash dumps on the Worker and the dashboard (counterproof_runner.mjs).
//   node test/dump_counterproofs.mjs
import { runCounterproofs } from './counterproof_runner.mjs';

const TEST = 'test/dumps.test.js';
const INCIDENTS = 'src/incidents.js';
const HUB = 'src/hub.js';
const ADMIN = 'src/admin.js';

const DEFECTS = [
  { id: 'an invalid dump is accepted', file: HUB, test: 'MINIDUMP: bytes that are no minidump are refused',
    find: "if (outcome === 'invalid') fail('bad_request', 'not a minidump', { detail: 'not a minidump' });", replace: '' },
  { id: 'a truncated dump is accepted', file: INCIDENTS, test: 'MINIDUMP: a dump cut short is refused',
    find: 'if (!isWholeMinidump(dump.bytes, (at, length) => this.dumpPart(ticket, at, length))) {', replace: 'if (false) {' },
  { id: 'an unfinished dump is presented as complete', file: INCIDENTS, test: 'MINIDUMP: an upload with missing bytes does not finish',
    find: "if (this.dumpStored(ticket) !== dump.bytes) return 'incomplete';", replace: "if (this.dumpStored(ticket) !== dump.bytes) return 'stored';" },
  { id: 'the upload changes the file', file: INCIDENTS, test: 'MINIDUMP: a dump arrives in parts and the dashboard',
    find: "VALUES (?, ?, ?)', ticket, pos, bytes);", replace: "VALUES (?, ?, ?)', ticket, pos, bytes.map((b, i) => (pos && !i ? b ^ 1 : b)));" },
  { id: 'the receipt is ignored', file: INCIDENTS, test: 'MINIDUMP: a wrong receipt and an unknown report',
    find: 'return row && digestsMatch(row.receipt_hash, hash) ? row : null;', replace: 'return row && hash ? row : null;' },
  { id: 'the size limit is ignored', file: INCIDENTS, test: 'MINIDUMP: sizes over the limits are refused',
    find: "if (bytes > INCIDENT.dumpBytes) throw new Refusal('too_large', 'dump_bytes');", replace: '' },
  { id: 'the size of a part is ignored', file: HUB, test: 'MINIDUMP: a part over 64 KiB',
    find: 'data.length !== Math.min(INCIDENT.dumpChunkBytes, up.total - up.at)', replace: 'data.length > up.total - up.at' },
  { id: 'a part of any size is taken', file: HUB, test: 'MINIDUMP: a part shorter than a chunk',
    find: 'data.length !== Math.min(INCIDENT.dumpChunkBytes, up.total - up.at)',
    replace: 'data.length > Math.min(INCIDENT.dumpChunkBytes, up.total - up.at)' },
  { id: 'an announced upload pushes out stored dumps', file: INCIDENTS, test: 'MINIDUMP: uploads that are only announced',
    find: 'if (dump.complete) {\n        bytes', replace: 'if (true) {\n        bytes' },
  { id: 'unfinished uploads have no budget', file: INCIDENTS, test: 'MINIDUMP: uploads that are only announced',
    find: 'if (pending <= INCIDENT.dumpPendingBytes) return;', replace: 'return;' },
  { id: 'a finished upload waits for the next report to be trimmed', file: INCIDENTS, test: 'MINIDUMP: finishing an upload keeps',
    find: "this.trimDumps(now);\n    return 'stored';", replace: "return 'stored';" },
  { id: 'a dump of another log is accepted', file: INCIDENTS, test: 'MINIDUMP: only the dump of the selected log',
    find: '!named || msg.dump_file !== dumpNameOf(logFile)', replace: '!named' },
  { id: 'the download needs no token', file: ADMIN, test: 'MINIDUMP: the dump of a report needs the dashboard token',
    find: "if (!tokenMatches(request.headers.get('Authorization'), env.SSF2T_DASHBOARD_TOKEN)) {",
    replace: "if (api.name !== 'incident_dump' && !tokenMatches(request.headers.get('Authorization'), env.SSF2T_DASHBOARD_TOKEN)) {" },
  { id: 'the download is of another report', file: HUB, test: 'MINIDUMP: the dump of a report needs the dashboard token',
    find: 'return this.incidents.dumpContent(ticket);',
    replace: "return this.incidents.dumpContent(this.host.sql.get('SELECT ticket FROM incident_dumps ORDER BY rowid LIMIT 1')?.ticket ?? ticket);" },
  { id: 'a deletion keeps the dump', file: INCIDENTS, test: 'MINIDUMP: deleting a report deletes its dump',
    find: '      this.removeDump(ticket);\n      return existed;', replace: '      return existed;' },
  { id: 'a rotation leaves chunks behind', file: INCIDENTS, test: 'MINIDUMP: a report rotated out takes its dump',
    find: "    this.sql.run('DELETE FROM incident_dump_chunks WHERE ticket NOT IN (SELECT ticket FROM incident_dumps)');\n", replace: '' },
  { id: 'the dumps have no total size', file: INCIDENTS, test: 'MINIDUMP: the newest dumps are kept',
    find: ' && bytes <= INCIDENT.dumpTotalBytes', replace: '' },
  { id: 'an abandoned upload stays', file: HUB, test: 'MINIDUMP: an abandoned upload is dropped',
    find: 'if (abandoned !== null && abandoned <= now) this.incidents.trimDumps(now);', replace: '' },
  { id: 'an answer takes dump fields', file: INCIDENTS, test: 'MINIDUMP: the player answer to a test request',
    find: "'result', 'launcher_version', 'game_build']);", replace: "'result', 'launcher_version', 'game_build', 'dump_file', 'dump_bytes']);" },
  { id: 'a repeated upload counts again', file: HUB, test: 'MINIDUMP: sending a finished dump again',
    find: "if (!dump.complete) this.diagnose('incident_dump_stored');", replace: "this.diagnose('incident_dump_stored');" },
  { id: 'an upload starts over instead of going on', file: HUB, test: 'MINIDUMP: an interrupted upload is shown as unfinished',
    find: 'const stored = dump.complete ? dump.bytes : this.incidents.dumpStored(ticket);', replace: 'const stored = dump.complete ? dump.bytes : 0;' },
  { id: 'bytes are stored out of order', file: HUB, test: 'MINIDUMP: two connections of one upload',
    find: 'this.incidents.appendDump(up.ticket, up.at, data)', replace: 'this.incidents.appendDump(up.ticket, this.incidents.dumpStored(up.ticket), data)' },
  { id: 'the daily limit loses the report', file: HUB, test: 'MINIDUMP: past the daily dump limit',
    find: 'const expected = dump && this.incidents.takesDump() ? dump : null;',
    replace: "const expected = dump && this.incidents.takesDump() ? dump : null;\n      if (dump && !expected) fail('limit', 'too many dumps');" },
  { id: 'the list reads the bytes', file: INCIDENTS, test: 'MINIDUMP: listing reports, opening one',
    find: '    const dump = this.dump(ticket);\n    if (!dump) return { dump_status',
    replace: "    const dump = this.dump(ticket);\n    this.sql.all('SELECT data FROM incident_dump_chunks WHERE ticket = ?', ticket);\n    if (!dump) return { dump_status" },
  { id: 'the migration drops stored dumps', file: INCIDENTS, test: 'MINIDUMP: databases from before dumps',
    find: '    sql.run(`CREATE TABLE IF NOT EXISTS incident_dump_chunks', replace: "    sql.run('DROP TABLE IF EXISTS incident_dump_chunks');\n    sql.run(`CREATE TABLE IF NOT EXISTS incident_dump_chunks" },
].map((defect) => ({ in: TEST, ...defect }));

process.exit(runCounterproofs(DEFECTS) ? 1 : 0);
