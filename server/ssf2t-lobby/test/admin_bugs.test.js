// WORKER-ADMIN: the Bugs tab over the real admin API: list, filters, badges, New count, details, status, deletion, session
// menu and the return to the exact place in the list.
import assert from 'node:assert/strict';
import { test } from 'node:test';

import { ADMIN_CSS, ADMIN_HTML, ADMIN_JS } from '../src/admin_page.js';
import { INCIDENT_STATUSES } from '../src/incidents.js';
import { DETAIL_TOP, LAYOUT, TOKEN, TOKEN_KEY, VIEW_KEY, adminPage, adminRequest, bugsPage } from './dom.js';
import { makeHub } from './harness.js';

const HOUR = 3600 * 1000;
const TARGET = 'SSF2-SWYMQ3';
const ALPHABET = 'ABCDEFGHJKLMNPQRSTUVWXYZ23456789';
const ticketAt = (row) => `SSF2-NAV${ALPHABET[row >> 5]}${ALPHABET[row & 31]}${ALPHABET[(row * 7) & 31]}`;

const report = (fields = {}) => ({
  description: 'The game froze on the character select screen.',
  launcher_version: '0.4.0',
  guest: 'tu023',
  platform: 'Windows',
  operating_system: 'Windows 11 (build 26200)',
  runtime: 'ReXGlue SDK 0.15.0',
  log_file: 'ssf2t_hd_remix_042.log',
  log_clipped: 'no',
  log_text: 'Guest memory arena mapped\n',
  ...fields,
});

function store(env, ticket, fields, ms) {
  env.hub.incidents.file(report(fields), ticket, 'a', 'b', ms);
  env.hub.incidents.track(ticket, 'a'.repeat(64), ms);
}

// Reports one hour apart, newest first in the list; TARGET is the eighth row.
function seeded(count = 20, targetRow = 7) {
  const env = makeHub();
  const tickets = [];
  for (let row = count - 1; row >= 0; row--) {
    tickets[row] = row === targetRow ? TARGET : ticketAt(row);
    store(env, tickets[row], { description: `Report on row ${row}`, launcher_version: row % 2 ? '0.4.0' : '0.3.1',
      guest: row % 4 < 2 ? 'base013' : 'tu023' }, env.clock.now + (count - row) * HOUR);
  }
  env.clock.now += (count + 1) * HOUR;
  return { env, tickets };
}

const rows = (page) => page.get('bug-list').find((n) => n.tag === 'tbody')[0]?.children ?? [];
const shown = (page) => rows(page).map((row) => row.children[0].textContent);
const rowOf = (page, ticket) => rows(page).find((row) => row.children[0].textContent === ticket);
const buttonOf = (page, ticket) => rowOf(page, ticket).children[0].children[0];
const setStatus = (env, ticket, status, message = '', version = '') => env.hub.setIncidentStatus(ticket,
  { status, fixed_version: version, player_message: message });
const newCount = (page) => [page.text('bug-new-count'), page.get('bug-new-count').className];

function answer(env, ticket, result, extra = {}) {
  const revision = env.hub.incidents.status(ticket).status_updated_at;
  const given = env.hub.incidents.answer({ claim: { ticket, receipt: 'a'.repeat(64) }, revision, result, launcher_version: '0.4.1',
    game_build: 'tu023', ...extra }, env.clock.now);
  assert.equal(given.code, undefined);
}

function choose(page, id, value) {
  page.get(id).value = value;
  page.get(id).fire('change');
}

async function open(page, ticket = TARGET) {
  buttonOf(page, ticket).fire('click');
  await page.settle();
}

async function save(page, fields) {
  for (const [id, value] of Object.entries(fields)) page.get(id).value = value;
  page.get('bug-status').fire('change');
  page.get('bug-status-save').fire('click');
  await page.settle();
}

function scrollToMiddle(page) {
  page.window.scrollTo(40, 350);
  page.list.scrollTop = 150;
  page.list.scrollLeft = 120;
}

const place = (page, ticket = TARGET) => ({ pageX: page.window.scrollX, pageY: page.window.scrollY, listTop: page.list.scrollTop,
  listLeft: page.list.scrollLeft, row: rowOf(page, ticket).getBoundingClientRect().top });

