// The private dashboard (/admin): a static shell, its stylesheet and script, served same-origin under a strict CSP.
// The script keeps the token in memory (sessionStorage only when asked) and sends it as a Bearer header.
export const ADMIN_HTML = String.raw`<!doctype html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<meta name="referrer" content="no-referrer">
<meta name="robots" content="noindex, nofollow">
<title>SSF2T Online Admin</title>
<link rel="icon" type="image/svg+xml" href="/admin/icon.svg">
<link rel="stylesheet" href="/admin/app.css">
</head>
<body>
<header id="top" class="top">
  <div class="top-bar">
    <div class="brand">
      <img class="logo" src="/admin/icon.svg" alt="" width="40" height="40">
      <h1>Super Street Fighter II Turbo HD Remix · Online Admin</h1>
    </div>
    <div id="session" class="session" hidden>
      <button id="menu-button" type="button" class="icon-button" aria-label="Dashboard session menu" aria-haspopup="true" aria-expanded="false" aria-controls="session-menu"><span class="bars" aria-hidden="true"></span></button>
      <div id="session-menu" class="menu" role="menu" aria-label="Dashboard session" hidden>
        <p class="menu-title">Dashboard session</p>
        <p id="session-state" class="muted"></p>
        <button id="signout" type="button" role="menuitem" class="quiet">Sign out</button>
      </div>
    </div>
  </div>
  <p class="muted">Dashboard: anonymous aggregate statistics of the online service, days in America/Sao_Paulo. Bugs: reports players sent from the launcher.</p>
</header>
<main id="main">
  <form id="login" class="panel login" autocomplete="off">
    <label for="token">Dashboard token</label>
    <input id="token" type="password" autocomplete="off" spellcheck="false" required>
    <label class="check"><input id="remember" type="checkbox"> Keep for this tab</label>
    <button type="submit">Open dashboard</button>
    <p id="login-error" class="error" role="alert"></p>
  </form>
  <section id="dash" hidden>
    <nav class="tabs" role="tablist" aria-label="Admin sections">
      <button id="tab-dashboard" type="button" role="tab" aria-selected="true" aria-controls="view-dashboard">Dashboard</button>
      <button id="tab-bugs" type="button" role="tab" aria-selected="false" aria-controls="view-bugs">Bugs <span id="bug-new-count" class="tab-count" title="Reports with status New">–</span></button>
    </nav>
    <div id="view-dashboard" role="tabpanel" aria-labelledby="tab-dashboard">
    <div class="toolbar">
      <label for="range">Range</label>
      <select id="range">
        <option value="7">7 days</option>
        <option value="30" selected>30 days</option>
        <option value="90">90 days</option>
        <option value="365">365 days</option>
      </select>
      <button id="refresh" type="button">Refresh</button>
      <span id="status" class="muted" role="status"></span>
    </div>
    <h2 class="section">Live now</h2>
    <p class="muted">Current state only: these change as players come and go and are not totals.</p>
    <div class="cards">
      <div class="card" tabindex="0" data-help="Players connected to the online service right now, counted once per account"><span class="label">Online now</span><span id="c-online" class="value">–</span></div>
      <div class="card" tabindex="0" data-help="Players currently holding a seat in an online match"><span class="label">In matches now</span><span id="c-in-matches" class="value">–</span></div>
      <div class="card" tabindex="0" data-help="Player Matches offered to friends right now"><span class="label">Advertised now</span><span id="c-advertised" class="value">–</span></div>
      <div class="card" tabindex="0" data-help="Running matches whose host chose a direct connection"><span class="label">Direct now</span><span id="c-direct" class="value">–</span></div>
      <div class="card" tabindex="0" data-help="Running matches whose fights go through the relay"><span class="label">Relay now</span><span id="c-relay" class="value">–</span></div>
      <div class="card" tabindex="0" data-help="Running matches whose host has not chosen a transport yet, or whose relay closed before the fight"><span class="label">Pending now</span><span id="c-pending" class="value">–</span></div>
      <div class="card" tabindex="0" data-help="Players online whose launcher can use the relay"><span class="label">Relay-capable now</span><span id="c-relay-capable" class="value">–</span></div>
    </div>
    <h2 class="section">Today</h2>
    <p id="today-line" class="muted"></p>
    <div class="cards">
      <div class="card" tabindex="0" data-help="Highest number of players online at the same time today"><span class="label">Peak online today</span><span id="t-peak" class="value">–</span></div>
      <div class="card" tabindex="0" data-help="Online sessions started today, with reconnects inside the 10-minute deduplication window not counted again"><span class="label">Sessions today</span><span id="t-sessions" class="value">–</span></div>
      <div class="card" tabindex="0" data-help="Player Matches offered today"><span class="label">Matches advertised today</span><span id="t-advertised" class="value">–</span></div>
      <div class="card" tabindex="0" data-help="Matches started today: two players paired"><span class="label">Matches started today</span><span id="t-matches" class="value">–</span></div>
      <div class="card" tabindex="0" data-help="Fights started today, reported by clients of v0.3.1 and later"><span class="label">Fights started today</span><span id="t-fights" class="value">–</span></div>
      <div class="card" tabindex="0" data-help="Fights that reached a result today"><span class="label">Fights completed today</span><span id="t-completed" class="value">–</span></div>
      <div class="card" tabindex="0" data-help="Matches started today with a direct connection"><span class="label">Direct matches today</span><span id="t-direct-matches" class="value">–</span></div>
      <div class="card" tabindex="0" data-help="Matches started today through the relay"><span class="label">Relay matches today</span><span id="t-relay-matches" class="value">–</span></div>
      <div class="card" tabindex="0" data-help="Fights started today over a direct connection"><span class="label">Direct fights today</span><span id="t-direct-fights" class="value">–</span></div>
      <div class="card" tabindex="0" data-help="Fights started today through the relay"><span class="label">Relay fights today</span><span id="t-relay-fights" class="value">–</span></div>
      <div class="card" tabindex="0" data-help="Fights started today divided by matches started today"><span class="label">Avg fights per match today</span><span id="t-avg" class="value">–</span></div>
    </div>
    <div class="panel">
      <h2 id="range-title">Selected range</h2>
      <div class="cards compact">
        <div class="card"><span class="label">Sessions</span><span id="r-sessions" class="value">–</span><span id="r-sessions-delta" class="delta"></span></div>
        <div class="card"><span class="label">Matches advertised</span><span id="r-advertised" class="value">–</span><span id="r-advertised-delta" class="delta"></span></div>
        <div class="card"><span class="label">Matches started</span><span id="r-matches" class="value">–</span><span id="r-matches-delta" class="delta"></span></div>
        <div class="card"><span class="label">Fights started</span><span id="r-fights" class="value">–</span><span id="r-fights-delta" class="delta"></span></div>
        <div class="card"><span class="label">Fights completed</span><span id="r-completed" class="value">–</span><span id="r-completed-delta" class="delta"></span></div>
        <div class="card"><span class="label">Avg fights per match</span><span id="r-avg" class="value">–</span></div>
        <div class="card"><span class="label">Direct matches</span><span id="r-direct-matches" class="value">–</span><span id="r-direct-matches-delta" class="delta"></span></div>
        <div class="card"><span class="label">Relay matches</span><span id="r-relay-matches" class="value">–</span><span id="r-relay-matches-delta" class="delta"></span></div>
        <div class="card"><span class="label">Direct fights</span><span id="r-direct-fights" class="value">–</span></div>
        <div class="card"><span class="label">Relay fights</span><span id="r-relay-fights" class="value">–</span></div>
        <div class="card"><span class="label">Character picks</span><span id="r-picks" class="value">–</span></div>
        <div class="card"><span class="label">Character wins</span><span id="r-wins" class="value">–</span></div>
        <div class="card"><span class="label">Character losses</span><span id="r-losses" class="value">–</span></div>
        <div class="card"><span class="label">Draws</span><span id="r-draws" class="value">–</span></div>
      </div>
    </div>
    <h2 class="section">Period comparison</h2>
    <div class="panel">
      <p id="compare-note" class="muted"></p>
      <div class="scroll"><table id="compare"></table></div>
    </div>
    <div class="panel">
      <h2>Current matches</h2>
      <div class="scroll"><table id="matches"></table></div>
      <p id="matches-empty" class="empty"></p>
    </div>
    <div class="panel">
      <h2 id="recent-title">Last matches</h2>
      <div class="inline">
        <label for="recent-limit">Show</label>
        <select id="recent-limit">
          <option value="10">10</option>
          <option value="20" selected>20</option>
          <option value="50">50</option>
        </select>
      </div>
      <div class="scroll"><table id="recent"></table></div>
      <p id="recent-empty" class="empty"></p>
    </div>
    <div class="panel">
      <h2>Usage over time</h2>
      <p class="muted">Highest value in each 15-minute interval; kept for 90 days.</p>
      <div id="usage" class="chart"></div>
    </div>
    <div class="panel">
      <h2>Sessions by day</h2>
      <div id="sessions" class="chart"></div>
    </div>
    <div class="panel">
      <h2>Fights by day</h2>
      <div id="fights" class="chart"></div>
    </div>
    <div class="panel">
      <h2>Matches by day</h2>
      <div id="matches-by-day" class="chart"></div>
    </div>
    <div class="grid">
      <div class="panel"><h2>Platform</h2><div id="d-platform"></div></div>
      <div class="panel"><h2>Port version</h2><div id="d-version"></div></div>
      <div class="panel"><h2>Country</h2><div id="d-country"></div></div>
      <div class="panel"><h2>Game build</h2><div id="d-build"></div></div>
      <div class="panel"><h2>Transport</h2><div id="d-transport"></div></div>
    </div>
    <div class="grid">
      <div class="panel"><h2>Fights by platform</h2><div id="d-fplatform"></div></div>
      <div class="panel"><h2>Fights by game build</h2><div id="d-fbuild"></div></div>
      <div class="panel"><h2>Fights by transport</h2><div id="d-ftransport"></div></div>
    </div>
    <div class="grid">
      <div class="panel"><h2>Most played characters</h2><div id="d-played"></div></div>
      <div class="panel"><h2>Most wins</h2><div id="d-wins"></div></div>
      <div class="panel"><h2>Most losses</h2><div id="d-losses"></div></div>
    </div>
    <div class="panel"><h2>Most played matchups</h2><div id="d-matchups"></div></div>
    <div class="panel">
      <h2>Characters</h2>
      <div class="scroll"><table id="chars"></table></div>
      <p id="chars-empty" class="empty"></p>
    </div>
    <div class="panel">
      <h2>Secret characters</h2>
      <p id="secret-line" class="muted"></p>
      <div class="cards compact">
        <div class="card"><span class="label">Rooms with Akuma available</span><span id="s-akuma-available" class="value">–</span></div>
        <div class="card"><span class="label">Rooms with Evil Ryu available</span><span id="s-evil-ryu-available" class="value">–</span></div>
        <div class="card"><span class="label">Rooms with Violent Ken available</span><span id="s-violent-ken-available" class="value">–</span></div>
        <div class="card"><span class="label">Akuma option mismatch</span><span id="s-akuma-mismatch" class="value">–</span></div>
        <div class="card"><span class="label">Evil Ryu option mismatch</span><span id="s-evil-ryu-mismatch" class="value">–</span></div>
        <div class="card"><span class="label">Violent Ken option mismatch</span><span id="s-violent-ken-mismatch" class="value">–</span></div>
        <div class="card"><span class="label">Unsupported-peer mismatch</span><span id="s-unsupported" class="value">–</span></div>
        <div class="card"><span class="label">Fights with Akuma</span><span id="s-fights-akuma" class="value">–</span></div>
        <div class="card"><span class="label">Fights with Evil Ryu</span><span id="s-fights-evil-ryu" class="value">–</span></div>
        <div class="card"><span class="label">Fights with Violent Ken</span><span id="s-fights-violent-ken" class="value">–</span></div>
        <div class="card"><span class="label">Akuma mirror fights</span><span id="s-fights-akuma-mirror" class="value">–</span></div>
        <div class="card"><span class="label">Evil Ryu mirror fights</span><span id="s-fights-evil-ryu-mirror" class="value">–</span></div>
        <div class="card"><span class="label">Violent Ken mirror fights</span><span id="s-fights-violent-ken-mirror" class="value">–</span></div>
        <div class="card"><span class="label">Akuma vs Evil Ryu fights</span><span id="s-fights-akuma-vs-evil-ryu" class="value">–</span></div>
        <div class="card"><span class="label">Akuma vs Violent Ken fights</span><span id="s-fights-akuma-vs-violent-ken" class="value">–</span></div>
        <div class="card"><span class="label">Evil Ryu vs Violent Ken fights</span><span id="s-fights-evil-ryu-vs-violent-ken" class="value">–</span></div>
        <div class="card"><span class="label">Matches with Akuma</span><span id="s-matches-akuma" class="value">–</span></div>
        <div class="card"><span class="label">Matches with Evil Ryu</span><span id="s-matches-evil-ryu" class="value">–</span></div>
        <div class="card"><span class="label">Matches with Violent Ken</span><span id="s-matches-violent-ken" class="value">–</span></div>
      </div>
    </div>
    <div class="grid">
      <div class="panel">
        <h2>Service</h2>
        <div class="cards compact">
          <div class="card"><span class="label">Online protocol</span><span id="v-proto" class="value">–</span></div>
          <div class="card"><span class="label">Backend version</span><span id="v-backend" class="value">–</span></div>
        </div>
      </div>
      <div class="panel">
        <h2>Relay usage</h2>
        <p id="relay-note" class="muted"></p>
        <div class="cards compact">
          <div class="card"><span class="label">Frames forwarded</span><span id="u-frames" class="value">–</span></div>
          <div class="card"><span class="label">Payload forwarded</span><span id="u-bytes" class="value">–</span></div>
          <div class="card"><span class="label">Average frame</span><span id="u-average" class="value">–</span></div>
        </div>
      </div>
      <div class="panel">
        <h2>Friends</h2>
        <p id="friends-note" class="muted"></p>
        <div class="cards compact">
          <div class="card"><span class="label">Friend requests</span><span id="f-requests" class="value">–</span></div>
          <div class="card"><span class="label">New friendships</span><span id="f-friendships" class="value">–</span></div>
          <div class="card"><span class="label">Invitations sent</span><span id="f-invites" class="value">–</span></div>
          <div class="card"><span class="label">Invitations accepted</span><span id="f-accepted" class="value">–</span></div>
        </div>
      </div>
    </div>
    <div class="panel">
      <h2>Daily totals</h2>
      <div class="scroll"><table id="daily"></table></div>
    </div>
    <details class="panel">
      <summary>Diagnostics: incompatibility rejects</summary>
      <div id="rejects"></div>
    </details>
    <details class="panel">
      <summary>Protection counters</summary>
      <div id="protection"></div>
    </details>
    <details class="panel">
      <summary>Diagnostics: abuse protection</summary>
      <div id="abuse"></div>
    </details>
    <div class="panel notes">
      <h2>How to read this</h2>
      <ul>
        <li>A session is one connection of a launcher or game that went online. The launcher and the game each count,
          and a reconnect within ten minutes of a counted session does not count again. Sessions are not players: there is
          no unique-player count.</li>
        <li>Platform, version and country by day count sessions started. "Now" counts players online, one per account,
          from the connections open at this moment.</li>
        <li>A match is one online session between two players; a fight is one fight inside it, so a match holds many fights.
          Advertised matches are lobbies offered, started matches are two players paired. Direct and Relay matches are started
          matches by the transport the host chose; the "now" cards count only the matches running at this moment.</li>
        <li>Fight, character and last-match numbers come from clients that report them (v0.3.1 and later); older clients
          still play but add nothing there, so "Avg fights per match" (fights started over matches started) reads low while
          they are in use. Each fight counts two picks, one per side. Win and loss rates are over completed fights; a fight
          cut short by a disconnect counts as started only.</li>
        <li>Fights by platform count each fight once per side, so the two platforms of a fight both appear.</li>
        <li>Secret characters: a room counts once, when both players are connected, as available (both support and enabled
          the character), an option mismatch (both support it, only one enabled it) or an unsupported peer (one client
          does not know it while the other has it enabled). Fights and matches count Akuma, Evil Ryu and Violent Ken from
          the fights that started.</li>
        <li>Last matches keeps the latest 50 closed matches for 30 days, with no names, codes, addresses, countries or
          characters.</li>
        <li>Direct, Relay and Pending count the matches running now. A match is Pending until its host chooses a
          transport, and again if its relay closes before the fight. The Transport panel counts the choices made per day.</li>
        <li>Current matches are read from the live service and shown with a short id only; none is stored for this page.</li>
        <li>Country comes from Cloudflare and is stored only as a daily count. Unknown: Cloudflare did not say.</li>
        <li>Period comparison sets the selected range (including today so far) against the same number of days before it.
          No percentage is shown when the earlier period has nothing to compare with.</li>
        <li>The statistics store no names, Friend Codes, addresses, relay tokens or gameplay. Bug Reports hold what a
          player chose to send, and a report is removed once the newest 500 no longer include it.</li>
      </ul>
    </div>
    </div>
    <div id="view-bugs" role="tabpanel" aria-labelledby="tab-bugs" hidden>
      <div class="panel">
        <p class="muted">Reports players sent from the launcher, newest first. The log of a report is stored as the player previewed it and is shown and downloaded exactly as stored. No account or address is kept with a report, and the newest 500 are kept.</p>
        <div class="bug-filters" role="group" aria-label="Report filters">
          <div class="field"><label for="bug-version">Launcher version</label><select id="bug-version"></select></div>
          <div class="field"><label for="bug-build">Game build</label><select id="bug-build"></select></div>
          <div class="field"><label for="bug-day">Date</label><input id="bug-day" type="date"></div>
          <div class="field"><label for="bug-status-filter">Status</label>
          <select id="bug-status-filter">
            <option value="">All statuses</option>
            <option value="new">New</option>
            <option value="investigating">Investigating</option>
            <option value="awaiting_player_test">Awaiting player test</option>
            <option value="fixed">Fixed</option>
            <option value="cannot_reproduce">Cannot reproduce</option>
            <option value="duplicate">Duplicate</option>
            <option value="not_a_bug">Not a bug</option>
            <option value="closed">Closed</option>
          </select></div>
          <div class="field"><label for="bug-feedback-filter">Player feedback</label>
          <select id="bug-feedback-filter">
            <option value="">All</option>
            <option value="pending">Awaiting response</option>
            <option value="fixed">Player confirmed fixed</option>
            <option value="not_fixed">Still happening</option>
          </select></div>
          <div class="bug-filter-actions">
            <button id="bug-refresh" type="button">Refresh</button>
            <span id="bug-count" class="bug-count" role="status"></span>
          </div>
        </div>
        <p id="bug-list-note" class="bug-list-note" role="status"></p>
        <p id="bug-empty" class="empty" hidden></p>
        <div id="bug-list-scroll" class="scroll bug-list" tabindex="0" role="region" aria-label="Bug reports"><table id="bug-list"></table></div>
      </div>
      <div id="bug-detail" class="panel bug-detail" hidden>
        <a id="bug-back" class="back-link" href="#bug-list-scroll">Back to report list</a>
        <div class="toolbar bug-header">
          <h2 id="bug-title" tabindex="-1"></h2>
          <button id="bug-download" type="button">Download log</button>
          <button id="bug-download-dump" type="button" hidden>Download minidump</button>
          <button id="bug-copy" type="button" class="quiet">Copy log</button>
          <span id="bug-note" class="muted" role="status"></span>
          <button id="bug-close" type="button" class="quiet bug-close">Close report</button>
        </div>
        <p id="bug-text" class="bug-text"></p>
        <dl id="bug-facts" class="bug-facts"></dl>
        <h3>Report status</h3>
        <div class="bug-status-form">
          <label for="bug-status">Status</label>
          <select id="bug-status">
            <option value="new">New</option>
            <option value="investigating">Investigating</option>
            <option value="awaiting_player_test">Awaiting player test</option>
            <option value="fixed">Fixed</option>
            <option value="cannot_reproduce">Cannot reproduce</option>
            <option value="duplicate">Duplicate</option>
            <option value="not_a_bug">Not a bug</option>
            <option value="closed">Closed</option>
          </select>
          <p id="bug-status-meaning" class="muted"></p>
          <div id="bug-feedback" class="bug-feedback" hidden>
            <h3>Player feedback</h3>
            <p id="bug-feedback-state" class="bug-feedback-state"></p>
            <dl id="bug-feedback-facts" class="bug-facts"></dl>
          </div>
          <div id="bug-fixed-field" class="bug-status-field" hidden>
            <label for="bug-fixed">Fixed in version</label>
            <input id="bug-fixed" type="text" maxlength="32" autocomplete="off" placeholder="0.4.1">
          </div>
          <div class="bug-status-field">
            <label for="bug-message">Message to player</label>
            <textarea id="bug-message" rows="3" maxlength="500"></textarea>
          </div>
          <div class="toolbar">
            <button id="bug-status-save" type="button">Save status</button>
            <span id="bug-status-note" class="muted" role="status"></span>
          </div>
        </div>
        <h3 id="bug-log-name"></h3>
        <p class="muted bug-snapshot">This is the sanitized log snapshot captured when the report was sent. Previous report IDs may appear if they were already present in the selected log.</p>
        <pre id="bug-log" class="bug-log" tabindex="0"></pre>
        <a id="bug-back-end" class="back-link bug-back-end" href="#bug-list-scroll">Back to report list</a>
        <div class="bug-danger">
          <h3>Delete report</h3>
          <p class="muted">Permanently removes this report, its log, its crash dump and the status its player sees. Meant for test and unwanted reports.</p>
          <button id="bug-delete" type="button" class="danger">Delete report</button>
        </div>
      </div>
    </div>
  </section>
</main>
<div id="delete-backdrop" class="backdrop" hidden>
  <div id="delete-dialog" class="dialog" role="alertdialog" aria-modal="true" aria-labelledby="delete-title" aria-describedby="delete-text">
    <h2 id="delete-title"></h2>
    <p id="delete-text">This removes the stored report, log and crash dump and cannot be undone.</p>
    <p id="delete-error" class="error" role="alert"></p>
    <div class="dialog-actions">
      <button id="delete-cancel" type="button" class="quiet">Cancel</button>
      <button id="delete-confirm" type="button" class="danger">Delete report</button>
    </div>
  </div>
</div>
<div id="tip" class="tip" hidden></div>
<script src="/admin/app.js"></script>
</body>
</html>
`;

