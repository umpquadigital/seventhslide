// Signing in with the PIN, staying signed in, and being asked again.

import { expect, test } from '../harness/test.mjs';

test('a wrong PIN is refused and the right one lets the device in', async ({ remotePage: remote }) => {
  await expect(remote.gate).toBeVisible();
  await expect(remote.gateError).toBeHidden();

  await remote.pin.fill('0000');
  await remote.connect.click();
  await expect(remote.gateError).toHaveText(/incorrect pin/i);
  await expect(remote.appRoot).toBeHidden();

  // A wrong PIN makes the device wait a second before the next: the right
  // one is turned away until then.
  await expect(async () => {
    await remote.pin.fill(remote.app.fixture.pin);
    await remote.connect.click();
    await expect(remote.appRoot).toBeVisible({ timeout: 500 });
  }).toPass({ timeout: 10_000 });
  await remote.waitForSnapshot();
  await expect(remote.gate).toBeHidden();
  // The app opens no service when it starts.
  await remote.expectService('');
  await expect(remote.serviceList).toBeEmpty();
});

test('signing in keeps no token in the page or in the socket\'s address', async ({ remotePage: remote }) => {
  // The browser holds the token in an HttpOnly cookie, where no script on
  // the page can read it, and sends it with the socket's upgrade.
  const answer = remote.page.waitForResponse((res) => res.url().endsWith('/api/v1/sign-in'));
  await remote.signIn();
  // Nor does the answer hold it, where a script on the page could.
  expect(await (await answer).json()).toEqual({ ok: true });
  expect(remote.sockets.length).toBeGreaterThan(0);
  for (const ws of remote.sockets) expect(new URL(ws.url()).searchParams.has('token')).toBe(false);
  expect(await remote.page.evaluate(() => Object.keys(localStorage))).toEqual([]);
  expect(await remote.page.evaluate(() => document.cookie)).toBe('');
  await expect.poll(() => remote.openSockets()).toBe(1);
});

test('a sign-in that cannot reach the computer says so', async ({ remotePage: remote }) => {
  await remote.page.route(/\/api\/v1\/sign-in$/, (route) => route.abort('connectionrefused'), { times: 1 });
  await remote.pin.fill(remote.app.fixture.pin);
  await remote.connect.click();
  await expect(remote.gateError).toHaveText('Cannot reach SeventhSlide.');
  await expect(remote.appRoot).toBeHidden();
  // Once it answers again, the same PIN signs in.
  await remote.signIn();
});

test('a device stays signed in across a reload', async ({ remote }) => {
  await remote.page.reload();
  await remote.waitForSnapshot();
  await expect(remote.gate).toBeHidden();
});

test('a wrong PIN makes the device wait before the next', async ({ remotePage: remote }) => {
  // The first wrong PIN locks the device out for a second (then two, four
  // ...), so a second straight after is refused unseen, and the page says
  // how long to wait.
  const statuses = [];
  for (let attempt = 1; attempt <= 3 && !statuses.includes(429); attempt += 1) {
    await remote.pin.fill('0000');
    const answer = remote.page.waitForResponse((res) => res.url().endsWith('/api/v1/sign-in'));
    await remote.connect.click();
    const res = await answer;
    statuses.push(res.status());
    if (res.status() === 429) {
      const { retryAfterSec } = await res.json();
      expect(retryAfterSec).toBeGreaterThan(0);
      await expect(remote.gateError).toHaveText(`Too many attempts. Try again in ${retryAfterSec}s.`);
    } else {
      await expect(remote.gateError).toHaveText(/incorrect pin/i);
    }
  }
  expect(statuses).toEqual([401, 429]);
  await expect(remote.appRoot).toBeHidden();
});

test('signing in again after a refused request leaves one connection', async ({ remote }) => {
  await expect.poll(() => remote.openSockets()).toBe(1);
  await refuseOneRead(remote);
  await expect(remote.gateError).toHaveText('Session expired. Enter the PIN again.');
  // Asking for the PIN closes the connection.
  await expect.poll(() => remote.openSockets()).toBe(0);

  await remote.signIn();
  await expect.poll(() => remote.openSockets()).toBe(1);
  // One more socket for signing in again, and none behind the gate.
  expect(remote.sockets).toHaveLength(2);
});

/* Between the page and the server, so a test can drop the connection as a
   network would. Lists every socket the page opens: ``open`` until either end
   closes it, ``drop()`` closes it on the page's side, ``silence()`` lets
   nothing more through either way, as a network gone without a word. */
async function droppableSockets(page) {
  const sockets = [];
  await page.routeWebSocket(/\/ws/, (ws) => {
    const entry = { open: true, silent: false, drop: () => ws.close() };
    entry.silence = () => { entry.silent = true; };
    sockets.push(entry);
    const server = ws.connectToServer();
    ws.onMessage((message) => { if (!entry.silent) server.send(message); });
    server.onMessage((message) => { if (!entry.silent) ws.send(message); });
    ws.onClose((code, reason) => {
      entry.open = false;
      server.close({ code, reason });
    });
    server.onClose((code, reason) => {
      entry.open = false;
      ws.close({ code, reason });
    });
  });
  return sockets;
}

