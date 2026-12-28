import { expect, test } from '../harness/test.mjs';

const JOHN_3 = [
  'For God so loved the world, that he gave his only Son.',
  'For God did not send his Son into the world to condemn the world.',
  'Whoever believes in him is not condemned.',
];

function played(remote) {
  return remote.commands('bible.play').map(({ args }) => `${args.book} ${args.chapter}`);
}

// A window so low that the songs, John 3 and Psalm 23 are each taller than
// the library's list.
const LOW = { width: 1280, height: 320 };

function scrolled(remote) {
  return remote.libraryList.evaluate((list) => list.scrollTop);
}

/** Scroll the library's list to ``top``, or its end if that is nearer. */
async function scrollList(remote, top) {
  await remote.libraryList.evaluate((list, to) => { list.scrollTop = to; }, top);
  expect(await scrolled(remote)).toBeGreaterThan(0);
}

test.beforeEach(async ({ remote }) => {
  await remote.showLibrary('Bibles');
  await expect(remote.bibleSelect).toHaveText('Sample Bible');
});

test('a reference lists its verses, and a double-click plays one, once', async ({ remote, observer }) => {
  await remote.bibleReference.fill('John 3');
  await expect(remote.verses.locator('.verse-num')).toHaveText(['16', '17', '18']);
  await expect(remote.verses.locator('.row-title')).toHaveText(JOHN_3);

  await remote.verses.nth(1).dblclick();
  await observer.waitFor((s) => s.program.content === 'bible', 'the verse live');
  await expect(remote.lines.first()).toContainText('For God did not send');
  expect(remote.commands('bible.play')).toEqual([{
    name: 'bible.play',
    args: { bible: remote.app.fixture.bibleId, book: 'John', chapter: 3, verseStart: 17, verseEnd: 17 },
  }]);

  // The verse is selected now: its first click plays, the second not again.
  await remote.verses.nth(1).dblclick();
  await remote.letPass(400);
  expect(remote.commands('bible.play')).toHaveLength(2);
});

test('a passage opens at its first verse, and stays where it was in another Bible', async ({ remote }) => {
  await remote.page.setViewportSize(LOW);
  await remote.bibleReference.fill('John 3');
  await expect(remote.verses).toHaveCount(3);
  await remote.showLibrary('Songs');
  await expect(remote.libraryRow('Amazing Grace')).toBeAttached();
  await scrollList(remote, 1000);
  await remote.showLibrary('Bibles');
  await expect(remote.verses).toHaveCount(3);
  expect(await scrolled(remote)).toBe(0);

  await scrollList(remote, 1000);
  await remote.bibleReference.fill('Ps 23');
  await expect(remote.verses).toHaveCount(2);
  expect(await scrolled(remote)).toBe(0);

  await scrollList(remote, 20);
  const drawn = await remote.verses.first().elementHandle();
  await remote.bibleSelect.click();
  await remote.bibleMenu.getByText('Sample Bible').click();
  await expect.poll(() => drawn.evaluate((verse) => verse.isConnected)).toBe(false);
  await expect(remote.verses).toHaveCount(2);
  expect(await scrolled(remote)).toBe(20);
});

test('a passage found after its tab was left does not move the list shown', async ({ remote }) => {
  await remote.page.setViewportSize(LOW);
  const answers = await remote.holdAnswers('bible.resolve');
  await remote.bibleReference.fill('John 3');
  await expect.poll(answers.held).toBe(1);
  await remote.showLibrary('Songs');
  await expect(remote.libraryRow('Amazing Grace')).toBeAttached();
  await scrollList(remote, 20);
  await answers.letGo();
  expect(await scrolled(remote)).toBe(20);
});

test('Enter plays every verse the reference found', async ({ remote, observer }) => {
  await remote.bibleReference.fill('Ps 23');
  await expect(remote.verses).toHaveCount(2);
  await remote.bibleReference.press('Enter');
  await observer.waitFor((s) => s.program.content === 'bible', 'the passage live');
  expect(remote.commands('bible.play').at(-1).args)
    .toMatchObject({ book: 'Psalms', chapter: 23, verseStart: 1, verseEnd: 2 });
});

test('Enter plays the reference as it reads, however soon after typing', async ({ remote }) => {
  await remote.bibleReference.fill('Ps 23');
  await expect(remote.verses).toHaveCount(2);
  await remote.enterReference('John 3');
  await expect(remote.verses).toHaveCount(3);
  await expect.poll(() => played(remote)).toEqual(['John 3']);

  // Nor are the books suggested for what was typed before its answer.
  await remote.bibleReference.fill('Jo');
  await expect(remote.bibleSuggestions).toHaveText(['John']);
  await remote.enterReference('Ps 23');
  await expect(remote.verses).toHaveCount(2);
  await expect.poll(() => played(remote)).toEqual(['John 3', 'Psalms 23']);
  await expect(remote.bibleReference).toHaveValue('Ps 23');

  // One that finds nothing, or none at all, plays nothing.
  await remote.enterReference('Hezekiah 1');
  await expect(remote.libraryEmpty).toHaveText('Could not find "Hezekiah 1" in this bible.');
  await remote.bibleReference.fill('Ps 23');
  await expect(remote.verses).toHaveCount(2);
  await remote.enterReference('');
  await expect(remote.verses).toHaveCount(0);
  await remote.enterReference('John 3');
  await expect.poll(() => played(remote)).toEqual(['John 3', 'Psalms 23', 'John 3']);
});