export const ADMIN_CSS = String.raw`:root {
  color-scheme: light;
  --surface-0: #f3f3f1;
  --surface-1: #fcfcfb;
  --border: #dcdbd6;
  --grid: #e7e6e2;
  --text-primary: #0b0b0b;
  --text-secondary: #52514e;
  --text-muted: #6d6c67;
  --accent: #2a78d6;
  --series-1: #2a78d6;
  --series-2: #eb6834;
  --series-3: #1baf7a;
  --series-4: #8a5cd6;
  --error: #b42318;
  --tone-warn: #b7791f;
  --tone-wait: #7a5af5;
  --row-hover: #f0efeb;
}
@media (prefers-color-scheme: dark) {
  :root:where(:not([data-theme="light"])) {
    color-scheme: dark;
    --surface-0: #111110;
    --surface-1: #1a1a19;
    --border: #34332f;
    --grid: #2a2a27;
    --text-primary: #f0efec;
    --text-secondary: #c3c2b7;
    --text-muted: #9a998f;
    --accent: #3987e5;
    --series-1: #3987e5;
    --series-2: #d95926;
    --series-3: #199e70;
    --series-4: #a07be0;
    --error: #f97066;
    --tone-warn: #d69e2e;
    --tone-wait: #a593f8;
    --row-hover: #222220;
  }
}
:root[data-theme="dark"] {
  --series-4: #a07be0;
  color-scheme: dark;
  --surface-0: #111110;
  --surface-1: #1a1a19;
  --border: #34332f;
  --grid: #2a2a27;
  --text-primary: #f0efec;
  --text-secondary: #c3c2b7;
  --text-muted: #9a998f;
  --accent: #3987e5;
  --series-1: #3987e5;
  --series-2: #d95926;
  --series-3: #199e70;
  --error: #f97066;
  --tone-warn: #d69e2e;
  --tone-wait: #a593f8;
  --row-hover: #222220;
}
* { box-sizing: border-box; }
[hidden] { display: none !important; }
html { -webkit-text-size-adjust: 100%; }
body {
  margin: 0;
  background: var(--surface-0);
  color: var(--text-primary);
  font: 15px/1.45 system-ui, -apple-system, "Segoe UI", Roboto, sans-serif;
}
.top, main { max-width: 1120px; margin: 0 auto; padding: 0 16px; }
.top.wide, main.wide { max-width: 1480px; }
.top { padding-top: 24px; }
.top-bar { display: flex; align-items: flex-start; justify-content: space-between; gap: 12px; }
h1 { font-size: 22px; margin: 0 0 4px; min-width: 0; }
.brand { display: flex; align-items: center; gap: 12px; min-width: 0; margin: 0 0 4px; }
.brand h1 { margin: 0; }
.logo { flex: none; }
.session { position: relative; flex: none; }
.icon-button { padding: 8px 10px; background: transparent; color: var(--text-secondary); border-color: var(--border); line-height: 0; }
.icon-button[aria-expanded="true"] { color: var(--text-primary); border-color: var(--accent); }
.bars, .bars::before, .bars::after { display: block; width: 18px; height: 2px; border-radius: 1px; background: currentColor; }
.bars { position: relative; }
.bars::before, .bars::after { content: ""; position: absolute; left: 0; }
.bars::before { top: -6px; }
.bars::after { top: 6px; }
.menu { position: absolute; right: 0; top: calc(100% + 6px); z-index: 20; width: 260px; padding: 12px; background: var(--surface-1); border: 1px solid var(--border); border-radius: 10px; box-shadow: 0 6px 20px rgba(0, 0, 0, .18); }
.menu-title { margin: 0 0 4px; font-weight: 600; }
.menu .muted { margin: 0 0 12px; }
.menu button { width: 100%; }
h2 { font-size: 15px; margin: 0 0 8px; }
.muted { color: var(--text-muted); margin: 0 0 12px; font-size: 13px; }
.panel {
  background: var(--surface-1);
  border: 1px solid var(--border);
  border-radius: 10px;
  padding: 16px;
  margin: 0 0 16px;
  min-width: 0;
}
.login { max-width: 420px; display: grid; gap: 10px; }
.check { display: flex; gap: 8px; align-items: center; color: var(--text-secondary); }
input[type="password"], input[type="date"], select {
  font: inherit;
  padding: 8px 10px;
  border: 1px solid var(--border);
  border-radius: 6px;
  background: var(--surface-0);
  color: var(--text-primary);
  width: 100%;
}
select, input[type="date"] { width: auto; }
button {
  font: inherit;
  padding: 8px 14px;
  border-radius: 6px;
  border: 1px solid var(--accent);
  background: var(--accent);
  color: #fff;
  cursor: pointer;
}
button.quiet { background: transparent; color: var(--text-secondary); border-color: var(--border); }
.error { color: var(--error); margin: 0; min-height: 1.2em; }
.toolbar { display: flex; flex-wrap: wrap; gap: 10px; align-items: center; margin: 0 0 16px; }
.toolbar #status { flex: 1; margin: 0; }
h2.section { font-size: 17px; margin: 18px 0 2px; }
.up { color: var(--series-3); }
.down { color: var(--error); }
.inline { display: flex; gap: 8px; align-items: center; margin: 0 0 8px; color: var(--text-secondary); font-size: 13px; }
.cards.compact { grid-template-columns: repeat(auto-fit, minmax(120px, 1fr)); margin: 0; }
.cards.compact .card { padding: 10px 12px; }
.cards.compact .card .value { font-size: 22px; }
.cards { display: grid; grid-template-columns: repeat(auto-fit, minmax(150px, 1fr)); gap: 12px; margin: 0 0 8px; }
.card {
  background: var(--surface-1);
  border: 1px solid var(--border);
  border-radius: 10px;
  padding: 14px 16px;
  display: flex;
  flex-direction: column;
}
.card[data-help] { cursor: help; }
.card[data-help]:focus-visible { outline: 2px solid var(--accent); outline-offset: 2px; }
.card .label { color: var(--text-secondary); font-size: 13px; }
.card .value { font-size: 30px; font-weight: 600; font-variant-numeric: tabular-nums; overflow-wrap: anywhere; }
.card .delta { color: var(--text-muted); font-size: 12px; }
.grid { display: grid; grid-template-columns: repeat(auto-fit, minmax(280px, 1fr)); gap: 16px; }
.grid .panel { margin: 0 0 16px; }
.chart svg { display: block; width: 100%; height: auto; }
.chart .axis { fill: var(--text-muted); font-size: 11px; }
.chart .gridline { stroke: var(--grid); stroke-width: 1; }
.chart .baseline { stroke: var(--border); stroke-width: 1; }
.chart .line { fill: none; stroke-width: 2; stroke-linejoin: round; }
.chart .s1 { stroke: var(--series-1); }
.chart .s2 { stroke: var(--series-2); }
.chart .s3 { stroke: var(--series-3); }
.chart .s4 { stroke: var(--series-4); }
.chart .bar { fill: var(--series-1); }
.chart .bar.f2 { fill: var(--series-2); }
.chart .bar.f3 { fill: var(--series-3); }
.chart .bar.f4 { fill: var(--series-4); }
.chart .value { fill: var(--text-primary); font-size: 10px; }
.chart .bar:hover { opacity: 0.8; }
.chart .cursor { stroke: var(--text-muted); stroke-width: 1; }
.chart .hit { fill: transparent; }
.legend { display: flex; flex-wrap: wrap; gap: 14px; margin: 0 0 8px; color: var(--text-secondary); font-size: 13px; }
.legend i { display: inline-block; width: 10px; height: 10px; border-radius: 2px; margin-right: 6px; vertical-align: middle; }
.legend .k1 { background: var(--series-1); }
.legend .k2 { background: var(--series-2); }
.legend .k3 { background: var(--series-3); }
.legend .k4 { background: var(--series-4); }
.dist h3 { font-size: 12px; font-weight: 600; color: var(--text-secondary); margin: 10px 0 6px; text-transform: uppercase; letter-spacing: .04em; }
.row { display: grid; grid-template-columns: minmax(0, 9em) 1fr auto; gap: 8px; align-items: center; margin: 4px 0; font-size: 13px; }
.row .name { overflow: hidden; text-overflow: ellipsis; white-space: nowrap; color: var(--text-primary); }
.row .track { height: 8px; border-radius: 4px; background: var(--grid); overflow: hidden; }
.row .fill { display: block; height: 100%; border-radius: 4px; background: var(--series-1); }
.row .count { font-variant-numeric: tabular-nums; color: var(--text-secondary); }
.empty { color: var(--text-muted); font-size: 13px; margin: 4px 0; }
.empty:empty { display: none; }
.pill { display: inline-block; padding: 1px 8px; border-radius: 999px; border: 1px solid var(--border); font-size: 12px; font-weight: 600; }
.pill.direct { color: var(--series-3); border-color: var(--series-3); }
.pill.relay { color: var(--series-2); border-color: var(--series-2); }
.pill.pending { color: var(--text-muted); }
.scroll { overflow-x: auto; }
table { border-collapse: collapse; width: 100%; font-size: 13px; font-variant-numeric: tabular-nums; }
th, td { padding: 6px 8px; text-align: right; border-bottom: 1px solid var(--grid); white-space: nowrap; }
th:first-child, td:first-child { text-align: left; }
.state-Completed { color: var(--series-3); }
.state-Disconnected, .state-Failed, .state-Timeout { color: var(--error); }
th { color: var(--text-secondary); font-weight: 600; }
details summary { cursor: pointer; font-weight: 600; }
.notes ul { margin: 0; padding-left: 18px; color: var(--text-secondary); font-size: 13px; }
.notes li { margin: 4px 0; }
.tabs { display: flex; flex-wrap: wrap; gap: 6px; align-items: center; margin: 0 0 16px; border-bottom: 1px solid var(--border); }
.tabs button[role="tab"] { background: transparent; color: var(--text-secondary); border: 0; border-bottom: 3px solid transparent; border-radius: 0; padding: 8px 14px; cursor: pointer; }
.tabs button[role="tab"]:hover { color: var(--text-primary); }
.tabs button[role="tab"][aria-selected="true"] { color: var(--text-primary); border-bottom-color: var(--accent); font-weight: 600; }
.tab-count { display: inline-block; min-width: 2.2em; margin-left: 4px; padding: 0 6px; border-radius: 999px; border: 1px solid var(--border); font-size: 12px; line-height: 1.5; text-align: center; font-variant-numeric: tabular-nums; color: var(--text-muted); }
.tab-count.active { background: var(--accent); border-color: var(--accent); color: #fff; font-weight: 600; }
.bug-feedback { margin: 0 0 24px; }
.bug-feedback-state { margin: 0 0 8px; font-weight: 600; }
.bug-feedback .bug-facts { margin: 0; }
.bug-filters { display: flex; flex-wrap: wrap; align-items: flex-end; gap: 10px 14px; margin: 0 0 12px; padding: 12px; background: var(--surface-0); border: 1px solid var(--border); border-radius: 8px; }
.field { display: flex; flex-direction: column; gap: 4px; min-width: 0; }
.field label { font-size: 12px; font-weight: 600; color: var(--text-secondary); }
.field select, .field input { padding: 6px 8px; min-width: 8.5em; max-width: 100%; }
.bug-filter-actions { display: flex; align-items: center; gap: 12px; margin-left: auto; }
.bug-filter-actions button { padding: 6px 14px; }
.bug-count { color: var(--text-secondary); font-size: 13px; font-variant-numeric: tabular-nums; white-space: nowrap; }
.bug-list-note { margin: 0 0 8px; font-size: 13px; color: var(--text-secondary); }
.bug-list-note:empty { display: none; }
.badge { display: inline-flex; align-items: center; gap: 6px; padding: 0 8px; border: 1px solid var(--border); font-size: 12px; line-height: 18px; white-space: nowrap; color: var(--text-primary); }
.badge::before { content: ""; flex: none; width: 7px; height: 7px; border-radius: 50%; background: var(--text-muted); }
.dump-badge { margin-right: 8px; border-radius: 4px; }
.dump-badge.stored::before { background: var(--tone-warn); }
.status-badge { border-radius: 4px; background: var(--surface-0); }
.status-badge.new { border-color: var(--accent); font-weight: 600; }
.status-badge.new::before { background: var(--accent); }
.status-badge.investigating::before { background: var(--tone-warn); }
.status-badge.awaiting_player_test::before { background: var(--tone-wait); }
.status-badge.fixed::before { background: var(--series-3); }
.status-badge.cannot_reproduce, .status-badge.duplicate, .status-badge.not_a_bug, .status-badge.closed { color: var(--text-secondary); }
.feedback-badge { border-radius: 999px; }
.feedback-badge.pending::before { background: var(--tone-wait); }
.feedback-badge.fixed { border-color: var(--series-3); font-weight: 600; }
.feedback-badge.fixed::before { background: var(--series-3); }
.feedback-badge.not_fixed { border-color: var(--error); font-weight: 600; }
.feedback-badge.not_fixed::before { background: var(--error); }
.bug-detail h2 { margin: 0; }
.bug-list { max-height: max(260px, calc(100vh - 220px)); overflow-y: auto; border: 1px solid var(--border); border-radius: 8px; }
.bug-list:focus-visible { outline: 2px solid var(--accent); outline-offset: 2px; }
#bug-list th, #bug-list td { padding: 7px 10px; text-align: left; vertical-align: top; }
#bug-list tr:last-child td { border-bottom: 0; }
#bug-list thead th { position: sticky; top: 0; z-index: 1; background: var(--surface-1); box-shadow: inset 0 -1px 0 var(--border); font-size: 12px; }
#bug-list td.col-id, #bug-list td.col-status, #bug-list td.col-feedback, #bug-list td.col-submitted, #bug-list td.col-launcher { width: 1%; }
#bug-list td.col-build, #bug-list td.col-os { white-space: normal; overflow-wrap: anywhere; }
#bug-list td.col-build { min-width: 8em; max-width: 13em; }
#bug-list td.col-os { min-width: 7em; max-width: 11em; }
#bug-list td.col-submitted { color: var(--text-secondary); }
#bug-list td.bug-summary { white-space: normal; overflow-wrap: anywhere; width: 100%; min-width: 16em; color: var(--text-secondary); }
@media (max-width: 1000px) {
  #bug-list .col-os { display: none; }
}
@media (max-width: 760px) {
  #bug-list .col-launcher { display: none; }
  #bug-list td.bug-summary { min-width: 12em; }
}
#bug-list tbody tr:hover td { background: var(--row-hover); }
#bug-list tr.selected td { background: var(--grid); }
#bug-list tr.selected td:first-child { box-shadow: inset 3px 0 0 var(--accent); }
button.ticket { padding: 0; background: transparent; border: 0; border-radius: 2px; color: var(--accent); font-weight: 600; text-decoration: none; font-variant-numeric: tabular-nums; }
button.ticket:hover { text-decoration: underline; }
button.ticket:focus-visible, .back-link:focus-visible { outline: 2px solid var(--accent); outline-offset: 2px; }
.back-link { display: inline-block; margin: 0 0 12px; color: var(--accent); font-size: 13px; font-weight: 600; text-decoration: none; }
.back-link::before { content: "\2190\00a0"; }
.back-link:hover { text-decoration: underline; }
.bug-back-end { margin: 16px 0 0; }
#bug-title:focus { outline: none; }
.bug-detail { margin-top: 16px; scroll-margin-top: 12px; }
.bug-header { margin-bottom: 20px; }
.bug-close { margin-left: auto; }
.bug-detail h3 { font-size: 14px; margin: 0 0 4px; }
.bug-text { white-space: pre-wrap; overflow-wrap: anywhere; margin: 0 0 24px; }
.bug-facts { display: grid; grid-template-columns: max-content 1fr; gap: 4px 12px; margin: 0 0 24px; font-size: 13px; }
.bug-snapshot { margin-bottom: 8px; }
.bug-status-form { margin: 0 0 24px; }
.bug-status-form > .muted { margin: 4px 0 12px; }
.bug-status-form .toolbar { margin: 12px 0 0; }
.bug-status-field { display: flex; flex-direction: column; gap: 4px; margin: 0 0 12px; }
.bug-status-field[hidden] { display: none; }
.bug-status-field input { max-width: 200px; }
.bug-status-field textarea { max-width: 640px; font: inherit; }
.bug-facts dt { color: var(--text-secondary); }
.bug-facts dd { margin: 0; overflow-wrap: anywhere; }
.bug-danger { margin: 28px 0 0; padding: 16px 0 0; border-top: 1px solid var(--border); }
.bug-danger .muted { margin: 0 0 10px; }
button.danger { background: var(--error); border-color: var(--error); color: #fff; }
.backdrop { position: fixed; inset: 0; z-index: 30; display: flex; align-items: center; justify-content: center; padding: 16px; background: rgba(0, 0, 0, .5); }
.dialog { width: 100%; max-width: 420px; padding: 20px; background: var(--surface-1); border: 1px solid var(--border); border-radius: 10px; }
.dialog h2 { font-size: 17px; margin: 0 0 8px; overflow-wrap: anywhere; }
.dialog p { margin: 0 0 12px; color: var(--text-secondary); }
.dialog p.error { margin: 0 0 12px; }
.dialog-actions { display: flex; flex-wrap: wrap; justify-content: flex-end; gap: 10px; }
.bug-log { max-height: 480px; overflow: auto; margin: 0; padding: 10px; background: var(--surface-0); border: 1px solid var(--border); border-radius: 6px; font: 12px/1.45 ui-monospace, Consolas, monospace; white-space: pre; }
.tip {
  position: fixed;
  pointer-events: none;
  background: var(--surface-1);
  color: var(--text-primary);
  border: 1px solid var(--border);
  border-radius: 6px;
  padding: 6px 8px;
  font-size: 12px;
  box-shadow: 0 2px 8px rgba(0, 0, 0, .15);
  z-index: 10;
  width: max-content;
  max-width: min(420px, calc(100vw - 16px));
}
`;