test('WORKER-ADMIN: the list has the eight columns, one anchored row per report and badges for status and feedback', async () => {
  const { env, tickets } = seeded();
  setStatus(env, tickets[2], 'awaiting_player_test', 'Try 0.4.1');
  const page = await bugsPage(env);
  assert.deepEqual(page.rows('bug-list')[0], ['Report ID', 'Status', 'Player feedback', 'Submitted', 'Launcher', 'Game build',
    'Operating system', 'Description']);
  assert.deepEqual(shown(page), tickets);
  for (const row of rows(page)) assert.equal(row.id, `report-${row.children[0].textContent}`);
  const target = rowOf(page, TARGET).children;
  assert.equal(target[1].children[0].className, 'badge status-badge new');
  assert.equal(target[1].textContent, 'New');
  assert.equal(target[2].textContent, '–');
  assert.equal(target[5].textContent, 'Title Update #1 · 0.0.2.3');
  assert.equal(rowOf(page, tickets[0]).children[5].textContent, 'Original · 0.0.1.3');
  const waiting = rowOf(page, tickets[2]).children;
  assert.equal(waiting[1].children[0].className, 'badge status-badge awaiting_player_test');
  assert.equal(waiting[1].textContent, 'Awaiting player test');
  assert.equal(waiting[2].children[0].className, 'badge feedback-badge pending');
  assert.equal(waiting[2].textContent, 'Awaiting response');
});