test('Enter takes the book highlighted, typed on since', async ({ remote }) => {
  await remote.bibleReference.fill('J');
  await expect(remote.bibleSuggestions).toHaveText(['John']);
  await remote.enterReference('Jo');
  await expect(remote.bibleReference).toHaveValue('John ');
  expect(played(remote)).toEqual([]);
});

test('Enter does not play an earlier reference whose verses come late', async ({ remote }) => {
  const answers = await remote.holdAnswers('bible.resolve');
  await remote.bibleReference.fill('Ps 23');
  await expect.poll(answers.held).toBe(1);
  await remote.bibleReference.fill('John 3');
  await answers.letGo();
  await remote.bibleReference.press('Enter');
  await expect.poll(() => played(remote)).toEqual(['John 3']);
});

test('Enter plays once its verses come, however late', async ({ remote }) => {
  const answers = await remote.holdAnswers('bible.resolve');
  await remote.enterReference('John 3');
  await expect.poll(answers.held).toBe(1);
  // Past the pause that would have looked it up without Enter.
  await remote.letPass(400);
  expect(remote.commands('bible.resolve')).toHaveLength(1);
  await answers.letGo();
  await expect.poll(() => played(remote)).toEqual(['John 3']);
});

test('books that come after the reference was cleared are not suggested', async ({ remote }) => {
  const answers = await remote.holdAnswers('bible.suggestBooks');
  await remote.bibleReference.fill('Jo');
  await expect.poll(answers.held).toBe(1);
  await remote.bibleReferenceClear.click();
  await expect(remote.bibleReferenceClear).toBeHidden();
  await answers.letGo();
  await expect(remote.bibleSuggestions).toHaveCount(0);

  // Nor are they for a moment, until typing pauses.
  const more = await remote.holdAnswers('bible.suggestBooks');
  await remote.bibleReference.fill('Jo');
  await expect.poll(more.held).toBe(1);
  await remote.bibleReference.fill('');
  await more.letGo();
  expect(await remote.bibleSuggestions.count()).toBe(0);
});

test('a reference that finds nothing says why, unless books are suggested', async ({ remote }) => {
  await remote.bibleReference.fill('Hezekiah 1');
  await expect(remote.libraryEmpty).toHaveText('Could not find "Hezekiah 1" in this bible.');
  await remote.bibleReference.fill('John 3:99');
  await expect(remote.libraryEmpty).toHaveText('John 3 has no verse 99.');

  // The suggestions are the answer while there are any.
  await remote.bibleReference.fill('Jo');
  await expect(remote.bibleSuggestions).toHaveText(['John']);
  await expect(remote.libraryEmpty).toHaveCount(0);

  await remote.bibleReference.fill('John 3');
  await expect(remote.verses).toHaveCount(3);
  await expect(remote.libraryEmpty).toHaveCount(0);
  await remote.bibleReference.fill('');
  await expect(remote.verses).toHaveCount(0);
  await expect(remote.libraryEmpty).toHaveCount(0);
});

test('a partial book name is suggested, and Tab takes it', async ({ remote }) => {
  await remote.bibleReference.fill('Jo');
  await expect(remote.bibleSuggestions).toHaveText(['John']);
  await remote.bibleReference.press('Tab');
  await expect(remote.bibleReference).toHaveValue('John ');
  await expect(remote.bibleReference).toBeFocused();
  await remote.bibleReference.pressSequentially('3');
  await expect(remote.verses).toHaveCount(3);
  await expect(remote.bibleSuggestions).toHaveCount(0);
});

test('Shift+Tab goes back a field and takes no suggestion', async ({ remote }) => {
  await remote.bibleReference.fill('Jo');
  await expect(remote.bibleSuggestions).toHaveText(['John']);
  await remote.bibleReference.press('Shift+Tab');
  await expect(remote.bibleSelect).toBeFocused();
  await expect(remote.bibleReference).toHaveValue('Jo');
  await expect(remote.bibleSuggestions).toHaveCount(0);
});

test('a reference left in the field opens no list of books when its tab is shown again', async ({ remote }) => {
  await remote.bibleReference.fill('Jo');
  await expect(remote.bibleSuggestions).toHaveText(['John']);
  await remote.showLibrary('Songs');
  await remote.showLibrary('Bibles');
  await expect(remote.libraryEmpty).toHaveText('Could not find "Jo" in this bible.');
  await expect(remote.bibleSuggestions).toHaveCount(0);
  // They are offered again to someone typing.
  await remote.bibleReference.press('Enter');
  await expect(remote.bibleSuggestions).toHaveText(['John']);
});

