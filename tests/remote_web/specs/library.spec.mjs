import { expect, test } from '../harness/test.mjs';

// What the server answers when it cannot read the library.
const unreadable = { status: 500, json: { error: 'failed', code: 'failed' } };

test.describe('a long list', () => {
  // 250 more songs: the six the sample has, then "Hymn 001" to "Hymn 250".
  test.use({ library: { songs: 250 } });

  test('reads on as it scrolls, to its last row', async ({ remote }) => {
    await expect(remote.libraryRows.first()).toBeVisible();
    // One page now, not all of it.
    await expect(remote.libraryRows).toHaveCount(100);

    await expect(async () => {
      await remote.libraryList.evaluate((el) => { el.scrollTop = el.scrollHeight; });
      await expect(remote.libraryRows).toHaveCount(256, { timeout: 500 });
    }).toPass();
    await expect(remote.libraryRows.last().locator('.row-title')).toHaveText('Rock of Ages');
  });

  test('starts at the top again for a new search', async ({ remote }) => {
    await expect(remote.libraryRows).toHaveCount(100);
    await remote.libraryList.evaluate((el) => { el.scrollTop = el.scrollHeight; });
    await expect(remote.libraryRows).not.toHaveCount(100);
    await remote.librarySearch.fill('hymn');
    await expect(remote.libraryRows.first().locator('.row-title')).toHaveText('Hymn 001');
    await expect(remote.libraryRows).toHaveCount(100);
    expect(await remote.libraryList.evaluate((el) => el.scrollTop)).toBe(0);
  });
});

test('an answer for an older search does not replace a newer one', async ({ remote }) => {
  // The answer for "a" comes late, after the one for "amazing".
  await remote.page.route(/\/api\/v1\/library\/songs\?q=a&/, async (route) => {
    // eslint-disable-next-line no-restricted-syntax -- the answer held back is what the test is about
    await new Promise((resolve) => setTimeout(resolve, 800));
    await route.continue();
  });
  const slow = remote.page.waitForResponse(/\/api\/v1\/library\/songs\?q=a&/);
  await remote.librarySearch.fill('a');
  await remote.page.waitForRequest(/\/api\/v1\/library\/songs\?q=a&/);
  await remote.librarySearch.fill('amazing');
  await expect(remote.libraryTitles).toHaveText(['Amazing Grace']);
  await slow;
  await remote.letPass(100);
  await expect(remote.libraryTitles).toHaveText(['Amazing Grace']);
});

test('from the keyboard, the arrows choose a row and Enter plays it', async ({ remote, observer }) => {
  await expect(remote.libraryRows.first()).toBeVisible();
  // Into the library's list by Tab, from its search field.
  await remote.librarySearch.focus();
  await remote.page.keyboard.press('Tab');
  await expect(remote.libraryList).toBeFocused();
  await remote.page.keyboard.press('ArrowDown');
  await remote.page.keyboard.press('ArrowDown');
  await expect(remote.libraryRows.nth(1)).toHaveClass(/\bmarquee-selected\b/);
  await expect(remote.libraryRows.nth(1)).toHaveAttribute('aria-selected', 'true');
  expect(remote.commands('song.play')).toEqual([]);
  await remote.page.keyboard.press('Enter');
  await observer.waitFor((s) => s.program.content === 'song', 'the song live');
  expect(remote.commands('song.play')).toHaveLength(1);
});

test('a search finds what the console finds: more than one word, and lyrics', async ({ remote }) => {
  await remote.librarySearch.fill('amazing grace');
  await expect(remote.libraryTitles).toHaveText(['Amazing Grace']);

  // Found by a lyric line, the row shows the line.
  await remote.librarySearch.fill('saved a wretch');
  await expect(remote.libraryTitles).toHaveText(['Amazing Grace']);
  await expect(remote.libraryRows.locator('.row-sub.is-lyric')).toHaveText('“That saved a wretch like me”');
});

test('a list that cannot be read says so, and is not shown as empty', async ({ remote }) => {
  await expect(remote.libraryRows.first()).toBeVisible();
  await remote.page.route(/\/api\/v1\/library\/images\?/, (route) => route.fulfill(unreadable));
  await remote.showLibrary('Images');
  await expect(remote.toasts).toHaveText('Could not load library');
  await expect(remote.libraryRows).toHaveCount(0);
  await expect(remote.libraryEmpty).toHaveCount(0);
  await expect(remote.libraryList).toHaveAttribute('aria-label', 'Images');
});

test('Bibles that cannot be read are not said to be turned off', async ({ remote }) => {
  await remote.page.route(/\/api\/v1\/library\/bibles\?/, (route) => route.fulfill(unreadable));
  await remote.showLibrary('Bibles');
  await expect(remote.toasts).toHaveText('Could not load library');
  await remote.bibleReference.fill('John 3');
  // Past the pause after which it is looked up.
  await remote.letPass(400);
  await expect(remote.libraryEmpty).toHaveCount(0);
});

