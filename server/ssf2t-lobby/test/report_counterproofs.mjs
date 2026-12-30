// Counterproofs of the report system on the Worker and the dashboard (counterproof_runner.mjs).
//   node test/report_counterproofs.mjs
import { runCounterproofs } from './counterproof_runner.mjs';

const FEEDBACK = 'test/report_feedback.test.js';
const PAGE = 'test/admin_bugs.test.js';
const SCOPE = 'test/report_scope.test.js';
const ADMIN = 'test/admin.test.js';
const DASHBOARD = 'test/dashboard.test.js';
const INCIDENTS = 'src/incidents.js';
const ADMIN_PAGE = 'src/admin_page.js';

const DEFECTS = [
  { id: 'the New count follows the filters', file: ADMIN_PAGE, in: PAGE, test: 'WORKER-ADMIN: the New count is every new report',
    find: "bugReports.filter(function (r) { return r.status === 'new'; })", replace: "bugShown().filter(function (r) { return r.status === 'new'; })" },
  { id: 'the Player feedback filter is ignored', file: ADMIN_PAGE, in: PAGE, test: 'WORKER-ADMIN: each filter works alone',
    find: '(!feedback || r.player_feedback === feedback)', replace: '(!feedback || true)' },
  { id: 'a test request never reaches the player', file: INCIDENTS, in: FEEDBACK, test: 'WORKER-ADMIN: a test request reaches the player',
    find: 'if (row.status !== AWAITING_TEST) return {};', replace: 'return {};' },
  { id: 'a 0.4.0 launcher gets a status it does not know', file: INCIDENTS, in: FEEDBACK, test: 'WORKER-ADMIN: a 0.4.0 launcher is told',
    find: "{ status: 'investigating', current_status: row.status }", replace: '{ status: row.status }' },
  { id: 'a positive answer is not recorded', file: INCIDENTS, in: FEEDBACK, test: 'WORKER-ADMIN: a positive answer is stored',
    find: "if (given !== 'pending') return { code: 'already_answered' };", replace: "if (given !== 'pending') return { code: 'already_answered' };\n      if (result === 'fixed') return { state: { ticket: row.ticket, revision, test_feedback: result, test_feedback_at: now } };" },
  { id: 'a negative answer is not recorded', file: INCIDENTS, in: FEEDBACK, test: 'WORKER-ADMIN: a negative answer is stored',
    find: "if (given !== 'pending') return { code: 'already_answered' };", replace: "if (given !== 'pending') return { code: 'already_answered' };\n      if (result === 'not_fixed') return { state: { ticket: row.ticket, revision, test_feedback: result, test_feedback_at: now } };" },
  { id: 'an answer counts for a newer request', file: INCIDENTS, in: FEEDBACK, test: 'WORKER-ADMIN: an answer to an earlier request',
    find: "if (row.status !== AWAITING_TEST || row.status_ms !== revision) return { code: 'stale_request' };",
    replace: "if (row.status !== AWAITING_TEST) return { code: 'stale_request' };\n    revision = row.status_ms;" },
  { id: 'a repeated answer changes the stored one', file: INCIDENTS, in: FEEDBACK, test: 'WORKER-ADMIN: the same answer again changes nothing',
    find: "if (given !== result) {\n      if (given !== 'pending') return", replace: "{\n      if (given !== 'pending' && given !== result) return" },
  { id: 'a contradictory answer replaces the first', file: INCIDENTS, in: FEEDBACK, test: 'WORKER-ADMIN: a contradictory answer is refused',
    find: "if (given !== 'pending') return { code: 'already_answered' };", replace: '' },
  { id: 'a wrong receipt is accepted', file: INCIDENTS, in: FEEDBACK, test: 'WORKER-ADMIN: a wrong receipt and an unknown report',
    find: 'return row && digestsMatch(row.receipt_hash, hash) ? row : null;', replace: 'return row && hash ? row : null;' },
  { id: "another player's report is shown", file: INCIDENTS, in: FEEDBACK, test: 'WORKER-ADMIN: a status request answers only',
    find: 'return row && digestsMatch(row.receipt_hash, hash) ? row : null;', replace: 'return row && hash ? row : null;' },
  { id: 'a report closes itself after a positive answer', file: INCIDENTS, in: FEEDBACK, test: 'WORKER-ADMIN: no answer changes the status',
    find: '    const stored = this.sql.get(\'SELECT * FROM incident_tracking WHERE ticket = ?\', row.ticket);\n    return { state:',
    replace: '    const stored = this.sql.get(\'SELECT * FROM incident_tracking WHERE ticket = ?\', row.ticket);\n    if (result === \'fixed\') this.sql.run("UPDATE incident_tracking SET status = \'closed\' WHERE ticket = ?", row.ticket);\n    return { state:' },
  { id: 'two saves in one millisecond share a revision', file: INCIDENTS, in: FEEDBACK, test: 'WORKER-ADMIN: a revision always moves forward',
    find: 'Math.max(now, current.status_updated_at + 1)', replace: 'now' },
  { id: 'the migration loses the stored tracking', file: INCIDENTS, in: FEEDBACK, test: 'WORKER-ADMIN: a 0.4.0 database gains five columns',
    find: "    const have = new Set(sql.all('PRAGMA", replace: "    if (sql.all('PRAGMA table_info(incident_tracking)').length < 12) sql.run('DELETE FROM incident_tracking');\n    const have = new Set(sql.all('PRAGMA" },
  { id: 'a repeated migration doubles the data', file: INCIDENTS, in: FEEDBACK, test: 'WORKER-ADMIN: the migration runs any number of times',
    find: "    const have = new Set(sql.all('PRAGMA", replace: "    sql.run(\"INSERT INTO incident_tracking (ticket, receipt_hash, submitted_ms, status, status_ms, fixed_version, player_message) SELECT ticket || hex(randomblob(4)), receipt_hash, submitted_ms, status, status_ms, fixed_version, player_message FROM incident_tracking\");\n    const have = new Set(sql.all('PRAGMA" },
  { id: 'the dashboard answers without a token', file: 'src/admin.js', in: PAGE, test: 'WORKER-ADMIN: every report route',
    find: "if (!tokenMatches(request.headers.get('Authorization'), env.SSF2T_DASHBOARD_TOKEN)) {", replace: "if (api.name !== 'incident_log' && !tokenMatches(request.headers.get('Authorization'), env.SSF2T_DASHBOARD_TOKEN)) {" },
  { id: 'a report is deleted without the confirmation', file: ADMIN_PAGE, in: PAGE, test: 'WORKER-ADMIN: a deletion names the report',
    find: "    $('delete-backdrop').hidden = false;\n    $('delete-cancel').focus();", replace: "    $('delete-backdrop').hidden = false;\n    $('delete-cancel').focus();\n    confirmDelete();" },
  { id: 'a deletion leaves the tracking behind', file: INCIDENTS, in: FEEDBACK, test: 'WORKER-ADMIN: deleting a report leaves none',
    find: "      this.sql.run('DELETE FROM incident_tracking WHERE ticket = ?', ticket);\n", replace: '' },
  { id: 'a crash is read from a message that only mentions one', file: INCIDENTS, in: FEEDBACK, test: 'WORKER-ADMIN: a log names its crash',
    find: 'const CRASH_HEADER = /\\[error\\] \\[core\\] \\[t\\d+\\] CRASH REPORT$/;', replace: 'const CRASH_HEADER = /CRASH REPORT/;' },
  { id: 'the local server logs a receipt', file: 'local/server.js', in: FEEDBACK, test: 'WORKER-ADMIN: nothing of a report or an answer',
    find: "new Set(['token', 'receipt', ", replace: "new Set(['token', " },
  { id: 'answers have no limit', file: 'src/hub.js', in: FEEDBACK, test: 'WORKER-ADMIN: answers have a limit of their own',
    find: "this.limitIncidentLookup(att, 'incidentFeedbackAddress');", replace: '' },
  { id: 'the protocol version moves with this feature', file: 'src/protocol.js', in: SCOPE, test: 'WORKER-ADMIN: the online protocol version',
    find: 'export const PROTOCOL = 3;', replace: 'export const PROTOCOL = 4;' },
  { id: 'a fight source is changed by this feature', file: '../../src/netplay/session.cpp', in: SCOPE, test: 'WORKER-ADMIN: fights, rollback and characters',
    find: '#include "netplay/session.h"', replace: '#include "netplay/session.h"\n#include "report_tracker.h"' },
  { id: 'the panel shows another icon', file: 'src/admin_icon.js', in: ADMIN, test: 'WORKER-ADMIN: the icon is the one',
    find: 'fill:#FF8514;', replace: 'fill:#FF0000;' },
  { id: 'the icon is served with styles the page blocks', file: 'src/admin_icon.js', in: ADMIN, test: 'WORKER-ADMIN: the icon is served',
    find: '/ style="([^"]*)"/g', replace: '/ data-none="([^"]*)"/g' },
  { id: 'the summary hides the backend version', file: 'src/hub.js', in: ADMIN, test: 'WORKER-ADMIN: the summary names the protocol',
    find: 'proto: PROTOCOL, backend: WORKER_BUILD };', replace: 'proto: PROTOCOL };' },
  { id: 'a relayed frame writes at once', file: 'src/hub.js', in: ADMIN, test: 'WORKER-ADMIN: forwarded frames and payload',
    find: "this.tally('relay', 'bytes', frame.length);", replace: "this.tally('relay', 'bytes', frame.length);\n    this.metrics.flushDiagnostics();" },
  { id: 'a failed send counts as forwarded', file: 'src/hub.js', in: ADMIN, test: 'WORKER-ADMIN: forwarded frames and payload',
    find: "'peer_unavailable');\n      return;", replace: "'peer_unavailable');\n      this.tally('relay', 'frames');\n      return;" },
  { id: 'every join counts as an accepted invitation', file: 'src/hub.js', in: ADMIN, test: 'WORKER-ADMIN: a match joined without an invitation',
    find: "if (invite) this.tally('activity', 'invites_accepted');", replace: "this.tally('activity', 'invites_accepted');" },
  { id: 'a new test request keeps the earlier answer', file: INCIDENTS, in: FEEDBACK, test: 'WORKER-ADMIN E2E: a report is retested twice',
    find: "return row.feedback_revision === row.status_ms && answered(row) ? row.feedback : 'pending';",
    replace: "return answered(row) ? row.feedback : 'pending';" },
  { id: 'the dashboard shows frames as payload', file: ADMIN_PAGE, in: DASHBOARD, test: 'WORKER-ADMIN: relay usage and friend totals',
    find: "var bytes = tallied(history, 'relay', 'bytes');", replace: "var bytes = tallied(history, 'relay', 'frames');" },
];

process.exit(runCounterproofs(DEFECTS) ? 1 : 0);
