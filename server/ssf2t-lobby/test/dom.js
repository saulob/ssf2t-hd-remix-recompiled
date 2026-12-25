// Runs the dashboard script against a minimal DOM: the page's own HTML ids, its real script and a canned or real admin
// API, so the tests read what it renders. The Bugs list has a geometry, so its scroll position can be followed.
import vm from 'node:vm';

import { handleAdmin } from '../src/admin.js';
import { ADMIN_HTML, ADMIN_JS } from '../src/admin_page.js';
import { adminSource } from '../local/server.js';

export const TOKEN = 'dashboard-token-0123456789';
export const TOKEN_KEY = 'ssf2t-dashboard-token';
export const VIEW_KEY = 'ssf2t-dashboard-tab';

// CSS pixels: the list viewport sits below the filters, the detail below the list.
export const LAYOUT = { listTop: 600, listView: 300, header: 30, row: 30, listOverflowX: 400, detailGap: 40, detailHeight: 1500,
  below: 100, innerHeight: 500, pageOverflowX: 200 };
export const DETAIL_TOP = LAYOUT.listTop + LAYOUT.listView + LAYOUT.detailGap;

const clamp = (value, max) => Math.max(0, Math.min(Number(value) || 0, max));
const clone = (value) => JSON.parse(JSON.stringify(value));

class FakeNode {
  constructor(tag, page) {
    Object.assign(this, { tag, page, children: [], className: '', style: {}, attrs: {}, listeners: {}, hidden: false, title: '', value: '',
      checked: false, disabled: false, own: '', parent: null });
  }

  get textContent() {
    return this.children.length ? this.children.map((c) => c.textContent).join('') : this.own;
  }

  set textContent(value) {
    this.children = [];
    this.own = String(value);
  }

  get firstChild() {
    return this.children[0] ?? null;
  }

  appendChild(child) {
    child.parent = this;
    this.children.push(child);
    return child;
  }

  removeChild(child) {
    this.children = this.children.filter((c) => c !== child);
    child.parent = null;
    if (!this.children.length) this.onEmpty?.();
    return child;
  }

  setAttribute(name, value) {
    this.attrs[name] = value;
  }

  getAttribute(name) {
    return this.attrs[name] ?? null;
  }

  addEventListener(type, fn) {
    (this.listeners[type] ??= []).push(fn);
  }

  fire(type, fields = {}) {
    const event = { target: this, clientX: 0, clientY: 0, defaultPrevented: false, preventDefault() { this.defaultPrevented = true; }, ...fields };
    for (const fn of this.listeners[type] ?? []) fn(event);
    return event;
  }

  click() {
    this.clicked = true;
  }

  focus() {
    this.page.active = this;
  }

  contains(node) {
    return node === this || this.children.some((c) => c.contains(node));
  }

  getBoundingClientRect() {
    const top = this.page.topOf(this);
    return { left: 0, width: 900, top, bottom: top };
  }

  scrollIntoView() {
    if (this === this.page.nodes.get('bug-detail')) this.page.window.scrollTo(this.page.window.scrollX, DETAIL_TOP);
  }

  find(predicate, found = []) {
    if (predicate(this)) found.push(this);
    for (const child of this.children) child.find(predicate, found);
    return found;
  }

  rows() {
    return this.find((n) => n.tag === 'tr').map((tr) => tr.children.map((c) => c.textContent));
  }
}

function pageNodes(page) {
  const nodes = new Map();
  for (const [tag, id, text] of ADMIN_HTML.matchAll(/<[a-z0-9]+[^>]*\sid="([^"]+)"[^>]*>([^<]*)/g)) {
    const node = new FakeNode(/^<([a-z0-9]+)/.exec(tag)[1], page);
    node.own = text.trim();
    node.hidden = /\shidden[\s>]/.test(tag);
    node.className = /\sclass="([^"]*)"/.exec(tag)?.[1] ?? '';
    for (const [, name, value] of tag.matchAll(/\s(aria-[a-z]+)="([^"]*)"/g)) node.attrs[name] = value;
    nodes.set(id, node);
  }
  return nodes;
}

function layOut(page) {
  const list = page.nodes.get('bug-list-scroll');
  const table = page.nodes.get('bug-list');
  const rowCount = () => table.children.find((c) => c.tag === 'tbody')?.children.length ?? 0;
  const pageHeight = () => DETAIL_TOP + (page.nodes.get('bug-detail').hidden ? 0 : LAYOUT.detailHeight) + LAYOUT.below;
  page.window = {
    innerWidth: 1200,
    innerHeight: LAYOUT.innerHeight,
    rawX: 0,
    rawY: 0,
    get scrollX() { return clamp(this.rawX, LAYOUT.pageOverflowX); },
    get scrollY() { return clamp(this.rawY, pageHeight() - LAYOUT.innerHeight); },
    scrollTo(x, y) {
      this.rawX = clamp(x, LAYOUT.pageOverflowX);
      this.rawY = clamp(y, pageHeight() - LAYOUT.innerHeight);
    },
  };
  let top = 0;
  let left = 0;
  const most = () => LAYOUT.header + rowCount() * LAYOUT.row - LAYOUT.listView;
  Object.defineProperty(list, 'scrollTop', { get: () => clamp(top, most()), set: (v) => { top = clamp(v, most()); } });
  Object.defineProperty(list, 'scrollLeft', { get: () => clamp(left, LAYOUT.listOverflowX), set: (v) => { left = clamp(v, LAYOUT.listOverflowX); } });
  // A browser that lays out the emptied table moves the list to the top.
  table.onEmpty = () => { top = 0; left = 0; };
  page.list = list;
  page.topOf = (node) => {
    const listTop = LAYOUT.listTop - page.window.scrollY;
    if (node === list) return listTop;
    if (node.tag === 'tr' && node.parent?.tag === 'tbody' && node.parent.parent === table) {
      return listTop + LAYOUT.header + node.parent.children.indexOf(node) * LAYOUT.row - list.scrollTop;
    }
    return 0;
  };
}

