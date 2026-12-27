// The song library and the controller: putting a song live, moving through
// it, blank and freeze, a live source's picture, and what a web page says.

import { expect, test } from '../harness/test.mjs';

const GRACE = [
  'Amazing grace how sweet the sound',
  'That saved a wretch like me',
  'I once was lost but now am found',
  'Was blind but now I see',
  'Twas grace that taught my heart to fear',
  'And grace my fears relieved',
  'How precious did that grace appear',
  'The hour I first believed',
];

test('the song library lists, searches and clears', async ({ remote }) => {
  await expect(remote.libraryTab('Songs')).toHaveClass(/\bactive\b/);
  await expect(remote.libraryTitles).toHaveText([
    'Amazing Grace', 'Be Thou My Vision', 'Come Thou Fount', 'Holy Holy Holy',
    'It Is Well', 'Rock of Ages',
  ]);
  await expect(remote.libraryRow('Holy Holy Holy').locator('.row-sub'))
    .toHaveText('Reginald Heber, John B. Dykes');

  await expect(remote.librarySearchClear).toBeHidden();
  await remote.librarySearch.fill('grace');
  await expect(remote.libraryTitles).toHaveText(['Amazing Grace']);
  await remote.librarySearch.fill('no such song');
  await expect(remote.libraryRows).toHaveCount(0);
  await expect(remote.libraryList).toHaveText('');

  await remote.librarySearchClear.click();
  await expect(remote.librarySearch).toHaveValue('');
  await expect(remote.librarySearchClear).toBeHidden();
  await expect(remote.libraryRows).toHaveCount(6);
});

test('a double-click puts a song live, once', async ({ remote, observer }) => {
  await expect(remote.liveMark).toBeVisible();
  await remote.playFromLibrary('Songs', 'Amazing Grace');

  await expect(remote.lines.locator('.line-content')).toHaveText(GRACE);
  await expect(remote.currentWords).toHaveText(GRACE[0]);
  await expect(remote.title).toHaveText('Amazing Grace');
  await observer.waitFor((s) => s.program.content === 'song' && s.program.line === 0,
    'the song to be live on its first line');
  expect(remote.commands('song.play')).toEqual([
    { name: 'song.play', args: { song: remote.app.fixture.firstSongId } },
  ]);
});

test('a double-click on the selected song plays it once', async ({ remote, observer }) => {
  const row = remote.libraryRow('Amazing Grace');
  await row.click();
  await expect(row).toHaveClass(/\bmarquee-selected\b/);
  await remote.apart();
  // Its first click plays (the row is selected); the second does not again.
  await row.dblclick();
  await observer.waitFor((s) => s.program.title === 'Amazing Grace', 'Amazing Grace live');
  await remote.letPass(300);
  expect(remote.commands('song.play')).toHaveLength(1);
});

test('a click selects a song and a second click plays it', async ({ remote, observer }) => {
  const row = remote.libraryRow('Holy Holy Holy');
  await row.click();
  await expect(row).toHaveClass(/\bmarquee-selected\b/);
  expect(remote.commands('song.play')).toEqual([]);

  // Apart, so it is not a double-click.
  await remote.apart();
  await row.click();
  await observer.waitFor((s) => s.program.title === 'Holy Holy Holy', 'Holy Holy Holy live');
  expect(remote.commands('song.play')).toHaveLength(1);
});

test('the lines of the live slide are marked, and the next slide\'s first', async ({ remote }) => {
  await remote.playFromLibrary('Songs', 'Amazing Grace');
  await expect(remote.currentWords).toHaveText(GRACE[0]);
  // The rest of the first slide shows; the next slide starts at line 4.
  await expect(remote.live.locator('.lyric-line.visible .line-content'))
    .toHaveText(GRACE.slice(1, 4));
  await expect(remote.live.locator('.lyric-line.next-line .line-content')).toHaveText(GRACE[4]);
});