test('a folder that cannot be read has its way back up', async ({ remote }) => {
  await remote.showLibrary('Images');
  await expect(remote.libraryRow('city.png')).toBeVisible();
  await remote.page.route(/\/api\/v1\/library\/images\?.*folder=/, (route) => route.fulfill(unreadable));
  await remote.libraryRow('Backgrounds').dblclick();
  await expect(remote.toasts).toHaveText('Could not load library');
  await expect(remote.libraryTitles).toHaveText(['..']);
  await remote.libraryRow('..').dblclick();
  await expect(remote.libraryRow('city.png')).toBeVisible();
});

for (const type of ['patch', 'snapshot']) {
  test(`another library told of in a ${type} is read once, from its top folder`, async ({ remotePage: remote }) => {
    let socket;
    await remote.page.routeWebSocket(/\/ws/, (ws) => {
      socket = ws;
      ws.connectToServer();
    });
    const opened = (libraryRevision, blank = false) => socket.send(JSON.stringify({
      type, sections: { show: { blank, frozen: false, takeFadeMs: 500, libraryRevision } },
    }));
    await remote.signIn();
    await remote.showLibrary('Images');
    await remote.libraryRow('Backgrounds').dblclick();
    await expect(remote.libraryTitles).toHaveText(['..', 'ocean.png', 'forest.png']);

    // Each read of the top folder answers with how many there were.
    let reads = 0;
    await remote.page.route(/\/api\/v1\/library\/images\?(?!.*folder=)/, (route) => {
      reads += 1;
      return route.fulfill({
        json: { rows: [{ type: 'image', filename: 'a.png', title: `read ${reads}` }], total: 1 },
      });
    });
    opened(99);
    await expect(remote.libraryTitles).toHaveText(['read 1']);
    opened(99, true);
    opened(100);
    await expect(remote.libraryTitles).toHaveText(['read 2']);
  });
}

test('signing in reads the list once', async ({ remotePage: remote }) => {
  let reads = 0;
  remote.page.on('request', (request) => {
    if (request.url().includes('/api/v1/library/songs')) reads += 1;
  });
  await remote.signIn();
  await expect(remote.libraryRows.first()).toBeVisible();
  expect(reads).toBe(1);
});

test('a double-click on a folder already chosen only opens it', async ({ remote }) => {
  await remote.showLibrary('Images');
  const folder = remote.libraryRow('Backgrounds');
  await folder.click();
  await folder.click();
  await expect(remote.libraryTitles).toHaveText(['..', 'ocean.png', 'forest.png']);
  // The second click of the gesture, on the row now under the pointer.
  await remote.page.mouse.down({ clickCount: 2 });
  await remote.page.mouse.up({ clickCount: 2 });
  await remote.letPass(300);
  await expect(remote.libraryTitles).toHaveText(['..', 'ocean.png', 'forest.png']);
});

test('the Live tab keeps its rows when a later read fails', async ({ remote }) => {
  await remote.showLibrary('Live');
  await expect(remote.libraryRow('Overflow room')).toBeVisible();
  const failed = remote.page.waitForResponse((res) => res.status() === 500);
  await remote.page.route(/\/api\/v1\/library\/live-sources\?/, (route) => route.fulfill(unreadable));
  await failed;
  await remote.letPass(100);
  await expect(remote.libraryRow('Overflow room')).toBeVisible();
});

test('the Live tab says it is empty once it can be read', async ({ remote }) => {
  await expect(remote.libraryRows.first()).toBeVisible();
  const live = /\/api\/v1\/library\/live-sources\?/;
  await remote.page.route(live, (route) => route.fulfill(unreadable));
  await remote.showLibrary('Live');
  await expect(remote.toasts).toHaveText('Could not load library');
  await expect(remote.libraryEmpty).toHaveCount(0);
  await remote.page.route(live, (route) => route.fulfill({ json: { rows: [], total: 0 } }));
  await expect(remote.libraryEmpty).toHaveText('No live sources found');
});

test('a live source shows its still, and its glyph while its picture is lost', async ({ remote }) => {
  const source = (name, signal) => ({
    id: `ndi:${name}`, kind: 'ndi', kindLabel: 'NDI', name, detail: '720p', signal, revision: 1,
  });
  await remote.page.route(/\/api\/v1\/library\/live-sources\?/, (route) => route.fulfill({
    json: { rows: [source('Camera 1', 'ok'), source('Camera 2', 'lost')], total: 2 },
  }));
  await remote.page.route(/\/api\/v1\/thumbs\/live-source\//, (route) => route.fulfill({
    contentType: 'image/svg+xml',
    body: '<svg xmlns="http://www.w3.org/2000/svg" width="160" height="90"/>',
  }));
  await remote.showLibrary('Live');
  await expect(remote.libraryTitles).toHaveText(['Camera 1', 'Camera 2']);
  await expect(remote.libraryRows.nth(0).locator('.row-sub')).toHaveText('NDI, 720p');
  await expect(remote.libraryRows.nth(0).locator('img')).toBeVisible();
  await expect(remote.libraryRows.nth(0).locator('.ic')).toHaveCount(0);
  await expect(remote.libraryRows.nth(1).locator('.ic')).toBeVisible();
  await expect(remote.libraryRows.nth(1).locator('img')).toHaveCount(0);
});