// The page before anyone signs in. `answer(path, options)` returns a Response-like object.
export function runPage({ answer, stored = {}, range = '30', recent = '20', clipboard = true }) {
  const page = { active: null, requests: [], sent: [], blobs: [], links: [], copied: [], listeners: {}, store: new Map(Object.entries(stored)) };
  page.nodes = pageNodes(page);
  layOut(page);
  page.nodes.get('range').value = range;
  page.nodes.get('recent-limit').value = recent;
  page.cards = [...ADMIN_HTML.matchAll(/<div class="card"[^>]* data-help="([^"]*)"/g)].map(([, help]) => {
    const card = new FakeNode('div', page);
    card.attrs['data-help'] = help;
    return card;
  });
  const sandbox = {
    document: {
      hidden: false,
      get activeElement() { return page.active; },
      getElementById: (id) => page.nodes.get(id) ?? null,
      createElement: (tag) => {
        const node = new FakeNode(tag, page);
        if (tag === 'a') page.links.push(node);
        return node;
      },
      createElementNS: (ns, tag) => new FakeNode(tag, page),
      createTextNode: (text) => Object.assign(new FakeNode('#text', page), { own: String(text) }),
      querySelectorAll: () => page.cards,
      addEventListener: (type, fn) => { (page.listeners[type] ??= []).push(fn); },
    },
    window: page.window,
    navigator: clipboard ? { clipboard: { writeText: async (text) => { page.copied.push(text); } } } : {},
    sessionStorage: { getItem: (key) => page.store.get(key) ?? null, setItem: (key, value) => { page.store.set(key, String(value)); },
      removeItem: (key) => { page.store.delete(key); } },
    URL: { createObjectURL: (blob) => { page.blobs.push(blob); return 'blob:test'; }, revokeObjectURL() {} },
    setInterval: () => 1,
    clearInterval() {},
    setTimeout: () => 1,
    fetch: async (path, options) => {
      page.requests.push(path);
      page.sent.push({ path, method: options.method, body: options.body, authorization: options.headers.Authorization });
      return answer(path, options);
    },
    encodeURIComponent, Intl, Math, Date, Number, JSON, Promise, Error,
  };
  vm.runInNewContext(ADMIN_JS, sandbox);
  page.get = (id) => page.nodes.get(id);
  page.text = (id) => page.nodes.get(id).textContent;
  page.rows = (id) => page.nodes.get(id).rows();
  page.all = () => [...page.nodes.values()].map((n) => n.textContent).join('\n');
  page.key = (key) => {
    const event = { key, defaultPrevented: false, preventDefault() { this.defaultPrevented = true; } };
    for (const fn of page.listeners.keydown ?? []) fn(event);
    return event;
  };
  page.settle = async () => {
    for (let i = 0; i < 15; i++) await new Promise((resolve) => setImmediate(resolve));
  };
  page.signIn = async (token = TOKEN) => {
    page.nodes.get('token').value = token;
    page.nodes.get('login').fire('submit');
    await page.settle();
  };
  return page;
}

export async function openDashboard({ summary, history, historyFor, range, recent }) {
  const page = runPage({ range, recent, answer: async (path) => {
    const body = path.startsWith('/admin/api/summary') ? summary : (historyFor ? historyFor(path) : history);
    return { status: 200, ok: true, json: async () => clone(body) };
  } });
  await page.signIn();
  return page;
}

export const adminRequest = (env, path, { method = 'GET', body, token = TOKEN } = {}) => handleAdmin(
  new Request(`https://ssf2t-lobby.example${path}`, { method, headers: token ? { Authorization: `Bearer ${token}` } : {},
    body: body === undefined ? undefined : JSON.stringify(body) }), { SSF2T_DASHBOARD_TOKEN: TOKEN }, adminSource(env.hub));

// The page over the real admin API of a test hub. `route(path, options)` may answer a request instead.
export async function adminPage(env, { stored = { [TOKEN_KEY]: TOKEN }, route = () => null, clipboard } = {}) {
  const page = runPage({ stored, clipboard, answer: async (path, options) => await route(path, options) ??
    handleAdmin(new Request(`https://ssf2t-lobby.example${path}`, { method: options.method, body: options.body, headers: options.headers }),
      { SSF2T_DASHBOARD_TOKEN: TOKEN }, adminSource(env.hub)) });
  await page.settle();
  return page;
}

export async function bugsPage(env, options) {
  const page = await adminPage(env, options);
  page.get('tab-bugs').fire('click');
  await page.settle();
  return page;
}
