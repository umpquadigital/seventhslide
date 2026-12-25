// The server: signing in, the socket and what arrives on it, commands, and
// the HTTP reads. It knows no view; startConnection is told what to call.
// Signed in, the page holds no token: the browser sends the server's
// HttpOnly cookie with every request and with the socket's upgrade, where
// no script can read it.

import { $, keepSessionValue, sessionValue, toast } from './dom.js';
import { dropPendingCursors, focusedStackId, state, syncPendingCursor } from './state.js';

let socket = null;
// The reconnect waiting to start (dropped sets it).
let reconnectTimer = 0;
let backoff = 1000;
// The server sends something at least every hello.tickSec seconds. A socket
// silent for this many ticks is gone, though the browser may not know it
// (the computer or the phone left the network without closing it).
const SILENT_TICKS = 2.5;
// How long the socket may be silent (0 until the hello says), when it was
// last heard, and the timer that drops it.
let silentAfter = 0;
let lastHeard = 0;
let silenceTimer = 0;
// Signed in, and the page not told yet: it is once the server has said hello.
// What it then reads may send a command, and asks for pictures by the run.
let entering = false;
let cmdSeq = 0;
const pendingAcks = new Map();
// The answer to a command that did not reach the server, or whose answer did
// not come back.
const NOT_CONNECTED = { ok: false, error: 'Not connected' };
// main.js's handlers, from startConnection.
let views = null;

// How long signing in waits for the computer to answer.
const SIGN_IN_TIMEOUT_MS = 10000;

/* Read ``path``: the answer's body. Throws when there is none to show. */
export async function api(path) {
  const res = await fetch(path);
  if (res.status === 401) {
    showGate('Session expired. Enter the PIN again.');
    throw new Error('unauthorized');
  }
  if (!res.ok) throw new Error(`${path}: ${res.status}`);
  return res.json();
}

/* Send a command; answers its ack. Every command is answered: one that
   cannot be sent, or is still unanswered when the connection drops, with a
   refusal, so a caller waiting on it goes on and nothing needs catching. */
export function send(name, args) {
  if (!socket || socket.readyState !== WebSocket.OPEN) {
    toast('Not connected');
    dropPendingCursor();
    return Promise.resolve(NOT_CONNECTED);
  }
  const id = `c${++cmdSeq}`;
  return new Promise((resolve) => {
    pendingAcks.set(id, resolve);
    socket.send(JSON.stringify({ type: 'cmd', id, name, args: args || {} }));
  });
}

// A line the page showed ahead of the server, for a command that will not
// arrive: show the server's line again.
function dropPendingCursor() {
  if (dropPendingCursors()) views.refused();
}

// Answer every command still waiting with a refusal: the connection it went
// out on is gone.
function refuseWaiting() {
  for (const wait of pendingAcks.values()) wait(NOT_CONNECTED);
  pendingAcks.clear();
  dropPendingCursor();
}

// Close the socket, if there is one, and cancel a reconnect waiting. Its
// handlers go first, so its closing starts no reconnect of its own.
function closeSocket() {
  clearTimeout(reconnectTimer);
  clearTimeout(silenceTimer);
  if (!socket) return;
  const old = socket;
  socket = null;
  old.onopen = old.onmessage = old.onclose = null;
  old.close();
  refuseWaiting();
}

// The connection is gone, closed or silent: answer every command waiting on
// it, say "Reconnecting" and try again after the backoff.
function dropped() {
  closeSocket();
  $('offline').hidden = false;
  reconnectTimer = setTimeout(reconnect, backoff);
  backoff = Math.min(backoff * 2, 15000);
}

// The socket is alive: it has until silentAfter to be heard from again.
function heard() {
  lastHeard = Date.now();
  clearTimeout(silenceTimer);
  if (silentAfter) silenceTimer = setTimeout(dropped, silentAfter);
}

function silent() {
  return silentAfter > 0 && Date.now() - lastHeard > silentAfter;
}