test('WORKER-ADMIN: every status and answer has a badge tone in the light theme and both dark ones, and an explanation', async () => {
  for (const status of INCIDENT_STATUSES) assert.ok(ADMIN_CSS.includes(`.status-badge.${status}`), status);
  for (const feedback of ['pending', 'fixed', 'not_fixed']) assert.ok(ADMIN_CSS.includes(`.feedback-badge.${feedback}::before`), feedback);
  for (const tone of ['--tone-warn', '--tone-wait', '--row-hover']) assert.equal(ADMIN_CSS.split(`${tone}:`).length - 1, 3, tone);
  assert.match(ADMIN_CSS, /#bug-list thead th \{ position: sticky; top: 0;/);
  const { env } = seeded();
  const page = await bugsPage(env);
  await open(page);
  const seen = new Set();
  for (const status of INCIDENT_STATUSES) {
    choose(page, 'bug-status', status);
    assert.ok(page.text('bug-status-meaning').length > 20, status);
    seen.add(page.text('bug-status-meaning'));
    assert.equal(page.get('bug-fixed-field').hidden, status !== 'fixed', status);
  }
  assert.equal(seen.size, INCIDENT_STATUSES.length);
});

test('WORKER-ADMIN: the New count is every new report, whatever the filters show, and follows load, status and deletion', async () => {
  const { env, tickets } = seeded(6, 1);
  setStatus(env, tickets[0], 'closed');
  const page = await adminPage(env);
  assert.deepEqual(newCount(page), ['–', 'tab-count']);
  page.get('tab-bugs').fire('click');
  await page.settle();
  assert.deepEqual(newCount(page), ['5', 'tab-count active']);
  assert.equal(page.get('bug-new-count').title, '5 reports with status New');
  choose(page, 'bug-status-filter', 'closed');
  assert.deepEqual(shown(page), [tickets[0]]);
  assert.equal(page.text('bug-new-count'), '5');
  choose(page, 'bug-status-filter', '');
  await open(page);
  await save(page, { 'bug-status': 'investigating' });
  assert.equal(page.text('bug-new-count'), '4');
  await open(page, tickets[3]);
  page.get('bug-delete').fire('click');
  page.get('delete-confirm').fire('click');
  await page.settle();
  assert.equal(page.text('bug-new-count'), '3');
  for (const ticket of tickets.filter((t) => env.hub.incidentForAdmin(t)?.status === 'new')) setStatus(env, ticket, 'closed');
  page.get('bug-refresh').fire('click');
  await page.settle();
  assert.deepEqual(newCount(page), ['0', 'tab-count']);
});

test('WORKER-ADMIN: each filter works alone', async () => {
  const { env, tickets } = seeded(8, 7);
  setStatus(env, tickets[1], 'awaiting_player_test', 'a');
  setStatus(env, tickets[2], 'awaiting_player_test', 'b');
  setStatus(env, tickets[3], 'awaiting_player_test', 'c');
  answer(env, tickets[2], 'fixed');
  answer(env, tickets[3], 'not_fixed');
  const page = await bugsPage(env);
  const only = (id, value, expected) => {
    choose(page, id, value);
    assert.deepEqual(shown(page), expected, `${id}=${value}`);
    choose(page, id, '');
    assert.equal(shown(page).length, 8, `${id} cleared`);
  };
  only('bug-version', '0.4.0', [1, 3, 5, 7].map((i) => tickets[i]));
  only('bug-build', 'base013', [0, 1, 4, 5].map((i) => tickets[i]));
  only('bug-status-filter', 'awaiting_player_test', [1, 2, 3].map((i) => tickets[i]));
  only('bug-feedback-filter', 'pending', [tickets[1]]);
  only('bug-feedback-filter', 'fixed', [tickets[2]]);
  only('bug-feedback-filter', 'not_fixed', [tickets[3]]);
  const day = new Intl.DateTimeFormat('en-CA', { timeZone: 'America/Sao_Paulo' });
  const stamps = env.hub.incidentList().incidents;
  const first = day.format(stamps[0].ms);
  only('bug-day', first, stamps.filter((r) => day.format(r.ms) === first).map((r) => r.ticket));
  only('bug-day', '2001-01-01', []);
  assert.deepEqual(page.get('bug-build').children.map((o) => [o.value, o.textContent]), [['', 'All'], ['base013', 'Original · 0.0.1.3'],
    ['tu023', 'Title Update #1 · 0.0.2.3']]);
});

test('WORKER-ADMIN: filters combine, name an empty result and survive a refresh', async () => {
  const { env, tickets } = seeded();
  setStatus(env, tickets[3], 'investigating');
  const page = await bugsPage(env);
  choose(page, 'bug-version', '0.4.0');
  choose(page, 'bug-status-filter', 'investigating');
  assert.deepEqual(shown(page), [tickets[3]]);
  assert.equal(page.text('bug-count'), '1 of 20 reports');
  page.get('bug-refresh').fire('click');
  await page.settle();
  assert.equal(page.get('bug-version').value, '0.4.0');
  assert.deepEqual(shown(page), [tickets[3]]);
  choose(page, 'bug-version', '0.3.1');
  assert.deepEqual(shown(page), []);
  assert.equal(page.text('bug-empty'), 'No reports match the current filters.');
  assert.equal(page.get('bug-empty').hidden, false);
});

test('WORKER-ADMIN: without reports the tab says so, and a failed load names the failure', async () => {
  const page = await bugsPage(makeHub());
  assert.equal(page.text('bug-empty'), 'No bug reports yet.');
  assert.equal(page.list.hidden, true);
  assert.deepEqual(newCount(page), ['0', 'tab-count']);
  const failing = await bugsPage(makeHub(), { route: (path) => (path.startsWith('/admin/api/incidents')
    ? new Response('{}', { status: 502 }) : null) });
  assert.equal(failing.text('bug-count'), 'The service answered 502.');
});

test('WORKER-ADMIN: opening a report shows its details, focuses its title and leaves the list where it was', async () => {
  const { env } = seeded();
  const page = await bugsPage(env);
  scrollToMiddle(page);
  await open(page);
  assert.equal(page.get('bug-detail').hidden, false);
  assert.equal(page.text('bug-title'), TARGET);
  assert.equal(page.text('bug-text'), 'Report on row 7');
  assert.equal(page.window.scrollY, DETAIL_TOP);
  assert.equal(page.active, page.get('bug-title'));
  assert.equal(page.get('bug-back').href, `#report-${TARGET}`);
  assert.deepEqual([page.list.scrollTop, page.list.scrollLeft], [150, 120]);
  assert.equal(rowOf(page, TARGET).className, 'selected');
  const facts = page.text('bug-facts');
  for (const fact of ['0.4.0', 'Windows', 'Windows 11 (build 26200)', 'ReXGlue SDK 0.15.0', 'ssf2t_hd_remix_042.log', 'No crash report in the sent log']) {
    assert.ok(facts.includes(fact), fact);
  }
});

test('WORKER-ADMIN: a log that ends in a crash report names the crash in the details', async () => {
  const env = makeHub();
  const line = '[2026-12-20 10:00:00.000] [error] [core] [t77] ';
  store(env, TARGET, { log_text: `started\n${line}====\n${line}CRASH REPORT\n${line}====\n${line}Exception code: 0xC0000005 (ACCESS_VIOLATION)\n` },
    env.clock.now);
  const page = await bugsPage(env);
  await open(page);
  assert.match(page.text('bug-facts'), /Session endCrash: Exception code: 0xC0000005 \(ACCESS_VIOLATION\)/);
});

test('WORKER-ADMIN: every way back returns to the same row, list offsets and page offsets, asking the service nothing', async () => {
  for (const id of ['bug-back', 'bug-back-end', 'bug-close']) {
    const { env } = seeded();
    const page = await bugsPage(env);
    choose(page, 'bug-status-filter', 'new');
    scrollToMiddle(page);
    const before = place(page);
    await open(page);
    const asked = page.requests.length;
    assert.equal(page.get(id).fire('click').defaultPrevented, true);
    assert.equal(page.get('bug-detail').hidden, true);
    assert.deepEqual(place(page), before, id);
    assert.equal(page.active, buttonOf(page, TARGET), id);
    assert.equal(page.requests.length, asked);
    assert.equal(page.get('bug-status-filter').value, 'new');
    assert.equal(rows(page).filter((r) => r.className === 'selected').length, 0);
  }
});

test('WORKER-ADMIN: newer reports after a refresh do not move the row the player returns to', async () => {
  const { env } = seeded();
  const page = await bugsPage(env);
  scrollToMiddle(page);
  const before = place(page);
  await open(page);
  for (let i = 0; i < 3; i++) store(env, `SSF2-NEW${ALPHABET[i]}22`, {}, env.clock.now + i);
  page.get('bug-refresh').fire('click');
  await page.settle();
  page.get('bug-back').fire('click');
  assert.equal(place(page).row, before.row);
  assert.equal(page.list.scrollTop, 150 + 3 * LAYOUT.row);
});

test('WORKER-ADMIN: a report that left the list is named and no other row takes the focus', async () => {
  const { env } = seeded();
  const page = await bugsPage(env);
  choose(page, 'bug-status-filter', 'new');
  scrollToMiddle(page);
  await open(page);
  await save(page, { 'bug-status': 'fixed', 'bug-fixed': '0.4.1' });
  page.get('bug-back').fire('click');
  assert.equal(page.text('bug-list-note'), `${TARGET} no longer matches the current filters.`);
  assert.equal(page.active, page.list);
  assert.deepEqual([page.window.scrollY, page.list.scrollTop], [350, 150]);
  choose(page, 'bug-status-filter', '');
  await open(page);
  env.hub.deleteIncident(TARGET);
  page.get('bug-refresh').fire('click');
  await page.settle();
  page.get('bug-back').fire('click');
  assert.equal(page.text('bug-list-note'), `${TARGET} is no longer in the report list.`);
});

test('WORKER-ADMIN: Download log saves the stored log under its safe name with the token in the header, and Copy log copies it', async () => {
  const { env } = seeded();
  const page = await bugsPage(env);
  await open(page);
  page.get('bug-download').fire('click');
  await page.settle();
  const asked = page.sent.at(-1);
  assert.equal(asked.path, `/admin/api/incidents/${TARGET}/log`);
  assert.equal(asked.authorization, `Bearer ${TOKEN}`);
  assert.equal(page.links.at(-1).download, `${TARGET}-ssf2t_hd_remix_042.log`);
  assert.equal(page.links.at(-1).clicked, true);
  assert.equal(await page.blobs[0].text(), report().log_text);
  page.get('bug-copy').fire('click');
  await page.settle();
  assert.deepEqual(page.copied, [report().log_text]);
  assert.equal(page.text('bug-note'), 'Log copied.');
  const plain = await bugsPage(env, { clipboard: false });
  await open(plain);
  plain.get('bug-copy').fire('click');
  assert.equal(plain.text('bug-note'), 'Copying is not available in this browser.');
});

test('WORKER-ADMIN: a status and a message are saved once, apart from each other, and a refused save keeps the text', async () => {
  const { env } = seeded();
  const page = await bugsPage(env);
  await open(page);
  page.get('bug-status').value = 'investigating';
  page.get('bug-message').value = 'Looking at it';
  page.get('bug-status-save').fire('click');
  page.get('bug-status-save').fire('click');
  assert.equal(page.get('bug-status-save').disabled, true);
  await page.settle();
  const saves = page.sent.filter((r) => r.method === 'POST');
  assert.equal(saves.length, 1);
  assert.deepEqual(JSON.parse(saves[0].body), { status: 'investigating', fixed_version: '', player_message: 'Looking at it' });
  assert.equal(page.text('bug-status-note'), 'Saved.');
  assert.equal(page.get('bug-status-save').disabled, false);
  await save(page, { 'bug-message': 'Found the cause' });
  assert.equal(env.hub.incidents.status(TARGET).status, 'investigating');
  assert.equal(env.hub.incidents.status(TARGET).player_message, 'Found the cause');
  await save(page, { 'bug-status': 'fixed', 'bug-fixed': 'not a version' });
  assert.match(page.text('bug-status-note'), /Could not save the status/);
  assert.equal(page.get('bug-message').value, 'Found the cause');
  assert.equal(env.hub.incidents.status(TARGET).status, 'investigating');
});

test('WORKER-ADMIN: the answer of the player is shown with its request, and a new request shows it as an earlier one', async () => {
  const { env } = seeded();
  const page = await bugsPage(env);
  await open(page);
  assert.equal(page.get('bug-feedback').hidden, true);
  await save(page, { 'bug-status': 'awaiting_player_test', 'bug-message': 'Please test 0.4.1' });
  assert.equal(page.text('bug-feedback-state'), 'Awaiting response');
  const revision = env.hub.incidents.status(TARGET).status_updated_at;
  answer(env, TARGET, 'not_fixed');
  page.get('bug-close').fire('click');
  await open(page);
  assert.equal(page.text('bug-feedback-state'), 'Still happening');
  assert.match(page.text('bug-feedback-facts'), /ResponseStill happening.*0\.4\.1.*Title Update #1/);
  await save(page, { 'bug-message': 'Please test 0.4.2' });
  assert.equal(page.text('bug-feedback-state'), 'Awaiting response');
  assert.match(page.text('bug-feedback-facts'), new RegExp(`Last response \\(earlier request\\)Still happeningAnswered revision${revision}`));
  assert.equal(rowOf(page, TARGET).children[2].textContent, 'Awaiting response');
  await save(page, { 'bug-status': 'closed' });
  assert.equal(page.text('bug-feedback-state'), 'No test request open');
  assert.equal(rowOf(page, TARGET).children[2].textContent, '–');
});

test('WORKER-ADMIN: a deletion names the report, is cancelled by Cancel, Escape and the backdrop, and keeps the focus inside', async () => {
  const { env } = seeded();
  const page = await bugsPage(env);
  await open(page);
  const backdrop = page.get('delete-backdrop');
  const cancels = [() => page.get('delete-cancel').fire('click'), () => page.key('Escape'), () => backdrop.fire('click')];
  for (const cancel of cancels) {
    page.get('bug-delete').fire('click');
    assert.equal(backdrop.hidden, false);
    assert.equal(page.text('delete-title'), `Delete ${TARGET} permanently?`);
    assert.equal(page.active, page.get('delete-cancel'));
    assert.equal(page.key('Tab').defaultPrevented, true);
    assert.equal(page.active, page.get('delete-confirm'));
    page.key('Tab');
    assert.equal(page.active, page.get('delete-cancel'));
    cancel();
    assert.equal(backdrop.hidden, true);
  }
  await page.settle();
  assert.ok(page.sent.every((r) => r.method === 'GET'));
  assert.ok(env.hub.incidentForAdmin(TARGET));
});

test('WORKER-ADMIN: a confirmed deletion updates the list and the count and returns to the saved place; a failure keeps the report', async () => {
  const { env } = seeded();
  let failing = true;
  const page = await bugsPage(env, { route: (path, options) => (options.method === 'DELETE' && failing ? new Response('{}', { status: 502 }) : null) });
  scrollToMiddle(page);
  await open(page);
  page.get('bug-delete').fire('click');
  page.get('delete-confirm').fire('click');
  await page.settle();
  assert.equal(page.text('delete-error'), 'Could not delete the report. Try again.');
  assert.equal(page.get('delete-backdrop').hidden, false);
  assert.ok(env.hub.incidentForAdmin(TARGET));
  failing = false;
  page.get('delete-confirm').fire('click');
  page.get('delete-confirm').fire('click');
  await page.settle();
  assert.equal(page.sent.filter((r) => r.method === 'DELETE').length, 2);
  assert.equal(env.hub.incidentForAdmin(TARGET), null);
  assert.equal(page.get('delete-backdrop').hidden, true);
  assert.equal(page.get('bug-detail').hidden, true);
  assert.ok(!shown(page).includes(TARGET));
  assert.equal(page.text('bug-count'), `${TARGET} deleted. 19 reports`);
  assert.deepEqual([page.window.scrollX, page.window.scrollY, page.list.scrollTop, page.list.scrollLeft], [40, 350, 150, 120]);
  assert.ok(!ADMIN_HTML.includes('Delete all'));
});

test('WORKER-ADMIN: the session menu opens from the keyboard, closes with Escape and a click outside, and signs out clean', async () => {
  const { env } = seeded();
  const page = await bugsPage(env);
  const menu = page.get('session-menu');
  assert.equal(page.get('session').hidden, false);
  page.get('menu-button').fire('click');
  assert.equal(menu.hidden, false);
  assert.equal(page.get('menu-button').attrs['aria-expanded'], 'true');
  assert.equal(page.active, page.get('signout'));
  assert.match(page.text('session-state'), /kept for this tab only/);
  page.key('Escape');
  assert.equal(menu.hidden, true);
  assert.equal(page.active, page.get('menu-button'));
  page.get('menu-button').fire('click');
  for (const fn of page.listeners.click) fn({ target: page.get('main') });
  assert.equal(menu.hidden, true);

  assert.equal(page.store.get(VIEW_KEY), 'bugs');
  await open(page);
  page.get('signout').fire('click');
  assert.equal(page.get('dash').hidden, true);
  assert.equal(page.get('login').hidden, false);
  assert.equal(page.get('session').hidden, true);
  assert.equal(page.get('bug-detail').hidden, true);
  assert.equal(page.text('bug-new-count'), '–');
  assert.equal(page.store.size, 0);
  await page.signIn();
  assert.equal(page.get('view-dashboard').hidden, false);
  assert.match(page.text('session-state'), /held in memory only/);
  assert.equal(page.store.size, 0, 'a token not kept leaves nothing in the tab');
});

test('WORKER-ADMIN: a refused token signs out from every action', async () => {
  const { env } = seeded();
  const refused = await adminPage(env, { stored: { [TOKEN_KEY]: 'a-token-that-is-not-the-one' } });
  assert.equal(refused.get('login').hidden, false);
  assert.equal(refused.text('login-error'), 'The token was not accepted.');
  let revoked = false;
  const page = await bugsPage(env, { route: () => (revoked ? new Response('{}', { status: 401 }) : null) });
  await open(page);
  page.get('bug-delete').fire('click');
  revoked = true;
  page.get('delete-confirm').fire('click');
  await page.settle();
  assert.equal(page.get('login').hidden, false);
  assert.equal(page.get('delete-backdrop').hidden, true);
  assert.ok(env.hub.incidentForAdmin(TARGET));
});

test('WORKER-ADMIN: the Bugs tab is wide, the Dashboard is not, and each asks only for its own data', async () => {
  const { env } = seeded();
  const page = await adminPage(env);
  assert.deepEqual(page.requests.sort(), ['/admin/api/history?days=30&recent=20', '/admin/api/summary']);
  page.get('tab-bugs').fire('click');
  await page.settle();
  assert.equal(page.get('main').className, 'wide');
  assert.equal(page.requests.length, 3);
  page.get('tab-dashboard').fire('click');
  await page.settle();
  assert.equal(page.get('main').className, '');
  const again = await adminPage(env, { stored: { [TOKEN_KEY]: TOKEN, [VIEW_KEY]: 'bugs' } });
  assert.equal(again.get('view-bugs').hidden, false);
  assert.deepEqual(again.requests, ['/admin/api/incidents']);
});

test('WORKER-ADMIN: overview cards explain themselves on hover and keyboard focus', async () => {
  const page = await adminPage(makeHub());
  assert.equal(page.cards.length, 18);
  const [card] = page.cards;
  card.fire('focus');
  assert.equal(page.get('tip').hidden, false);
  assert.match(page.text('tip'), /Players connected to the online service right now/);
  card.fire('blur');
  assert.equal(page.get('tip').hidden, true);
  card.fire('mousemove');
  assert.equal(page.get('tip').hidden, false);
  card.fire('mouseleave');
  assert.equal(page.get('tip').hidden, true);
  assert.equal([...ADMIN_HTML.matchAll(/data-help="[^"]+"/g)].length, [...ADMIN_HTML.matchAll(/tabindex="0" data-help=/g)].length);
});

test('WORKER-ADMIN: the period comparison sets the range against the days before it', async () => {
  const env = makeHub();
  const today = env.hub.metricsHistory(1).last;
  const before = new Date(Date.parse(`${today}T12:00:00Z`) - 8 * 24 * HOUR).toISOString().slice(0, 10);
  const put = (day, sessions, peak) => env.host.sql.run(`INSERT INTO metrics_daily (day, sessions, peak_online) VALUES (?, ?, ?)
    ON CONFLICT(day) DO UPDATE SET sessions = excluded.sessions, peak_online = excluded.peak_online`, day, sessions, peak);
  put(today, 30, 5);
  put(before, 20, 10);
  env.host.sql.run("INSERT INTO metrics_daily_dimensions (day, dimension, value, count) VALUES (?, 'transport', 'direct', 4)", before);
  const { comparison } = env.hub.metricsHistory(7);
  assert.deepEqual(comparison.sessions, { current: 30, previous: 20, change: 50 });
  assert.deepEqual(comparison.peak_online, { current: 5, previous: 10, change: -50 });
  assert.deepEqual(comparison.direct_matches, { current: 0, previous: 4, change: -100 });
  assert.deepEqual(comparison.fights_started, { current: 0, previous: 0, change: null });

  const page = await adminPage(env);
  page.get('range').value = '7';
  page.get('range').fire('change');
  await page.settle();
  const line = (name) => page.rows('compare').find((r) => r[0] === name);
  assert.deepEqual(line('Sessions'), ['Sessions', '30', '20', '+10 (+50%)']);
  assert.deepEqual(line('Peak online'), ['Peak online', '5', '10', '-5 (-50%)']);
  assert.deepEqual(line('Fights started'), ['Fights started', '0', '0', '-']);
  assert.equal(page.text('r-sessions-delta'), 'Previous period 20 · +50%');
  assert.match(page.text('compare-note'), new RegExp(`to ${today} compared with .* to `));
});

test('WORKER-ADMIN: the page keeps no secret outside its tab and takes nothing from another host', async () => {
  assert.ok(!/location\.|history\.(push|replace)State|localStorage|document\.cookie|innerHTML|outerHTML|insertAdjacentHTML|eval\(/.test(ADMIN_JS));
  assert.equal([...ADMIN_JS.matchAll(/fetch\(/g)].length, 1);
  assert.ok(!/https?:\/\/(?!www\.w3\.org)/.test(ADMIN_HTML + ADMIN_CSS + ADMIN_JS));
  assert.ok(!/alienation|CUSA/i.test(ADMIN_HTML + ADMIN_CSS + ADMIN_JS));
  const { env } = seeded();
  const page = await bugsPage(env);
  await open(page);
  await save(page, { 'bug-message': 'private note to the player' });
  assert.deepEqual([...page.store.keys()].sort(), [VIEW_KEY, TOKEN_KEY].sort());
  assert.ok(page.requests.every((path) => !path.includes(TOKEN) && !path.includes('private')));
});

test('WORKER-ADMIN: every report route, deletion included, needs the token and a well-formed id', async () => {
  const { env } = seeded();
  const base = `/admin/api/incidents/${TARGET}`;
  for (const [path, method] of [['/admin/api/incidents', 'GET'], [base, 'GET'], [`${base}/log`, 'GET'], [base, 'DELETE'], [`${base}/status`, 'POST']]) {
    for (const token of ['', 'wrong-token-wrong-token-wrong', `${TOKEN}x`]) {
      const response = await adminRequest(env, path, { method, token, body: method === 'POST' ? { status: 'closed' } : undefined });
      assert.equal(response.status, 401, `${method} ${path}`);
      assert.ok(!(await response.text()).includes('Report on row'));
    }
  }
  assert.ok(env.hub.incidentForAdmin(TARGET));
  assert.equal((await adminRequest(env, '/admin/api/incidents/nope', { method: 'DELETE' })).status, 400);
  assert.equal((await adminRequest(env, '/admin/api/incidents/SSF2-AAAAAA', { method: 'DELETE' })).status, 404);
  assert.equal((await adminRequest(env, '/admin/api/incidents', { method: 'DELETE' })).status, 405);
  assert.equal((await adminRequest(env, base, { method: 'PUT', body: {} })).headers.get('Allow'), 'GET, DELETE');
  assert.deepEqual(await (await adminRequest(env, base, { method: 'DELETE' })).json(), { deleted: TARGET });
  assert.equal((await adminRequest(env, base)).status, 404);
});