test('Next and Previous move by slide, from the buttons and the keys', async ({ remote, observer }) => {
  await remote.playFromLibrary('Songs', 'Amazing Grace');
  await expect(remote.currentWords).toHaveText(GRACE[0]);

  await remote.next.click();
  await expect(remote.currentWords).toHaveText(GRACE[4]);
  await observer.waitFor((s) => s.program.line === 4, 'line 4 live');

  // The last slide: Next has nowhere to go and sends nothing.
  const sentBefore = remote.commands('slide.next').length;
  await remote.next.click();
  await expect(remote.currentWords).toHaveText(GRACE[4]);
  expect(remote.commands('slide.next')).toHaveLength(sentBefore);

  // Previous goes to the line before the slide (the server says where).
  await remote.prev.click();
  await expect(remote.currentWords).toHaveText(GRACE[3]);
  await observer.waitFor((s) => s.program.line === 3, 'line 3 live');

  await remote.page.keyboard.press('ArrowRight');
  await expect(remote.currentWords).toHaveText(GRACE[4]);
  await remote.page.keyboard.press('ArrowLeft');
  await expect(remote.currentWords).toHaveText(GRACE[3]);
  await observer.waitFor((s) => s.program.line === 3, 'line 3 live again');
});

test('clicking a line puts it live', async ({ remote, observer }) => {
  await remote.playFromLibrary('Songs', 'Amazing Grace');
  await remote.line(GRACE[6]).click();
  await expect(remote.currentWords).toHaveText(GRACE[6]);
  await observer.waitFor((s) => s.program.line === 6, 'line 6 live');
});

test('Blank and Freeze act on every output and show it', async ({ remote, observer }) => {
  await remote.playFromLibrary('Songs', 'Amazing Grace');
  await expect(remote.currentWords).toHaveText(GRACE[0]);

  await remote.blank.click();
  await expect(remote.blank).toHaveClass(/\bis-blank\b/);
  await observer.waitFor((s) => s.outputs.list.every((o) => o.blank), 'every output blank');
  await remote.blank.click();
  await expect(remote.blank).not.toHaveClass(/\bis-blank\b/);
  await observer.waitFor((s) => s.outputs.list.every((o) => !o.blank), 'no output blank');

  await remote.freeze.click();
  await expect(remote.freeze).toHaveClass(/\bis-freeze\b/);
  await observer.waitFor((s) => s.outputs.list.every((o) => o.frozen), 'every output frozen');

  // The keys do the same.
  await remote.page.keyboard.press('f');
  await expect(remote.freeze).not.toHaveClass(/\bis-freeze\b/);
  await remote.page.keyboard.press('b');
  await expect(remote.blank).toHaveClass(/\bis-blank\b/);
  await observer.waitFor((s) => s.outputs.list.every((o) => o.blank && !o.frozen),
    'blank, not frozen');

  // Shift+Esc lifts every blank and freeze.
  await remote.page.keyboard.press('f');
  await observer.waitFor((s) => s.outputs.list.every((o) => o.frozen), 'every output frozen');
  await remote.page.keyboard.press('Shift+Escape');
  await expect(remote.blank).not.toHaveClass(/\bis-blank\b/);
  await expect(remote.freeze).not.toHaveClass(/\bis-freeze\b/);
  await observer.waitFor((s) => s.outputs.list.every((o) => !o.blank && !o.frozen),
    'nothing blank or frozen');
});

test('a browser\'s own shortcuts leave the outputs alone', async ({ remote, observer }) => {
  await remote.playFromLibrary('Songs', 'Amazing Grace');
  await expect(remote.currentWords).toHaveText(GRACE[0]);
  for (const shortcut of ['Control+f', 'Control+b', 'Meta+f', 'Meta+b', 'Alt+ArrowRight']) {
    await remote.page.keyboard.press(shortcut);
  }
  // The page sends in order, so once this F is done, so is all it sent before.
  await remote.page.keyboard.press('f');
  await observer.waitFor((s) => s.outputs.list.every((o) => o.frozen && !o.blank),
    'every output frozen, none blank');
  expect(remote.commands('show.freeze')).toHaveLength(1);
  expect(remote.commands('show.blank')).toEqual([]);
  expect(remote.commands('slide.next')).toEqual([]);
});