// Open this device's one socket, closing any it had.
function connect() {
  closeSocket();
  const proto = location.protocol === 'https:' ? 'wss:' : 'ws:';
  const tab = focusedStackId() || sessionValue('ss_tab', '');
  const q = tab ? `?tab=${encodeURIComponent(tab)}` : '';
  const ws = new WebSocket(`${proto}//${location.host}/api/v1/ws${q}`);
  socket = ws;

  ws.onopen = () => {
    backoff = 1000;
    $('offline').hidden = true;
    heard();
    acquireWakeLock();
  };

  ws.onmessage = (event) => {
    let msg;
    try { msg = JSON.parse(event.data); } catch { return; }
    if (msg.type === 'hello') {
      state.boot = msg.boot;
      silentAfter = msg.tickSec * SILENT_TICKS * 1000;
      if (entering) {
        entering = false;
        views.signedIn();
      }
    }
    heard();
    if (msg.type === 'snapshot' || msg.type === 'patch') {
      Object.assign(state, msg.sections);
      // This device's stack tab, kept across a dropped connection and a
      // reload, so reconnecting does not move it to the console's.
      const shown = focusedStackId();
      if (shown) keepSessionValue('ss_tab', shown);
      syncPendingCursor();
      if (msg.type === 'snapshot') views.snapshot();
      else views.patch(Object.keys(msg.sections));
    } else if (msg.type === 'ack') {
      const wait = pendingAcks.get(msg.id);
      if (wait) {
        pendingAcks.delete(msg.id);
        wait(msg);
      }
      if (!msg.ok) {
        dropPendingCursors();
        toast(msg.error || 'Refused', 'error');
        views.refused();
      }
    } else if (msg.type === 'error') {
      toast(msg.error, 'error');
    }
  };

  // An error closes it too.
  ws.onclose = dropped;
}

// A socket closed because this device is no longer signed in (its token
// expired, the PIN changed, or the web remote was turned off) is refused
// however often it retries, so ask for the PIN instead. Otherwise try again.
async function reconnect() {
  let hello = null;
  try {
    hello = await fetch('/api/v1/hello').then((r) => r.json());
  } catch { /* SeventhSlide is unreachable: keep trying */ }
  // Signed in again meanwhile (which connected), or asked for the PIN: this
  // answer is stale.
  if (socket || !$('gate').hidden) return;
  if (hello && hello.needsPin && !hello.signedIn) {
    $('offline').hidden = true;
    showGate(hello.webRemote ? 'Session expired. Enter the PIN again.' : 'The web remote is off.');
    return;
  }
  connect();
}

async function acquireWakeLock() {
  try {
    await navigator.wakeLock.request('screen');
  } catch { /* denied, or not offered: over plain http, or by an older browser */ }
}

function showGate(message) {
  closeSocket();
  $('app').hidden = true;
  $('gate').hidden = false;
  const err = $('gateError');
  err.hidden = !message;
  err.textContent = message || '';
}

function showApp() {
  $('gate').hidden = true;
  $('app').hidden = false;
  entering = true;
  connect();
}

async function boot() {
  let hello;
  try {
    hello = await fetch('/api/v1/hello').then((r) => r.json());
  } catch {
    showGate('Cannot reach SeventhSlide.');
    return;
  }
  if (!hello.needsPin || hello.signedIn) showApp();
  else showGate('');
}

/* Wire the PIN gate and start: ask for the PIN, or connect. ``handlers``
   hear what changed: ``snapshot()`` (all of it), ``patch(keys)`` (those
   sections), ``refused()`` (a command the server turned down) and
   ``signedIn()`` (and the server's first hello has come). */
export function startConnection(handlers) {
  views = handlers;
  document.addEventListener('visibilitychange', () => {
    if (document.visibilityState === 'visible') {
      acquireWakeLock();
      // Timers may not have run while hidden: a socket silent all that
      // time is gone, and resync would go nowhere.
      if (socket && socket.readyState === WebSocket.OPEN) {
        if (silent()) dropped();
        else socket.send(JSON.stringify({ type: 'resync' }));
      }
    }
  });

  $('gateForm').addEventListener('submit', async (e) => {
    e.preventDefault();
    const abort = new AbortController();
    const timer = setTimeout(() => abort.abort(), SIGN_IN_TIMEOUT_MS);
    let res;
    try {
      res = await fetch('/api/v1/sign-in', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({ pin: $('gatePin').value }),
        signal: abort.signal,
      });
    } catch {
      showGate('Cannot reach SeventhSlide.');
      return;
    } finally {
      clearTimeout(timer);
    }
    const body = await res.json().catch(() => ({}));
    if (!res.ok) {
      const wait = body.retryAfterSec;
      showGate(wait ? `Too many attempts. Try again in ${wait}s.`
                    : (body.error || 'Incorrect PIN.'));
      return;
    }
    $('gatePin').value = '';
    showApp();
  });

  boot();
}