test('one verse is selected at a time', async ({ remote }) => {
  await remote.bibleReference.fill('John 3');
  await expect(remote.verses).toHaveCount(3);
  await remote.verses.nth(0).click();
  await remote.verses.nth(2).click({ modifiers: ['Shift'] });
  await expect(remote.libraryList.locator('.verse-item.marquee-selected')).toHaveCount(1);
  await expect(remote.verses.nth(2)).toHaveClass(/\bmarquee-selected\b/);
});

test('the Bible menu lists the Bibles, the current one marked', async ({ remote }) => {
  await remote.bibleSelect.click();
  await expect(remote.bibleMenu).toBeVisible();
  await expect(remote.bibleMenu.locator('.menu-item')).toHaveText(['Sample Bible']);
  await expect(remote.bibleMenu.locator('.menu-item.is-chosen')).toHaveText('Sample Bible');
  // Escape closes it, as a tap outside does.
  await remote.page.keyboard.press('Escape');
  await expect(remote.bibleMenu).toBeHidden();
  await expect(remote.bibleSelect).toBeFocused();
  await remote.bibleSelect.click();
  await expect(remote.bibleMenu).toBeVisible();
  await remote.page.locator('body').click({ position: { x: 5, y: 5 } });
  await expect(remote.bibleMenu).toBeHidden();
});

test('the Bible menu lists more Bibles than 50, and with none on the tab says so', async ({ remote }) => {
  let rows = Array.from({ length: 60 }, (_, i) => ({ type: 'item', id: `b${i + 1}`, name: `Bible ${i + 1}` }));
  await remote.page.route(/\/api\/v1\/library\/bibles\?/, (route) => {
    const limit = Number(new URL(route.request().url()).searchParams.get('limit'));
    return route.fulfill({ json: { rows: rows.slice(0, limit), total: rows.length, offset: 0 } });
  });
  await remote.showLibrary('Songs');
  await remote.showLibrary('Bibles');
  await expect(remote.bibleSelect).toHaveText('Bible 1');
  await remote.bibleSelect.click();
  await expect(remote.bibleMenu.locator('.menu-item')).toHaveCount(60);

  rows = [];
  await remote.showLibrary('Songs');
  await remote.showLibrary('Bibles');
  await expect(remote.libraryEmpty).toHaveText('No Bibles turned on');
  await expect(remote.bibleSelect).toHaveText('Select bible…');
});

test('a Bible renamed in the app has its new name on the button', async ({ remote }) => {
  const renamed = { type: 'item', id: remote.app.fixture.bibleId, name: 'Renamed Bible' };
  await remote.page.route(/\/api\/v1\/library\/bibles\?/, (route) => (
    route.fulfill({ json: { rows: [renamed], total: 1, offset: 0 } })
  ));
  await remote.showLibrary('Songs');
  await remote.showLibrary('Bibles');
  await expect(remote.bibleSelect).toHaveText('Renamed Bible');
});

test('an older list of Bibles does not replace a newer one', async ({ remote }) => {
  const url = /\/api\/v1\/library\/bibles\?/;
  const asked = [];
  await remote.page.route(url, (route) => { asked.push(route); });
  const answer = async (route, name) => {
    const answered = remote.page.waitForResponse(url);
    await route.fulfill({ json: { rows: [{ type: 'item', id: name, name }], total: 1, offset: 0 } });
    await answered;
  };
  for (const times of [1, 2]) {
    await remote.showLibrary('Songs');
    await remote.showLibrary('Bibles');
    await expect.poll(() => asked.length).toBe(times);
  }
  await answer(asked[1], 'Newer Bible');
  await expect(remote.bibleSelect).toHaveText('Newer Bible');
  await answer(asked[0], 'Older Bible');
  await remote.letPass(100);
  await remote.bibleSelect.click();
  await expect(remote.bibleMenu.locator('.menu-item')).toHaveText(['Newer Bible']);
});

test('one menu is open at a time', async ({ remote }) => {
  // Each button says whether its menu is open.
  const expanded = async (bibles, controller) => {
    await expect(remote.bibleSelect).toHaveAttribute('aria-expanded', bibles);
    await expect(remote.controllerMenuButton).toHaveAttribute('aria-expanded', controller);
  };
  await expanded('false', 'false');
  await remote.bibleSelect.click();
  await expect(remote.bibleMenu).toBeVisible();
  await expanded('true', 'false');
  await remote.openControllerMenu();
  await expect(remote.bibleMenu).toBeHidden();
  await expanded('false', 'true');
  await remote.page.keyboard.press('Escape');
  await expect(remote.controllerMenu).not.toHaveClass(/\bopen\b/);
  await expanded('false', 'false');
});

test('the reference field is a whole field, under the Bible menu', async ({ remote }) => {
  const field = await remote.page.locator('#bibleSearchField').boundingBox();
  const menu = await remote.bibleSelect.boundingBox();
  expect(field.height).toBeGreaterThanOrEqual(menu.height);
  expect(field.y).toBeGreaterThanOrEqual(menu.y + menu.height);
});