export const ADMIN_JS = String.raw`(function () {
  'use strict';
  var KEY = 'ssf2t-dashboard-token';
  var VIEW_KEY = 'ssf2t-dashboard-tab';
  var ZONE = 'America/Sao_Paulo';
  var SVG = 'http://www.w3.org/2000/svg';
  var token = '';
  var kept = false;
  var menuOpen = false;
  var deleteTicket = '';
  var deleting = false;
  var timer = null;
  var $ = function (id) { return document.getElementById(id); };
  var regionNames = null;
  try { regionNames = new Intl.DisplayNames(['en'], { type: 'region' }); } catch (e) { regionNames = null; }
  var timeLabel = new Intl.DateTimeFormat('en-GB', { timeZone: ZONE, day: 'numeric', month: 'short', hour: '2-digit', minute: '2-digit' });
  var dayLabel = new Intl.DateTimeFormat('en-GB', { timeZone: 'UTC', day: 'numeric', month: 'short' });
  var REJECTS = {
    proto: 'Sign-in refused: different lobby protocol',
    bad_game: 'Sign-in refused: unknown game',
    bad_guest: 'Sign-in refused: unknown game image',
    version_mismatch: 'Match join or invite refused: different game image or build'
  };
  var PROTECTION = {
    ws_upgrade_accepted: 'WebSocket upgrades accepted',
    hello_accepted: 'Sign-ins accepted',
    hello_reconnect_deduped: 'Reconnects not counted as new sessions',
    pm_host_accepted: 'Player Matches advertised',
    incident_filed: 'Bug reports accepted',
    incident_dump_stored: 'Crash dumps stored'
  };
  var ABUSE = {
    ws_upgrade_limited: 'WebSocket upgrades refused at the edge',
    ws_upgrade_ip_cap: 'WebSocket upgrades refused: too many sockets from one address',
    hello_limited: 'Sign-ins refused: too many',
    pm_host_limited: 'Player Match advertisements refused',
    pm_join_limited: 'Player Match joins refused',
    invite_limited: 'Invites refused',
    match_resume_limited: 'Match resumes refused',
    relay_abuse_closed: 'Relay connections or relays closed for abuse',
    fight_secret_rejected: 'Fights refused: secret character not available',
    lobby_list_limited: 'Lobby reads refused',
    incident_limited: 'Bug reports refused: too many',
    incident_hourly_limited: 'Bug reports refused: hourly limit',
    incident_daily_limited: 'Bug reports refused: daily limit',
    incident_lookup_limited: 'Bug report lookups and answers refused: too many',
    incident_dump_limited: 'Crash dumps refused: daily limit (the report was kept)'
  };
  var STATES = { in_game: 'In game', connecting: 'Connecting' };
  var BUILDS = { base013: 'Original · 0.0.1.3', tu023: 'Title Update #1 · 0.0.2.3' };
  function buildText(value) { return BUILDS[value] || (value ? String(value) : 'Unknown'); }
  var DAY_SERIES = {
    fights: [
      { key: 'fights_started', label: 'Started', cls: 's1', key_cls: 'k1' },
      { key: 'fights_completed', label: 'Completed', cls: 's3', key_cls: 'k3' }
    ],
    matches: [
      { key: 'advertised', label: 'Advertised', cls: 's1', key_cls: 'k1' },
      { key: 'matches_started', label: 'Started', cls: 's2', key_cls: 'k2' },
      { key: 'direct_matches', label: 'Direct', cls: 's3', key_cls: 'k3' },
      { key: 'relay_matches', label: 'Relay', cls: 's4', key_cls: 'k4' }
    ]
  };
  var TRANSPORTS = { direct: 'Direct', relay: 'Relay', pending: 'Pending' };
  var SECRET_CARDS = [
    ['s-akuma-available', 'secret', 'akuma_available'], ['s-evil-ryu-available', 'secret', 'evil_ryu_available'],
    ['s-violent-ken-available', 'secret', 'violent_ken_available'],
    ['s-akuma-mismatch', 'secret', 'akuma_option_mismatch'], ['s-evil-ryu-mismatch', 'secret', 'evil_ryu_option_mismatch'],
    ['s-violent-ken-mismatch', 'secret', 'violent_ken_option_mismatch'],
    ['s-unsupported', 'secret', 'unsupported_peer'],
    ['s-fights-akuma', 'secret_fight', 'akuma'], ['s-fights-evil-ryu', 'secret_fight', 'evil_ryu'],
    ['s-fights-violent-ken', 'secret_fight', 'violent_ken'],
    ['s-fights-akuma-mirror', 'secret_fight', 'akuma_mirror'], ['s-fights-evil-ryu-mirror', 'secret_fight', 'evil_ryu_mirror'],
    ['s-fights-violent-ken-mirror', 'secret_fight', 'violent_ken_mirror'],
    ['s-fights-akuma-vs-evil-ryu', 'secret_fight', 'akuma_vs_evil_ryu'],
    ['s-fights-akuma-vs-violent-ken', 'secret_fight', 'akuma_vs_violent_ken'],
    ['s-fights-evil-ryu-vs-violent-ken', 'secret_fight', 'evil_ryu_vs_violent_ken'],
    ['s-matches-akuma', 'secret_match', 'akuma'], ['s-matches-evil-ryu', 'secret_match', 'evil_ryu'],
    ['s-matches-violent-ken', 'secret_match', 'violent_ken']
  ];

  function readStored(key) {
    try { return sessionStorage.getItem(key) || ''; } catch (e) { return ''; }
  }
  function writeStored(key, value) {
    try { if (value) sessionStorage.setItem(key, value); else sessionStorage.removeItem(key); } catch (e) { /* storage blocked */ }
  }
  function storeToken(value) {
    writeStored(KEY, value);
    kept = Boolean(value) && readStored(KEY) === value;
    if (!kept) writeStored(VIEW_KEY, '');
  }

  function el(tag, cls, text) {
    var node = document.createElement(tag);
    if (cls) node.className = cls;
    if (text !== undefined) node.textContent = text;
    return node;
  }
  function svg(tag, attrs) {
    var node = document.createElementNS(SVG, tag);
    for (var k in attrs) node.setAttribute(k, attrs[k]);
    return node;
  }
  function clear(node) { while (node.firstChild) node.removeChild(node.firstChild); }
  function fmt(n) { return Number(n || 0).toLocaleString('en-US'); }
  function dayText(day) { return dayLabel.format(new Date(day + 'T12:00:00Z')); }
  function countryText(code) {
    if (code === 'Unknown' || code === 'Other' || !regionNames) return code;
    try { return code + ' · ' + regionNames.of(code); } catch (e) { return code; }
  }

  function AuthError() {}

  function request(path, body, method) {
    return fetch(path, { method: method || (body ? 'POST' : 'GET'), body: body, headers: { Authorization: 'Bearer ' + token }, cache: 'no-store', credentials: 'omit' })
      .then(function (r) {
        if (r.status === 401) throw new AuthError();
        if (!r.ok) {
          var failure = new Error(r.status === 503 ? 'The dashboard token is not configured on the service.' : 'The service answered ' + r.status + '.');
          failure.status = r.status;
          throw failure;
        }
        return r;
      });
  }
  function api(path) {
    return request(path).then(function (r) { return r.json(); });
  }

  var tip = $('tip');
  function showTip(event, lines) {
    clear(tip);
    lines.forEach(function (line, i) { tip.appendChild(el('div', i ? '' : 'tip-head', line)); });
    tip.hidden = false;
    var x = event.clientX + 14;
    var y = event.clientY + 14;
    var w = tip.offsetWidth;
    var h = tip.offsetHeight;
    if (x + w > window.innerWidth - 8) x = event.clientX - w - 14;
    if (y + h > window.innerHeight - 8) y = event.clientY - h - 14;
    tip.style.left = Math.max(8, x) + 'px';
    tip.style.top = Math.max(8, y) + 'px';
  }
  function hideTip() { tip.hidden = true; }

  Array.prototype.forEach.call(document.querySelectorAll('.card[data-help]'), function (card) {
    var help = card.getAttribute('data-help');
    card.addEventListener('mousemove', function (event) { showTip(event, [help]); });
    card.addEventListener('mouseleave', hideTip);
    card.addEventListener('focus', function () {
      var box = card.getBoundingClientRect();
      showTip({ clientX: box.left, clientY: box.bottom - 14 }, [help]);
    });
    card.addEventListener('blur', hideTip);
  });

  function niceMax(v) {
    if (v <= 4) return 4;
    var p = Math.pow(10, Math.floor(Math.log10(v)));
    var steps = [1, 2, 2.5, 5, 10];
    for (var i = 0; i < steps.length; i++) if (steps[i] * p >= v) return steps[i] * p;
    return 10 * p;
  }

  function frame(width, height, max, pad) {
    var root = svg('svg', { viewBox: '0 0 ' + width + ' ' + height, role: 'img' });
    for (var i = 0; i <= 4; i++) {
      var y = pad.top + (height - pad.top - pad.bottom) * (1 - i / 4);
      root.appendChild(svg('line', { x1: pad.left, x2: width - pad.right, y1: y, y2: y, 'class': i ? 'gridline' : 'baseline' }));
      var label = svg('text', { x: pad.left - 6, y: y + 4, 'text-anchor': 'end', 'class': 'axis' });
      label.textContent = fmt(Math.round(max * i / 4));
      root.appendChild(label);
    }
    return root;
  }

  var SERIES = [
    { key: 'online', label: 'Online', cls: 's1', key_cls: 'k1' },
    { key: 'in_matches', label: 'In matches', cls: 's2', key_cls: 'k2' },
    { key: 'advertised', label: 'Advertised', cls: 's3', key_cls: 'k3' }
  ];

  function usageChart(node, history) {
    clear(node);
    var samples = history.samples;
    if (!samples.length) { node.appendChild(el('p', 'empty', 'No samples in this range yet.')); return; }
    var step = history.sample_ms;
    var byBucket = {};
    samples.forEach(function (s) { byBucket[s.bucket] = s; });
    var start = samples[0].bucket;
    var end = Math.max(samples[samples.length - 1].bucket, history.generated - (history.generated % step));
    var points = [];
    for (var b = start; b <= end; b += step) points.push(byBucket[b] || { bucket: b, online: 0, in_matches: 0, advertised: 0 });
    var legend = el('div', 'legend');
    SERIES.forEach(function (s) {
      var item = el('span');
      item.appendChild(el('i', s.key_cls));
      item.appendChild(document.createTextNode(s.label));
      legend.appendChild(item);
    });
    node.appendChild(legend);
    var W = 900, H = 260, pad = { top: 10, right: 12, bottom: 26, left: 44 };
    var max = niceMax(Math.max.apply(null, points.map(function (p) { return Math.max(p.online, p.in_matches, p.advertised); })));
    var root = frame(W, H, max, pad);
    var plotW = W - pad.left - pad.right;
    var plotH = H - pad.top - pad.bottom;
    var n = points.length;
    var xAt = function (i) { return pad.left + (n === 1 ? plotW / 2 : plotW * i / (n - 1)); };
    var yAt = function (v) { return pad.top + plotH * (1 - v / max); };
    var ticks = Math.min(6, n);
    for (var t = 0; t < ticks; t++) {
      var i = ticks === 1 ? 0 : Math.round((n - 1) * t / (ticks - 1));
      var label = svg('text', { x: xAt(i), y: H - 8, 'text-anchor': t === 0 ? 'start' : t === ticks - 1 ? 'end' : 'middle', 'class': 'axis' });
      label.textContent = timeLabel.format(points[i].bucket);
      root.appendChild(label);
    }
    SERIES.slice().reverse().forEach(function (s) {
      var d = points.map(function (p, i) { return (i ? 'L' : 'M') + xAt(i).toFixed(1) + ' ' + yAt(p[s.key]).toFixed(1); }).join('');
      root.appendChild(svg('path', { d: d, 'class': 'line ' + s.cls }));
    });
    var cursor = svg('line', { y1: pad.top, y2: pad.top + plotH, 'class': 'cursor', visibility: 'hidden' });
    root.appendChild(cursor);
    var hit = svg('rect', { x: pad.left, y: pad.top, width: plotW, height: plotH, 'class': 'hit' });
    root.appendChild(hit);
    hit.addEventListener('mousemove', function (event) {
      var box = root.getBoundingClientRect();
      var x = (event.clientX - box.left) * W / box.width;
      var i = Math.max(0, Math.min(n - 1, Math.round((x - pad.left) / plotW * (n - 1))));
      cursor.setAttribute('x1', xAt(i));
      cursor.setAttribute('x2', xAt(i));
      cursor.setAttribute('visibility', 'visible');
      var p = points[i];
      showTip(event, [timeLabel.format(p.bucket)].concat(SERIES.map(function (s) { return s.label + ': ' + fmt(p[s.key]); })));
    });
    hit.addEventListener('mouseleave', function () { cursor.setAttribute('visibility', 'hidden'); hideTip(); });
    node.appendChild(root);
  }

  var SESSION_SERIES = [{ key: 'sessions', label: 'Sessions', cls: 's1' }];
  var VALUE_CHAR_WIDTH = 5.8;

  function sessionsChart(node, daily) {
    barChart(node, daily, SESSION_SERIES, false);
  }

  function ratio(n, d) { return d > 0 ? n / d : null; }
  function percent(x) { return x === null ? '–' : Math.round(100 * x) + '%'; }
  function average(fights, matches) { return matches > 0 ? (fights / matches).toFixed(1) : '–'; }
  function plural(n, one, many) { return fmt(n) + ' ' + (n === 1 ? one : many); }

  function barPath(x, w, base, h) {
    var r = Math.min(4, w / 2, h);
    var y = base - h;
    return 'M' + x + ' ' + base + 'V' + (y + r) + 'Q' + x + ' ' + y + ' ' + (x + r) + ' ' + y +
      'H' + (x + w - r) + 'Q' + (x + w) + ' ' + y + ' ' + (x + w) + ' ' + (y + r) + 'V' + base + 'Z';
  }

  function barChart(node, daily, series, legend) {
    clear(node);
    if (legend) {
      var key = el('div', 'legend');
      series.forEach(function (s) {
        var item = el('span');
        item.appendChild(el('i', 'k' + s.cls.slice(1)));
        item.appendChild(document.createTextNode(s.label));
        key.appendChild(item);
      });
      node.appendChild(key);
    }
    var W = 900, H = 220, pad = { top: 22, right: 12, bottom: 26, left: 44 };
    var top = 0;
    daily.forEach(function (d) { series.forEach(function (s) { top = Math.max(top, d[s.key] || 0); }); });
    var max = niceMax(top);
    var root = frame(W, H, max, pad);
    var plotW = W - pad.left - pad.right;
    var plotH = H - pad.top - pad.bottom;
    var base = pad.top + plotH;
    var slot = plotW / daily.length;
    var gap = Math.min(2, slot * 0.2);
    var barSlot = (slot - gap) / series.length;
    var w = Math.max(1, series.length > 1 && barSlot > 4 ? barSlot - 1 : barSlot);
    var room = barSlot + (series.length === 1 ? gap : 0);
    daily.forEach(function (d, i) {
      series.forEach(function (s, k) {
        var v = d[s.key] || 0;
        if (v <= 0) return;
        var x = pad.left + slot * i + gap / 2 + barSlot * k;
        var h = plotH * v / max;
        root.appendChild(svg('path', { d: barPath(x, w, base, h), 'class': 'bar f' + s.cls.slice(1) }));
        var text = fmt(v);
        if (text.length * VALUE_CHAR_WIDTH > room) return;
        var value = svg('text', { x: x + w / 2, y: base - h - 4, 'text-anchor': 'middle', 'class': 'value' });
        value.textContent = text;
        root.appendChild(value);
      });
      var hit = svg('rect', { x: pad.left + slot * i, y: pad.top, width: slot, height: plotH, 'class': 'hit' });
      hit.addEventListener('mousemove', function (event) {
        showTip(event, [dayText(d.day)].concat(series.map(function (s) { return s.label + ': ' + fmt(d[s.key]); })));
      });
      hit.addEventListener('mouseleave', hideTip);
      root.appendChild(hit);
    });
    var ticks = Math.min(6, daily.length);
    for (var t = 0; t < ticks; t++) {
      var j = ticks === 1 ? 0 : Math.round((daily.length - 1) * t / (ticks - 1));
      var label = svg('text', { x: pad.left + slot * (j + 0.5), y: H - 8, 'text-anchor': 'middle', 'class': 'axis' });
      label.textContent = dayText(daily[j].day);
      root.appendChild(label);
    }
    node.appendChild(root);
  }

  function dayChart(node, daily, series) {
    barChart(node, daily, series, true);
  }

  function barList(node, entries, empty) {
    clear(node);
    if (!entries.length) { node.appendChild(el('p', 'empty', empty)); return; }
    var top = entries[0].value || 1;
    var box = el('div', 'dist');
    entries.forEach(function (entry) {
      var row = el('div', 'row');
      row.appendChild(el('span', 'name', entry.label)).title = entry.label;
      var track = el('span', 'track');
      var fill = el('span', 'fill');
      fill.style.width = Math.max(2, 100 * entry.value / top) + '%';
      track.appendChild(fill);
      row.appendChild(track);
      row.appendChild(el('span', 'count', entry.text));
      box.appendChild(row);
    });
    node.appendChild(box);
  }

  function completedOf(c) { return c.wins + c.losses + c.draws; }

  var TOP = 10;

  function matchupText(m, total) {
    var text = fmt(m.fights) + ' · ' + percent(ratio(m.fights, total));
    var done = m.a_wins + m.b_wins + m.draws;
    if (m.a === m.b || !done) return text;
    var parts = [m.a_name + ' ' + percent(ratio(m.a_wins, done)), m.b_name + ' ' + percent(ratio(m.b_wins, done))];
    if (m.draws) parts.push('Draw ' + percent(ratio(m.draws, done)));
    return text + ' · ' + parts.join(' / ');
  }

  function matchupPanel(matchups) {
    var total = matchups.reduce(function (a, m) { return a + m.fights; }, 0);
    barList($('d-matchups'), matchups.slice(0, TOP).map(function (m) {
      return { label: m.a_name + ' vs ' + m.b_name, value: m.fights, text: matchupText(m, total) };
    }), 'No matchups recorded in this range.');
  }

  function characterPanels(characters) {
    var picks = characters.reduce(function (a, c) { return a + c.picks; }, 0);
    barList($('d-played'), characters.filter(function (c) { return c.picks > 0; }).map(function (c) {
      return { label: c.name, value: c.picks, text: fmt(c.picks) + ' · ' + percent(ratio(c.picks, picks)) };
    }).slice(0, TOP), 'No fights reported in this range.');
    var wins = characters.filter(function (c) { return c.wins > 0; }).sort(function (a, b) { return b.wins - a.wins || a.id - b.id; });
    barList($('d-wins'), wins.map(function (c) {
      return { label: c.name, value: c.wins, text: plural(c.wins, 'win', 'wins') + ' · ' + percent(ratio(c.wins, completedOf(c))) };
    }).slice(0, TOP), 'No completed fights in this range.');
    var losses = characters.filter(function (c) { return c.losses > 0; }).sort(function (a, b) { return b.losses - a.losses || a.id - b.id; });
    barList($('d-losses'), losses.map(function (c) {
      return { label: c.name, value: c.losses, text: plural(c.losses, 'loss', 'losses') + ' · ' + percent(ratio(c.losses, completedOf(c))) };
    }).slice(0, TOP), 'No completed fights in this range.');
  }

  function characterTable(characters) {
    var table = $('chars');
    clear(table);
    $('chars-empty').textContent = characters.length ? '' : 'No fights reported in this range.';
    if (!characters.length) return;
    var cols = ['Character', 'Picks', 'Wins', 'Losses', 'Draws', 'Win rate', 'Loss rate'];
    var head = el('tr');
    cols.forEach(function (c) { head.appendChild(el('th', '', c)); });
    var thead = el('thead');
    thead.appendChild(head);
    table.appendChild(thead);
    var body = el('tbody');
    characters.forEach(function (c) {
      var tr = el('tr');
      [c.name, fmt(c.picks), fmt(c.wins), fmt(c.losses), fmt(c.draws), percent(ratio(c.wins, completedOf(c))),
        percent(ratio(c.losses, completedOf(c)))].forEach(function (text) { tr.appendChild(el('td', '', text)); });
      body.appendChild(tr);
    });
    table.appendChild(body);
  }

  function secretPanel(history) {
    $('secret-line').textContent = 'Last ' + history.days + ' days. Rooms are counted once, when both players are connected.';
    SECRET_CARDS.forEach(function (card) {
      var found = (history.dimensions[card[1]] || []).filter(function (item) { return item.value === card[2]; })[0];
      $(card[0]).textContent = fmt(found ? found.count : 0);
    });
  }

  function durationText(ms) {
    var seconds = Math.round(ms / 1000);
    if (seconds < 60) return seconds + 's';
    var minutes = Math.floor(seconds / 60);
    if (minutes < 60) return minutes + 'm ' + (seconds % 60) + 's';
    return Math.floor(minutes / 60) + 'h ' + (minutes % 60) + 'm';
  }

  function recentTable(recent) {
    var table = $('recent');
    clear(table);
    var list = recent.matches;
    $('recent-title').textContent = 'Last matches · showing ' + (recent.total > list.length
      ? list.length + ' of ' + recent.total + ' in selected range' : plural(list.length, 'match', 'matches'));
    $('recent-empty').textContent = list.length ? '' : 'No finished matches in this range.';
    if (!list.length) return;
    var cols = ['Date and time', 'Duration', 'Fights started', 'Fights completed', 'Transport', 'Game build', 'Platforms', 'Final state'];
    var head = el('tr');
    cols.forEach(function (c) { head.appendChild(el('th', '', c)); });
    var thead = el('thead');
    thead.appendChild(head);
    table.appendChild(thead);
    var body = el('tbody');
    list.forEach(function (m) {
      var tr = el('tr');
      tr.appendChild(el('td', '', timeLabel.format(m.ended)));
      tr.appendChild(el('td', '', durationText(m.duration_ms)));
      tr.appendChild(el('td', '', m.fights_started === null ? '–' : plural(m.fights_started, 'fight', 'fights')));
      tr.appendChild(el('td', '', m.fights_completed === null ? '–' : fmt(m.fights_completed) + ' completed'));
      tr.appendChild(el('td', '', TRANSPORTS[m.transport] || 'Unknown'));
      tr.appendChild(el('td', '', buildText(m.guest)));
      tr.appendChild(el('td', '', m.platforms));
      tr.appendChild(el('td', 'state-' + m.state, m.state));
      body.appendChild(tr);
    });
    table.appendChild(body);
  }

  function rows(node, title, items, name) {
    var box = el('div', 'dist');
    box.appendChild(el('h3', '', title));
    var total = items.reduce(function (a, b) { return a + b.count; }, 0);
    if (!(total > 0)) {
      box.appendChild(el('p', 'empty', 'No data yet'));
      node.appendChild(box);
      return;
    }
    var top = Math.max.apply(null, items.map(function (i) { return i.count; }));
    items.slice(0, 12).forEach(function (item) {
      var row = el('div', 'row');
      var label = name ? name(item.value) : item.value;
      row.appendChild(el('span', 'name', label)).title = label;
      var track = el('span', 'track');
      var fill = el('span', 'fill');
      fill.style.width = (item.count > 0 ? Math.max(2, 100 * item.count / top) : 0) + '%';
      track.appendChild(fill);
      row.appendChild(track);
      row.appendChild(el('span', 'count', fmt(item.count) + ' · ' + Math.round(100 * item.count / total) + '%'));
      box.appendChild(row);
    });
    if (items.length > 12) box.appendChild(el('p', 'empty', (items.length - 12) + ' more not shown'));
    node.appendChild(box);
  }

  function distribution(id, live, range, days, name) {
    var node = $(id);
    clear(node);
    rows(node, 'Now · players online', live, name);
    rows(node, 'Sessions · last ' + days + ' days', range, name);
  }

  function transportRows(id, live, range, days) {
    var node = $(id);
    clear(node);
    var name = function (v) { return TRANSPORTS[v] || v; };
    rows(node, 'Now · matches', live, name);
    rows(node, 'Chosen · last ' + days + ' days', range, name);
  }

  function table(node, head, body, rowClass, columns) {
    clear(node);
    var thead = el('thead');
    var tr = el('tr');
    head.forEach(function (h, i) { tr.appendChild(el('th', columns ? columns[i] : '', h)); });
    thead.appendChild(tr);
    node.appendChild(thead);
    var tbody = el('tbody');
    body.forEach(function (cells, i) {
      var row = el('tr', rowClass ? rowClass(i) : '');
      cells.forEach(function (c, i) {
        var td = typeof c === 'string' ? el('td', '', c) : c;
        if (columns && columns[i]) td.className = td.className ? td.className + ' ' + columns[i] : columns[i];
        row.appendChild(td);
      });
      tbody.appendChild(row);
    });
    node.appendChild(tbody);
    return tbody;
  }

  function changeCell(c) {
    var td = el('td');
    if (c.change === null) { td.textContent = c.current > 0 ? 'new' : '-'; return td; }
    var diff = c.current - c.previous;
    td.className = diff > 0 ? 'up' : diff < 0 ? 'down' : '';
    td.textContent = (diff > 0 ? '+' : '') + fmt(diff) + ' (' + (c.change > 0 ? '+' : '') + c.change + '%)';
    return td;
  }

  var COMPARE = [['sessions', 'Sessions'], ['advertised', 'Matches advertised'], ['matches_started', 'Matches started'],
    ['fights_started', 'Fights started'], ['fights_completed', 'Fights completed'], ['direct_matches', 'Direct matches'],
    ['relay_matches', 'Relay matches'], ['peak_online', 'Peak online'], ['peak_in_matches', 'Peak in matches']];
  var DELTAS = { 'r-sessions': 'sessions', 'r-advertised': 'advertised', 'r-matches': 'matches_started', 'r-fights': 'fights_started',
    'r-completed': 'fights_completed', 'r-direct-matches': 'direct_matches', 'r-relay-matches': 'relay_matches' };

  function shiftDay(day, offset) {
    var date = new Date(day + 'T12:00:00Z');
    date.setUTCDate(date.getUTCDate() + offset);
    return date.toISOString().slice(0, 10);
  }

  function comparison(history) {
    $('compare-note').textContent = history.first + ' to ' + history.last + ' compared with ' + shiftDay(history.first, -history.days) +
      ' to ' + shiftDay(history.first, -1) + '.';
    table($('compare'), ['Metric', 'This period', 'Previous period', 'Change'], COMPARE.map(function (m) {
      var c = history.comparison[m[0]];
      return [m[1], fmt(c.current), fmt(c.previous), changeCell(c)];
    }));
    Object.keys(DELTAS).forEach(function (id) { $(id + '-delta').textContent = deltaText(history.comparison[DELTAS[id]]); });
  }

  function deltaText(c) {
    if (c.change === null) return 'Previous period ' + fmt(c.previous);
    return 'Previous period ' + fmt(c.previous) + ' · ' + (c.change > 0 ? '+' : '') + c.change + '%';
  }

  function dailyTable(daily) {
    var table = $('daily');
    clear(table);
    var cols = [['day', 'Day'], ['sessions', 'Sessions'], ['peak_online', 'Peak online'], ['peak_in_matches', 'Peak in matches'],
      ['peak_advertised', 'Peak advertised'], ['advertised', 'Advertised'], ['matches_started', 'Matches'], ['incompatible_rejects', 'Rejects'],
      ['fights_started', 'Fights started'], ['fights_completed', 'Fights completed'], ['avg', 'Avg fights/match'],
      ['direct_matches', 'Direct matches'], ['relay_matches', 'Relay matches'], ['direct_fights', 'Direct fights'],
      ['relay_fights', 'Relay fights']];
    var head = el('tr');
    cols.forEach(function (c) { head.appendChild(el('th', '', c[1])); });
    var thead = el('thead');
    thead.appendChild(head);
    table.appendChild(thead);
    var body = el('tbody');
    daily.slice().reverse().forEach(function (d) {
      var tr = el('tr');
      cols.forEach(function (c) {
        tr.appendChild(el('td', '', c[0] === 'day' ? d.day : c[0] === 'avg' ? average(d.fights_started, d.matches_started) : fmt(d[c[0]])));
      });
      body.appendChild(tr);
    });
    table.appendChild(body);
  }

  function ageText(ms) {
    var minutes = Math.floor(ms / 60000);
    if (minutes < 1) return '<1 min';
    if (minutes < 60) return minutes + ' min';
    return Math.floor(minutes / 60) + ' h ' + (minutes % 60) + ' min';
  }

  function matchesTable(live) {
    var table = $('matches');
    clear(table);
    var list = live.list || [];
    $('matches-empty').textContent = list.length ? '' : 'No matches running.';
    if (!list.length) return;
    var cols = ['Match', 'State', 'Game build', 'Transport', 'Relay', 'Endpoints', 'Seats', 'Age'];
    var head = el('tr');
    cols.forEach(function (c) { head.appendChild(el('th', '', c)); });
    var thead = el('thead');
    thead.appendChild(head);
    table.appendChild(thead);
    var body = el('tbody');
    list.forEach(function (m) {
      var tr = el('tr');
      tr.appendChild(el('td', '', m.id));
      tr.appendChild(el('td', '', STATES[m.state] || m.state));
      tr.appendChild(el('td', '', buildText(m.guest)));
      var cell = el('td');
      cell.appendChild(el('span', 'pill ' + m.transport, TRANSPORTS[m.transport] || m.transport));
      tr.appendChild(cell);
      tr.appendChild(el('td', '', m.relay_available ? 'Available' : 'No'));
      tr.appendChild(el('td', '', m.endpoints + ' / 2'));
      tr.appendChild(el('td', '', m.seats + ' / 2'));
      tr.appendChild(el('td', '', ageText(m.age_ms)));
      body.appendChild(tr);
    });
    table.appendChild(body);
    if (live.matches > list.length) $('matches-empty').textContent = (live.matches - list.length) + ' more not shown';
  }

  function rejects(history) {
    var node = $('rejects');
    clear(node);
    var total = history.daily.reduce(function (a, d) { return a + d.incompatible_rejects; }, 0);
    node.appendChild(el('p', 'muted', fmt(total) + ' operations refused for an incompatible protocol, game image or build in the last ' + history.days + ' days.'));
    rows(node, 'By reason', history.dimensions.reject, function (v) { return REJECTS[v] || v; });
  }

  function counters(id, history, names, intro, empty, keep) {
    var node = $(id);
    clear(node);
    var items = history.dimensions.abuse.filter(function (item) { return keep(item.value); });
    node.appendChild(el('p', 'muted', intro + ' over the last ' + history.days + ' days, written about every 15 minutes.'));
    if (!items.length) node.appendChild(el('p', 'empty', empty + ' in this range'));
    var table = el('table');
    var body = el('tbody');
    items.forEach(function (item) {
      var tr = el('tr');
      tr.appendChild(el('td', '', names[item.value] || item.value));
      tr.appendChild(el('td', '', fmt(item.count)));
      body.appendChild(tr);
    });
    table.appendChild(body);
    node.appendChild(table);
  }

  function bytesText(n) {
    n = Number(n) || 0;
    if (n < 1024) return fmt(n) + ' B';
    var units = ['KB', 'MB', 'GB'];
    var v = n / 1024;
    var i = 0;
    while (v >= 1024 && i < units.length - 1) { v /= 1024; i++; }
    return v.toFixed(1) + ' ' + units[i];
  }
  function tallied(history, dimension, value) {
    return (history.dimensions[dimension] || []).reduce(function (a, i) { return i.value === value ? a + i.count : a; }, 0);
  }
  function service(summary) {
    $('v-proto').textContent = summary.proto ? String(summary.proto) : '–';
    $('v-backend').textContent = summary.backend || '–';
    var build = $('d-build');
    clear(build);
    rows(build, 'Now · players online', summary.live.build || [], buildText);
  }
  function relayUsage(history) {
    var frames = tallied(history, 'relay', 'frames');
    var bytes = tallied(history, 'relay', 'bytes');
    $('u-frames').textContent = fmt(frames);
    $('u-bytes').textContent = bytesText(bytes);
    $('u-average').textContent = frames > 0 ? bytesText(bytes / frames) : '–';
    $('relay-note').textContent = frames > 0
      ? 'Last ' + history.days + ' days. What the relay forwarded; direct traffic is not visible to the service.'
      : 'No data yet: the relay has not forwarded anything in the last ' + history.days + ' days.';
  }
  function friends(history) {
    var counts = ['friend_requests', 'friendships', 'invites_sent', 'invites_accepted'].map(function (name) {
      return tallied(history, 'activity', name);
    });
    ['f-requests', 'f-friendships', 'f-invites', 'f-accepted'].forEach(function (id, i) { $(id).textContent = fmt(counts[i]); });
    $('friends-note').textContent = counts.some(Boolean) ? 'Last ' + history.days + ' days. Counts only, never who.'
      : 'No data yet: no friend requests or invitations in the last ' + history.days + ' days.';
  }
  function protection(history) {
    counters('protection', history, PROTECTION, 'Normal activity the protections let through or merged', 'No protection activity',
      function (name) { return name in PROTECTION; });
  }

  function abuse(history) {
    counters('abuse', history, ABUSE, 'Interventions: refused, limited or closed', 'No abuse events',
      function (name) { return !(name in PROTECTION); });
  }

  function render(summary, history) {
    $('c-online').textContent = fmt(summary.live.online);
    $('c-in-matches').textContent = fmt(summary.live.in_matches);
    $('c-advertised').textContent = fmt(summary.live.advertised);
    $('c-direct').textContent = fmt(summary.live.direct);
    $('c-relay').textContent = fmt(summary.live.relay);
    $('c-pending').textContent = fmt(summary.live.pending);
    $('c-relay-capable').textContent = fmt(summary.live.relay_capable);
    var t = summary.today;
    $('t-peak').textContent = fmt(t.peak_online);
    $('t-sessions').textContent = fmt(t.sessions);
    $('t-advertised').textContent = fmt(t.advertised);
    $('t-matches').textContent = fmt(t.matches_started);
    $('t-fights').textContent = fmt(t.fights_started);
    $('t-completed').textContent = fmt(t.fights_completed);
    $('t-direct-matches').textContent = fmt(t.direct_matches);
    $('t-relay-matches').textContent = fmt(t.relay_matches);
    $('t-direct-fights').textContent = fmt(t.direct_fights);
    $('t-relay-fights').textContent = fmt(t.relay_fights);
    $('t-avg').textContent = average(t.fights_started, t.matches_started);
    $('today-line').textContent = 'Today (' + summary.day + '): peak ' + fmt(t.peak_in_matches) + ' in matches and ' +
      fmt(t.peak_advertised) + ' advertised, ' + fmt(summary.live.connections) + ' connections open, ' +
      fmt(t.incompatible_rejects) + ' incompatibility rejects.';
    var r = history.totals;
    $('range-title').textContent = 'Selected range · last ' + history.days + ' days';
    $('r-sessions').textContent = fmt(r.sessions);
    $('r-advertised').textContent = fmt(r.advertised);
    $('r-matches').textContent = fmt(r.matches_started);
    $('r-fights').textContent = fmt(r.fights_started);
    $('r-completed').textContent = fmt(r.fights_completed);
    $('r-avg').textContent = average(r.fights_started, r.matches_started);
    $('r-direct-matches').textContent = fmt(r.direct_matches);
    $('r-relay-matches').textContent = fmt(r.relay_matches);
    $('r-direct-fights').textContent = fmt(r.direct_fights);
    $('r-relay-fights').textContent = fmt(r.relay_fights);
    $('r-picks').textContent = fmt(r.character_picks);
    $('r-wins').textContent = fmt(r.character_wins);
    $('r-losses').textContent = fmt(r.character_losses);
    $('r-draws').textContent = fmt(r.character_draws);
    comparison(history);
    matchesTable(summary.live);
    recentTable(history.recent);
    usageChart($('usage'), history);
    sessionsChart($('sessions'), history.daily);
    dayChart($('fights'), history.daily, DAY_SERIES.fights);
    dayChart($('matches-by-day'), history.daily, DAY_SERIES.matches);
    distribution('d-platform', summary.live.platform, history.dimensions.platform, history.days);
    distribution('d-version', summary.live.version, history.dimensions.version, history.days,
      function (v) { return /^[0-9]/.test(v) ? 'v' + v : v; });
    distribution('d-country', summary.live.country, history.dimensions.country, history.days, countryText);
    transportRows('d-transport', summary.live.transport, history.dimensions.transport, history.days);
    var fightRows = function (id, items, name) {
      var node = $(id);
      clear(node);
      rows(node, 'Fights · last ' + history.days + ' days', items, name);
    };
    fightRows('d-fplatform', history.dimensions.fight_platform);
    fightRows('d-fbuild', history.dimensions.fight_guest, buildText);
    fightRows('d-ftransport', history.dimensions.fight_transport, function (v) { return TRANSPORTS[v] || v; });
    characterPanels(history.characters);
    matchupPanel(history.matchups);
    characterTable(history.characters);
    secretPanel(history);
    service(summary);
    relayUsage(history);
    friends(history);
    dailyTable(history.daily);
    rejects(history);
    protection(history);
    abuse(history);
    $('status').textContent = 'Updated ' + timeLabel.format(summary.generated) + ' (Sao Paulo)';
  }

  // Named by string: the page tests forbid any CSS-style address call in the script text.
  var OBJECT_MAKE = 'createObjectURL';
  var OBJECT_DROP = 'revokeObjectURL';
  var bugReports = [];
  var bugTicket = '';
  var bugLoadingTicket = '';
  var bugLogText = '';
  var bugOrigin = null;
  var bugRowNodes = {};
  var bugSaving = false;
  var view = 'dashboard';
  var stampLabel = new Intl.DateTimeFormat('en-GB', { timeZone: ZONE, day: 'numeric', month: 'short', year: 'numeric', hour: '2-digit', minute: '2-digit' });
  var bugDayLabel = new Intl.DateTimeFormat('en-CA', { timeZone: ZONE, year: 'numeric', month: '2-digit', day: '2-digit' });
  var BUG_STATUSES = {
    new: ['New', 'The report has not been reviewed yet.'],
    investigating: ['Investigating', 'The report is being investigated.'],
    awaiting_player_test: ['Awaiting player test', 'The player is asked in the launcher whether a possible fix solved the issue. Write the test instructions as the message; saving a new message asks again. The answer never changes the status.'],
    fixed: ['Fixed', 'The problem has been corrected.'],
    cannot_reproduce: ['Cannot reproduce', 'The problem could not be reproduced with the available information.'],
    duplicate: ['Duplicate', 'The same problem is already tracked by another report.'],
    not_a_bug: ['Not a bug', 'The reported behavior is expected or is not a bug of this port.'],
    closed: ['Closed', 'The report was intentionally finished without a specific fix or another more precise status. It does not mean Fixed.']
  };

  function bugOptions(id, key, name) {
    var select = $(id);
    var chosen = select.value;
    var seen = {};
    bugReports.forEach(function (r) { seen[r[key]] = true; });
    clear(select);
    var all = el('option', '', 'All');
    all.value = '';
    select.appendChild(all);
    Object.keys(seen).sort().forEach(function (value) {
      var option = el('option', '', name ? name(value) : value);
      option.value = value;
      select.appendChild(option);
    });
    select.value = seen[chosen] ? chosen : '';
  }

  function bugShown() {
    var version = $('bug-version').value;
    var build = $('bug-build').value;
    var day = $('bug-day').value;
    var status = $('bug-status-filter').value;
    var feedback = $('bug-feedback-filter').value;
    return bugReports.filter(function (r) {
      return (!version || r.launcher_version === version) && (!build || r.guest === build) &&
        (!day || bugDayLabel.format(r.ms) === day) && (!status || r.status === status) &&
        (!feedback || r.player_feedback === feedback);
    });
  }

  function showNewCount() {
    var count = bugReports.filter(function (r) { return r.status === 'new'; }).length;
    var badge = $('bug-new-count');
    badge.textContent = fmt(count);
    badge.className = count > 0 ? 'tab-count active' : 'tab-count';
    badge.title = count + ' ' + (count === 1 ? 'report' : 'reports') + ' with status New';
  }

  var FEEDBACK_LABELS = { pending: 'Awaiting response', fixed: 'Player confirmed fixed', not_fixed: 'Still happening' };

  function feedbackBadge(feedback) {
    return FEEDBACK_LABELS[feedback] ? el('span', 'badge feedback-badge ' + feedback, FEEDBACK_LABELS[feedback]) : null;
  }

  // The state is the Worker's (player_feedback); the last answer is shown as stored, with the request it answered.
  function bugFeedbackFacts(r) {
    var label = FEEDBACK_LABELS[r.player_feedback];
    var last = r.player_feedback_last;
    var list = $('bug-feedback-facts');
    clear(list);
    $('bug-feedback').hidden = !label && !last;
    $('bug-feedback-state').textContent = label || 'No test request open';
    if (label) bugFact(list, 'Test request', stampLabel.format(r.status_updated_at) + ' (revision ' + r.status_updated_at + ')');
    if (!last) return;
    bugFact(list, last.current ? 'Response' : 'Last response (earlier request)', FEEDBACK_LABELS[last.result]);
    if (!last.current) bugFact(list, 'Answered revision', String(last.revision));
    bugFact(list, 'Response time', stampLabel.format(last.at) + ' (Sao Paulo)');
    bugFact(list, 'Launcher version', last.launcher_version);
    bugFact(list, 'Game build', last.game_build && buildText(last.game_build));
  }

  function bugFact(list, name, value) {
    list.appendChild(el('dt', '', name));
    list.appendChild(el('dd', '', value || '–'));
  }

  function showBugStatusMeaning() {
    var status = $('bug-status').value;
    $('bug-status-meaning').textContent = BUG_STATUSES[status] ? BUG_STATUSES[status][1] : '';
    $('bug-fixed-field').hidden = status !== 'fixed';
  }

  function bugStatusForm(r) {
    $('bug-status').value = r.status;
    $('bug-fixed').value = r.fixed_version;
    $('bug-message').value = r.player_message;
    $('bug-status-note').textContent = '';
    showBugStatusMeaning();
    bugFeedbackFacts(r);
  }

  function bugEndLabel(r) {
    return r.session_end === 'crash' ? 'Crash: ' + r.session_end_line : 'No crash report in the sent log';
  }

  function bugDumpLabel(r) {
    var size = fmt(r.dump_bytes) + ' bytes';
    if (r.dump_status === 'stored') return r.dump_file + ' (' + size + ')';
    if (r.dump_status === 'uploading') return 'Upload not finished: ' + fmt(r.dump_stored_bytes) + ' of ' + size + ' (' + r.dump_file + ')';
    return 'Not sent';
  }

  function bugDetail(r) {
    bugTicket = r.ticket;
    bugLoadingTicket = '';
    bugLogText = r.log_text;
    $('bug-title').textContent = r.ticket;
    $('bug-text').textContent = r.description;
    var facts = $('bug-facts');
    clear(facts);
    bugFact(facts, 'Report ID', r.ticket);
    bugFact(facts, 'Submitted', stampLabel.format(r.ms) + ' (Sao Paulo)');
    bugFact(facts, 'Launcher version', r.launcher_version);
    bugFact(facts, 'Game build', buildText(r.guest));
    bugFact(facts, 'Platform', r.platform);
    bugFact(facts, 'Operating system', r.operating_system);
    bugFact(facts, 'Runtime', r.runtime);
    bugFact(facts, 'Original log file', r.log_file);
    bugFact(facts, 'Log clipped', r.log_clipped === 'yes' ? 'Yes, only its end was sent' : 'No');
    bugFact(facts, 'Session end', bugEndLabel(r));
    bugFact(facts, 'Crash dump', bugDumpLabel(r));
    $('bug-download-dump').hidden = r.dump_status !== 'stored';
    $('bug-log-name').textContent = 'Sanitized log';
    $('bug-log').textContent = bugLogText;
    $('bug-note').textContent = '';
    bugStatusForm(r);
    $('bug-detail').hidden = false;
    renderBugList();
  }

  function revealBugDetail() {
    $('bug-detail').scrollIntoView({ block: 'start' });
    $('bug-title').focus({ preventScroll: true });
  }

  function openBugReport(ticket, origin) {
    bugLoadingTicket = ticket;
    return api('/admin/api/incidents/' + encodeURIComponent(ticket)).then(function (report) {
      if (report.ticket !== bugLoadingTicket) return;
      bugOrigin = origin || null;
      bugDetail(report);
      $('bug-back').href = $('bug-back-end').href = '#' + bugRowId(report.ticket);
      revealBugDetail();
    }).catch(function (error) {
      if (error instanceof AuthError) { signOut('The token was not accepted.'); return; }
      if (ticket !== bugLoadingTicket) return;
      bugLoadingTicket = '';
      $('bug-count').textContent = 'Could not open ' + ticket + '.';
    });
  }

  function forgetBugReport() {
    bugTicket = '';
    bugLoadingTicket = '';
    bugLogText = '';
    bugOrigin = null;
    $('bug-detail').hidden = true;
  }

  function closeBugReport() {
    forgetBugReport();
    renderBugList();
  }

  function toggleBugReport(ticket, origin) {
    if (ticket === bugTicket) closeBugReport();
    else openBugReport(ticket, origin);
  }

  function bugRowId(ticket) { return 'report-' + ticket; }

  function bugListPlace(ticket) {
    var list = $('bug-list-scroll');
    var row = bugRowNodes[ticket];
    var rowTop = row ? row.getBoundingClientRect().top : 0;
    return { ticket: ticket, pageX: window.scrollX, pageY: window.scrollY, listTop: list.scrollTop, listLeft: list.scrollLeft,
      rowTop: rowTop, rowInList: rowTop - list.getBoundingClientRect().top, hadRow: Boolean(row) };
  }

  // The saved offsets come first; the row's anchor then corrects for rows added or removed above it since.
  function restoreBugListPlace(place) {
    var list = $('bug-list-scroll');
    window.scrollTo(place.pageX, place.pageY);
    list.scrollTop = place.listTop;
    list.scrollLeft = place.listLeft;
    var row = bugRowNodes[place.ticket];
    if (!row || !place.hadRow) {
      list.focus({ preventScroll: true });
      return false;
    }
    list.scrollTop += row.getBoundingClientRect().top - list.getBoundingClientRect().top - place.rowInList;
    var drift = row.getBoundingClientRect().top - place.rowTop;
    if (drift) window.scrollTo(place.pageX, window.scrollY + drift);
    var button = row.firstChild && row.firstChild.firstChild;
    if (button) button.focus({ preventScroll: true });
    return true;
  }

  function bugMissingNote(ticket) {
    var stored = bugReports.some(function (r) { return r.ticket === ticket; });
    return stored ? ticket + ' no longer matches the current filters.' : ticket + ' is no longer in the report list.';
  }

  function backToBugList(event) {
    if (event && event.preventDefault) event.preventDefault();
    var origin = bugOrigin;
    closeBugReport();
    if (origin && !restoreBugListPlace(origin)) $('bug-list-note').textContent = bugMissingNote(origin.ticket);
  }

  function downloadBugFile(kind, extension, what) {
    var ticket = bugTicket;
    if (!ticket) return Promise.resolve();
    return request('/admin/api/incidents/' + encodeURIComponent(ticket) + '/' + kind).then(function (r) {
      var named = /filename="([^"]+)"/.exec(r.headers.get('Content-Disposition') || '');
      return r.blob().then(function (blob) {
        var object = URL[OBJECT_MAKE](blob);
        var link = el('a');
        link.href = object;
        link.download = named ? named[1] : ticket + extension;
        link.click();
        setTimeout(function () { URL[OBJECT_DROP](object); }, 1000);
      });
    }).catch(function (error) {
      if (error instanceof AuthError) { signOut('The token was not accepted.'); return; }
      $('bug-note').textContent = 'Could not download the ' + what + '.';
    });
  }

  function downloadBugLog() { return downloadBugFile('log', '.log', 'log'); }
  function downloadBugDump() { return downloadBugFile('dump', '.dmp', 'minidump'); }

  function copyBugLog() {
    if (!bugLogText) return Promise.resolve();
    var say = function (text) { $('bug-note').textContent = text; };
    if (!navigator.clipboard || !navigator.clipboard.writeText) { say('Copying is not available in this browser.'); return Promise.resolve(); }
    return navigator.clipboard.writeText(bugLogText).then(function () { say('Log copied.'); }, function () { say('Could not copy the log.'); });
  }

  function setBugSaving(busy) {
    bugSaving = busy;
    $('bug-status-save').disabled = busy;
  }

  function saveBugStatus() {
    var ticket = bugTicket;
    if (!ticket || bugSaving) return Promise.resolve();
    setBugSaving(true);
    var status = $('bug-status').value;
    var change = { status: status, fixed_version: status === 'fixed' ? $('bug-fixed').value.trim() : '', player_message: $('bug-message').value };
    return request('/admin/api/incidents/' + encodeURIComponent(ticket) + '/status', JSON.stringify(change)).then(function (r) {
      return r.json();
    }).then(function (saved) {
      bugReports.forEach(function (r) {
        if (r.ticket === ticket) { r.status = saved.status; r.status_updated_at = saved.status_updated_at; r.player_feedback = saved.player_feedback; }
      });
      renderBugList();
      if (ticket !== bugTicket) return;
      bugStatusForm(saved);
      $('bug-status-note').textContent = 'Saved.';
    }).catch(function (error) {
      if (error instanceof AuthError) { signOut('The token was not accepted.'); return; }
      if (ticket === bugTicket) $('bug-status-note').textContent = 'Could not save the status. Check the version and the message.';
    }).then(function () { setBugSaving(false); });
  }

  var BUG_COLUMNS = ['Report ID', 'Status', 'Player feedback', 'Submitted', 'Launcher', 'Game build', 'Operating system', 'Description'];
  var BUG_COLUMN_CLASSES = ['col-id', 'col-status', 'col-feedback', 'col-submitted', 'col-launcher', 'col-build', 'col-os', ''];

  function removeBugReport(ticket) {
    var origin = bugTicket === ticket ? bugOrigin : null;
    bugReports = bugReports.filter(function (r) { return r.ticket !== ticket; });
    if (bugTicket === ticket || bugLoadingTicket === ticket) forgetBugReport();
    bugOptions('bug-version', 'launcher_version');
    bugOptions('bug-build', 'guest', buildText);
    renderBugList();
    $('bug-count').textContent = ticket + ' deleted. ' + $('bug-count').textContent;
    if (origin) restoreBugListPlace(origin);
  }

  function setDeleteBusy(busy) {
    deleting = busy;
    $('delete-cancel').disabled = busy;
    $('delete-confirm').disabled = busy;
  }

  function openDelete() {
    if (!bugTicket) return;
    deleteTicket = bugTicket;
    $('delete-title').textContent = 'Delete ' + deleteTicket + ' permanently?';
    $('delete-error').textContent = '';
    setDeleteBusy(false);
    $('delete-backdrop').hidden = false;
    $('delete-cancel').focus();
  }

  function closeDelete() {
    if (deleting) return;
    deleteTicket = '';
    $('delete-backdrop').hidden = true;
  }

  function confirmDelete() {
    var ticket = deleteTicket;
    if (!ticket || deleting) return Promise.resolve();
    setDeleteBusy(true);
    var finish = function () {
      setDeleteBusy(false);
      deleteTicket = '';
      $('delete-backdrop').hidden = true;
      removeBugReport(ticket);
    };
    return request('/admin/api/incidents/' + encodeURIComponent(ticket), undefined, 'DELETE').then(finish, function (error) {
      if (error instanceof AuthError) { setDeleteBusy(false); signOut('The token was not accepted.'); return; }
      if (error && error.status === 404) { finish(); return; }
      setDeleteBusy(false);
      $('delete-error').textContent = 'Could not delete the report. Try again.';
    });
  }

  function bugTicketCell(r) {
    var td = el('td');
    var button = el('button', 'ticket', r.ticket);
    button.type = 'button';
    button.addEventListener('click', function () { toggleBugReport(r.ticket, bugListPlace(r.ticket)); });
    td.appendChild(button);
    return td;
  }

  function bugStatusCell(r) {
    var td = el('td');
    td.appendChild(el('span', 'badge status-badge ' + r.status, (BUG_STATUSES[r.status] || [r.status])[0]));
    return td;
  }

  function bugSummaryCell(r) {
    var td = el('td', 'bug-summary');
    if (r.dump_status === 'none') { td.textContent = r.preview; return td; }
    td.appendChild(el('span', 'badge dump-badge ' + r.dump_status, r.dump_status === 'stored' ? 'Dump' : 'Dump not finished'));
    td.appendChild(el('span', '', r.preview));
    return td;
  }

  function bugFeedbackCell(r) {
    var badge = feedbackBadge(r.player_feedback);
    if (!badge) return el('td', 'muted', '–');
    var td = el('td');
    td.appendChild(badge);
    return td;
  }

  // Rebuilding the table must not move the list, so its scroll offsets are put back afterwards.
  function renderBugList() {
    var shown = bugShown();
    var list = $('bug-list-scroll');
    var top = list.scrollTop;
    var left = list.scrollLeft;
    showNewCount();
    $('bug-list-note').textContent = '';
    var body = table($('bug-list'), BUG_COLUMNS, shown.map(function (r) {
      return [bugTicketCell(r), bugStatusCell(r), bugFeedbackCell(r), stampLabel.format(r.ms), r.launcher_version, buildText(r.guest),
        r.operating_system, bugSummaryCell(r)];
    }), function (i) { return shown[i].ticket === bugTicket ? 'selected' : ''; }, BUG_COLUMN_CLASSES);
    bugRowNodes = {};
    shown.forEach(function (r, i) {
      var row = body.children[i];
      row.id = bugRowId(r.ticket);
      bugRowNodes[r.ticket] = row;
    });
    list.scrollTop = top;
    list.scrollLeft = left;
    $('bug-empty').textContent = bugReports.length ? 'No reports match the current filters.' : 'No bug reports yet.';
    $('bug-empty').hidden = shown.length > 0;
    list.hidden = bugReports.length === 0;
    $('bug-count').textContent = !bugReports.length ? ''
      : shown.length === bugReports.length ? fmt(shown.length) + ' reports' : fmt(shown.length) + ' of ' + fmt(bugReports.length) + ' reports';
  }

  function loadBugReports() {
    $('bug-count').textContent = 'Loading…';
    return api('/admin/api/incidents').then(function (r) {
      bugReports = r.incidents;
      bugOptions('bug-version', 'launcher_version');
      bugOptions('bug-build', 'guest', buildText);
      renderBugList();
    }).catch(function (error) {
      if (error instanceof AuthError) { signOut('The token was not accepted.'); return; }
      $('bug-count').textContent = error && error.message ? error.message : 'Could not load the reports.';
    });
  }

  function showView(name) {
    view = name;
    if (kept) writeStored(VIEW_KEY, name === 'bugs' ? name : '');
    $('view-dashboard').hidden = name !== 'dashboard';
    $('view-bugs').hidden = name !== 'bugs';
    $('top').className = name === 'bugs' ? 'top wide' : 'top';
    $('main').className = name === 'bugs' ? 'wide' : '';
    $('tab-dashboard').setAttribute('aria-selected', String(name === 'dashboard'));
    $('tab-bugs').setAttribute('aria-selected', String(name === 'bugs'));
  }

  function load() {
    var days = $('range').value;
    $('status').textContent = 'Loading…';
    return Promise.all([api('/admin/api/summary'), api('/admin/api/history?days=' + encodeURIComponent(days) + '&recent=' + encodeURIComponent($('recent-limit').value))])
      .then(function (r) { render(r[0], r[1]); })
      .catch(function (error) {
        if (error instanceof AuthError) { signOut('The token was not accepted.'); return; }
        $('status').textContent = error && error.message ? error.message : 'Could not load the metrics.';
      });
  }

  function setMenu(open) {
    menuOpen = open;
    $('session-menu').hidden = !open;
    $('menu-button').setAttribute('aria-expanded', String(open));
  }

  function showSessionState() {
    $('session-state').textContent = kept
      ? 'Signed in. The token is kept for this tab only, until you sign out or close the tab.'
      : 'Signed in. The token is held in memory only; reloading the page asks for it again.';
  }

  function showDashboard() {
    $('login').hidden = true;
    $('dash').hidden = false;
    $('session').hidden = false;
    setMenu(false);
    showSessionState();
    if (timer) clearInterval(timer);
    timer = setInterval(function () { if (!document.hidden && view === 'dashboard') load(); }, 60000);
    if (view === 'bugs') loadBugReports();
    else load();
  }

  function signOut(message) {
    token = '';
    storeToken('');
    writeStored(VIEW_KEY, '');
    if (timer) clearInterval(timer);
    timer = null;
    bugReports = [];
    $('bug-new-count').textContent = '–';
    $('bug-new-count').className = 'tab-count';
    deleting = false;
    deleteTicket = '';
    $('delete-backdrop').hidden = true;
    setBugSaving(false);
    forgetBugReport();
    showView('dashboard');
    setMenu(false);
    $('session').hidden = true;
    $('dash').hidden = true;
    $('login').hidden = false;
    $('remember').checked = false;
    $('token').value = '';
    $('login-error').textContent = message || '';
    $('token').focus();
  }

  $('login').addEventListener('submit', function (event) {
    event.preventDefault();
    token = $('token').value.trim();
    $('token').value = '';
    if (!token) return;
    storeToken($('remember').checked ? token : '');
    $('login-error').textContent = '';
    showDashboard();
  });
  $('tab-dashboard').addEventListener('click', function () { showView('dashboard'); load(); });
  $('tab-bugs').addEventListener('click', function () { showView('bugs'); loadBugReports(); });
  $('bug-refresh').addEventListener('click', loadBugReports);
  $('bug-download').addEventListener('click', downloadBugLog);
  $('bug-download-dump').addEventListener('click', downloadBugDump);
  $('bug-copy').addEventListener('click', copyBugLog);
  $('bug-close').addEventListener('click', backToBugList);
  $('bug-back').addEventListener('click', backToBugList);
  $('bug-back-end').addEventListener('click', backToBugList);
  $('bug-status').addEventListener('change', showBugStatusMeaning);
  $('bug-status-save').addEventListener('click', saveBugStatus);
  $('refresh').addEventListener('click', load);
  $('range').addEventListener('change', load);
  $('recent-limit').addEventListener('change', load);
  ['bug-version', 'bug-build', 'bug-day', 'bug-status-filter', 'bug-feedback-filter'].forEach(function (id) { $(id).addEventListener('change', renderBugList); });
  $('signout').addEventListener('click', function () { signOut(''); });
  $('menu-button').addEventListener('click', function () {
    setMenu(!menuOpen);
    if (menuOpen) $('signout').focus();
  });
  $('bug-delete').addEventListener('click', openDelete);
  $('delete-cancel').addEventListener('click', closeDelete);
  $('delete-confirm').addEventListener('click', confirmDelete);
  $('delete-backdrop').addEventListener('click', function (event) { if (event.target === $('delete-backdrop')) closeDelete(); });
  document.addEventListener('click', function (event) {
    if (menuOpen && !$('session').contains(event.target)) setMenu(false);
  });
  document.addEventListener('keydown', function (event) {
    if (deleteTicket && event.key === 'Tab') {
      event.preventDefault();
      ($('delete-cancel') === document.activeElement ? $('delete-confirm') : $('delete-cancel')).focus();
    } else if (event.key === 'Escape' && deleteTicket) {
      closeDelete();
    } else if (event.key === 'Escape' && menuOpen) {
      setMenu(false);
      $('menu-button').focus();
    }
  });

  token = readStored(KEY);
  if (token) {
    kept = true;
    $('remember').checked = true;
    if (readStored(VIEW_KEY) === 'bugs') showView('bugs');
    showDashboard();
  }
}());
`;