test('a command while the app is away says so, and nothing moves', async ({ app, remote }) => {
  await remote.playFromLibrary('Songs', 'Amazing Grace');
  await expect(remote.currentWords).toHaveText(GRACE[0]);
  await app.stop();
  await expect(remote.offline).toBeVisible();

  await remote.blank.click();
  await expect(remote.toasts.last()).toHaveText('Not connected');
  // Next was not sent, so the line map does not show it as if it had been.
  // Read at once: a reconnect failing later would put the line back anyway.
  await remote.next.click();
  expect(await remote.currentWords.textContent()).toBe(GRACE[0]);
  await expect(remote.toasts).toHaveCount(2);
  // And the page throws nothing (the fixture checks): a refusal is an
  // answer, not an error nobody catches.
});

test.describe('on a phone', () => {
  test.use({ viewport: { width: 390, height: 844 } });

  test('a long line wraps rather than being cut off', async ({ app, remote, observer }) => {
    await observer.run('bible.play', {
      bible: app.fixture.bibleId, book: 'John', chapter: 3, verseStart: 17, verseEnd: 17,
    });
    const line = remote.lines.filter({ hasText: 'condemn the world' });
    await expect(line).toBeVisible();
    const words = line.locator('.line-content');
    expect(await words.evaluate((el) => el.scrollWidth <= el.clientWidth)).toBe(true);
    expect((await line.boundingBox()).height).toBeGreaterThan(40);
  });
});

// A 1x1 PNG: what the page is given for every preview here.
const PIXEL = Buffer.from(
  'iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAQAAAC1HAwCAAAAC0lEQVR42mNkYAAAAAYAAjCB0C8AAAAASUVORK5CYII=',
  'base64');

/** Sign in, then hold the server back: what is sent to the page from then on
 *  is the test's own. Answers a function that sends it the program section as
 *  the server last had it, with ``fields`` in place of its own. */
async function signInAndHold(remote) {
  let program = null;
  let held = false;
  let toPage = null;
  await remote.page.routeWebSocket(/\/ws/, (ws) => {
    const server = ws.connectToServer();
    ws.onMessage((message) => server.send(message));
    server.onMessage((message) => {
      if (held) return;
      program = JSON.parse(String(message)).sections?.program ?? program;
      ws.send(message);
    });
    toPage = (msg) => ws.send(JSON.stringify(msg));
  });
  await remote.signIn();
  expect(program).toBeTruthy();
  held = true;
  return (fields) => toPage({ type: 'patch', sections: { program: { ...program, ...fields } } });
}

test('a live picture slower than the next still shows, and the newest last', async ({ remotePage: remote }) => {
  // Each revision's picture, by its number, held back until the test lets it go.
  const held = new Map();
  await remote.page.route(/\/api\/v1\/thumbs\/output\//, (route) => {
    const revision = route.request().url().split('-').at(-1);
    held.set(revision, () => route.fulfill({ contentType: 'image/png', body: PIXEL }));
  });
  const show = await signInAndHold(remote);
  const live = { content: 'live', liveSource: { problem: null, lost: false } };
  show({ ...live, pictureRevision: 1 });
  await expect.poll(() => [...held.keys()]).toEqual(['1']);
  show({ ...live, title: 'Moved on', pictureRevision: 2 });
  await expect(remote.title).toHaveText('Moved on');
  await remote.letPass(300);
  expect([...held.keys()]).toEqual(['1']);

  held.get('1')();
  await expect(remote.mediaPreview).toHaveAttribute('src', /&revision=[^&]+-1$/);
  await expect.poll(() => held.has('2')).toBe(true);
  held.get('2')();
  await expect(remote.mediaPreview).toHaveAttribute('src', /&revision=[^&]+-2$/);
});

test('a web page says that it is loading, and why it does not show', async ({ remotePage: remote }) => {
  const show = await signInAndHold(remote);
  const web = { url: 'https://example.com/', loading: true, problem: null, canGoBack: false };
  show({ content: 'web', web });
  await expect(remote.webAddress).toHaveText('https://example.com/');
  await expect(remote.webNote).toHaveText('Loading…');
  show({ content: 'web', web: { ...web, loading: false } });
  await expect(remote.webNote).toBeHidden();
  show({ content: 'web', web: { ...web, url: null, loading: false, problem: 'No such site' } });
  await expect(remote.webNote).toHaveText('No such site');
  await expect(remote.webAddress).toBeHidden();
});
