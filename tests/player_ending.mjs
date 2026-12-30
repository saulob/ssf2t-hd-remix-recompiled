// How the program of a player ends: its goodbye, the end of its process and the end of its output are three things, and
// only the last two are an ending.
import { spawnSync } from 'node:child_process';
import { readdirSync, readFileSync } from 'node:fs';

export class Ending {
  constructor(child) {
    this.child = child;
    this.at = {};
    this.waiting = new Set();
    child.once('error', (error) => { this.code = error.message; this.mark('exited'); this.mark('closed'); });
    child.once('exit', (code, signal) => { this.code = code ?? signal; this.mark('exited'); });
    child.once('close', () => this.mark('closed'));
  }

  mark(stage) {
    this.at[stage] ??= performance.now();
    for (const look of [...this.waiting]) look();
  }

  saidGoodbye() {
    this.mark('goodbye');
  }

  get state() {
    if (this.at.closed) return 'ended';
    return this.at.exited ? 'output held' : 'running';
  }

  // The state once it has ended, or after `seconds`.
  within(seconds) {
    return new Promise((resolve) => {
      const finish = () => {
        clearTimeout(timer);
        this.waiting.delete(look);
        resolve(this.state);
      };
      const look = () => { if (this.state === 'ended') finish(); };
      const timer = setTimeout(finish, seconds * 1000);
      this.waiting.add(look);
      look();
    });
  }

  describe() {
    const since = (from, to = performance.now()) => `${((to - from) / 1000).toFixed(1)} s`;
    const goodbye = this.at.goodbye ? `${since(this.at.goodbye, this.at.exited)} after its goodbye` : 'without a goodbye';
    switch (this.state) {
      case 'ended': return `its process ended with ${this.code}, ${goodbye}`;
      case 'output held': return `its process ended with ${this.code}, ${goodbye}, and ${since(this.at.exited)} later something still holds its output`;
      default: return `its process has not ended, ${goodbye}; ${threadsOf(this.child.pid)}`;
    }
  }
}

// One thread left is a process that is already being taken down; more are a program that still runs.
function threadsOf(pid) {
  try {
    if (process.platform !== 'win32') {
      const threads = readdirSync(`/proc/${pid}/task`).map((id) => readFileSync(`/proc/${pid}/task/${id}/stat`, 'utf8').split(') ')[1][0]);
      return `${threads.length} threads: ${threads.join(' ')}`;
    }
    const script = `$t = (Get-Process -Id ${Number(pid)}).Threads; "$($t.Count) threads: $(($t | % { "$($_.ThreadState)/$(if ($_.ThreadState -eq 'Wait') { $_.WaitReason })" } | group | % { "$($_.Count) $($_.Name)" }) -join ', ')"`;
    const said = spawnSync('powershell.exe', ['-NoProfile', '-NonInteractive', '-Command', script], { encoding: 'utf8', windowsHide: true, timeout: 15000 });
    return said.stdout?.trim() || 'its threads could not be read';
  } catch {
    return 'its threads could not be read';
  }
}