const openCount = (sockets) => sockets.filter((s) => s.open).length;

// The answer to a read whose token has ended.
const ended = { status: 401, contentType: 'application/json',
  body: '{"error":"unauthorized","code":"unauthorized"}' };

// One read refused as though the token had ended (it has not), which asks
// for the PIN.
async function refuseOneRead(remote) {
  await remote.page.route(/\/api\/v1\/library\//, (route) => route.fulfill(ended), { times: 1 });
  await remote.librarySearch.fill('grace');
  await expect(remote.gate).toBeVisible();
}

test('signing in while a reconnect waits leaves one connection', async ({ remotePage: remote }) => {
  const sockets = await droppableSockets(remote.page);
  await remote.signIn();
  await expect.poll(() => openCount(sockets)).toBe(1);

  // The connection drops, so the page will reconnect in a second; before
  // then it is asked for the PIN, and signed in again.
  sockets[0].drop();
  await expect(remote.offline).toBeVisible();
  await refuseOneRead(remote);
  await remote.signIn();
  await expect.poll(() => openCount(sockets)).toBe(1);

  // Past when the reconnect was to run: it was cancelled.
  await remote.letPass(2000);
  expect(openCount(sockets)).toBe(1);
  expect(sockets).toHaveLength(2);
});

test('a reconnect answered after signing in again keeps the device signed in', async ({ remotePage: remote }) => {
  const page = remote.page;
  const sockets = await droppableSockets(page);
  await remote.signIn();

  // The reconnect asks whether this device is still signed in, and the
  // answer is held while the device is asked for the PIN and signs in.
  let answer;
  const held = new Promise((resolve) => { answer = resolve; });
  let hellos = 0;
  await page.route(/\/api\/v1\/hello$/, async (route) => {
    hellos += 1;
    if (hellos > 1) return route.fallback();
    await held;
    return route.fulfill({
      contentType: 'application/json',
      body: '{"version":1,"webRemote":true,"needsPin":true,"signedIn":false}',
    });
  });
  const asked = page.waitForRequest(/\/api\/v1\/hello$/);
  sockets[0].drop();
  await asked;
  await refuseOneRead(remote);
  await remote.signIn();

  // The old answer arrives: about a token from before, so it is let go.
  const answered = page.waitForResponse(/\/api\/v1\/hello$/);
  answer();
  await answered;
  // Give the page a moment to act on it.
  await remote.letPass(200);
  await expect(remote.gate).toBeHidden();
  await expect(remote.appRoot).toBeVisible();
  expect(openCount(sockets)).toBe(1);
});

test('a reference is looked up again once signing in again has connected', async ({ remotePage: remote }) => {
  const { page } = remote;
  let sockets = 0;
  let open;
  const held = new Promise((resolve) => { open = resolve; });
  await page.routeWebSocket(/\/ws/, async (ws) => {
    sockets += 1;
    if (sockets === 2) await held;
    ws.connectToServer();
  });
  await remote.signIn();
  await remote.showLibrary('Bibles');
  await remote.bibleReference.fill('John 3');
  await expect(remote.verses).toHaveCount(3);
  await remote.showLibrary('Songs');
  await page.route(/\/api\/v1\/library\/bibles\?/, (route) => route.fulfill(ended), { times: 1 });
  // The PIN page comes up at once and hides the tab.
  await remote.libraryTab('Bibles').click();

  // Signed in, and its socket slow to open.
  await expect(remote.gate).toBeVisible();
  await remote.pin.fill(remote.app.fixture.pin);
  await remote.connect.click();
  await expect(remote.appRoot).toBeVisible();
  await remote.letPass(500);
  expect(await remote.toasts.count()).toBe(0);
  open();
  await expect(remote.verses).toHaveCount(3);
});

test('a connection that goes silent shows Reconnecting and connects again', async ({ remotePage: remote }) => {
  // The server says something every few seconds; a page that hears nothing
  // for longer is no longer connected, though its socket says it is open.
  test.setTimeout(90_000);
  const sockets = await droppableSockets(remote.page);
  await remote.signIn();
  await expect.poll(() => openCount(sockets)).toBe(1);

  sockets[0].silence();
  await expect(remote.offline).toBeVisible({ timeout: 45_000 });
  await expect(remote.offline).toBeHidden({ timeout: 10_000 });
  await expect.poll(() => openCount(sockets)).toBe(1);
  expect(sockets).toHaveLength(2);
  await remote.expectService('');
});

test('a device asks for the PIN again when the app restarts', async ({ app, observer, remote }) => {
  await remote.openServiceFrom(observer, app.fixture.serviceId, 'Sunday Service');

  // Tokens do not outlive the app, so the page's is refused: it asks for the
  // PIN rather than retrying behind "Reconnecting".
  await app.restart();
  await expect(remote.gate).toBeVisible({ timeout: 10_000 });
  await expect(remote.gateError).toHaveText('Session expired. Enter the PIN again.');
  await expect(remote.offline).toBeHidden();

  await remote.signIn();
  // A new run of the app, with nothing open.
  await remote.expectService('');
});
