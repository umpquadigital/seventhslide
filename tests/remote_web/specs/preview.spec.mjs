// A stack's Preview: what is sent to it is cued beside what is live, worked
// there, and taken live by Transition, T, or a Cut or a Fade from
// Transition's menu.
//
// The library's third stack, "Stage", has a Preview; nothing goes to it
// unless a test sends it there: the service's songs are put on Stage, and
// played from the page.

import { expect, test } from '../harness/test.mjs';

const GRACE_FIRST = 'Amazing grace how sweet the sound';
const GRACE_SECOND = 'That saved a wretch like me';
const GRACE_FIFTH = 'Twas grace that taught my heart to fear';
const HOLY_FIRST = 'Holy holy holy';

/** Open the service, put its two songs on Stage, and play Amazing Grace from
 *  the page: it is cued there. The observer, which has a tab of its own,
 *  looks at Stage too. */
async function cueGrace(app, remote, observer) {
  const stack = app.fixture.previewStack.id;
  await remote.openServiceFrom(observer, app.fixture.serviceId, 'Sunday Service');
  for (const title of ['Amazing Grace', 'Holy Holy Holy']) {
    await observer.run('rundown.setStack', { item: await observer.itemId(title), stack });
  }
  await observer.run('tab.select', { stack });
  await remote.serviceRow('Amazing Grace').dblclick();
  await expect(remote.previewCurrentWords).toHaveText(GRACE_FIRST);
}

/** What the observer holds of Stage: a stack with a tab, or nothing. */
function held(app) {
  const { id } = app.fixture.previewStack;
  return (s) => s.stacks.list.find((e) => e.id === id && (e.live || e.cued));
}

test('a stack with no Preview shows one well, and none of the take', async ({ remote }) => {
  await expect(remote.previewColumn).toBeHidden();
  await expect(remote.transition).toBeHidden();
});

test('a song sent to a stack with a Preview is cued, worked there, and taken where it was', async ({ app, remote, observer }) => {
  await cueGrace(app, remote, observer);

  // Cued: in the Preview; nothing live on Stage.
  await expect(remote.previewColumn).toBeVisible();
  await expect(remote.previewClear).toBeEnabled();
  await expect(remote.liveMark).toBeVisible();
  await expect(remote.stackTab('Stage')).toBeVisible();
  await observer.waitFor((s) => s.preview.content && !s.program.content,
    'the song cued on Stage, nothing live');

  // Worked in Preview: a tap moves what is cued, not what is live.
  await remote.previewLine(GRACE_SECOND).click();
  await observer.waitFor((s) => s.preview.line === 1, 'the cued song on its second line');
  expect(remote.commands('slide.goTo').at(-1).args).toEqual({ line: 1, side: 'preview' });

  // Taken: live where it was cued, and the Preview empty again. What is live
  // can still be taken back.
  await remote.transition.click();
  await expect(remote.currentWords).toHaveText(GRACE_SECOND);
  await expect(remote.previewClear).toBeDisabled();
  await expect(remote.transition).toBeEnabled();
  await observer.waitFor((s) => s.program.line === 1 && !s.preview.content,
    'the song live on its second line');
  expect(remote.commands('stack.take')).toEqual([
    { name: 'stack.take', args: { stack: app.fixture.previewStack.id } },
  ]);
});

test('a web page is cued by its address, with no picture of it', async ({ app, remote, observer }) => {
  await cueGrace(app, remote, observer);
  const pictures = remote.outputPictures();
  const listed = await remote.page.request.get(`${app.url}/api/v1/library/web-pages`);
  const page = (await listed.json()).rows.find((row) => row.name === 'Countdown').id;
  await observer.run('webPage.play', { page, stack: app.fixture.previewStack.id });
  await expect(remote.previewWebAddress).toHaveText('https://example.com/countdown');
  await expect(remote.preview.locator('img')).toHaveCount(0);
  expect(pictures).toEqual([]);
});

test('T takes what is cued, and what was live goes back to the Preview', async ({ app, remote, observer }) => {
  await cueGrace(app, remote, observer);
  // With Ctrl it is the browser's.
  await remote.page.keyboard.press('Control+t');
  await remote.page.keyboard.press('t');
  await expect(remote.currentWords).toHaveText(GRACE_FIRST);
  expect(remote.commands('stack.take')).toHaveLength(1);

  await remote.apart();
  await remote.serviceRow('Holy Holy Holy').dblclick();
  await expect(remote.previewCurrentWords).toHaveText(HOLY_FIRST);
  await remote.page.keyboard.press('t');
  await expect(remote.currentWords).toHaveText(HOLY_FIRST);
  await expect(remote.previewCurrentWords).toHaveText(GRACE_FIRST);
});

test('a Fade length that was not taken goes back to the one kept', async ({ app, remote, observer }) => {
  await cueGrace(app, remote, observer);
  await remote.takeMenuButton.click();
  await expect(remote.takeFadeShown).toHaveText('0.5 s');
  await app.stop();
  await expect(remote.offline).toBeVisible();
  await remote.takeFadeLonger.click();
  await expect(remote.toasts).toHaveText('Not connected');
  await expect(remote.takeFadeShown).toHaveText('0.5 s');
  await expect(remote.takeFadeLength).toHaveValue('0.5');
});

test('Transition\'s menu takes by a Cut or a Fade of this computer\'s length; Clear drops what is cued', async ({ app, remote, observer }) => {
  const stage = app.fixture.previewStack.id;
  await cueGrace(app, remote, observer);
  await remote.takeMenuButton.click();
  await expect(remote.takeMenu).toBeVisible();
  await expect(remote.takeFadeShown).toHaveText('0.5 s');
  await expect(remote.takeFadeLength).toHaveValue('0.5');

  // Its length a step at a time, or typed; kept on the computer, and the
  // menu still open for the take.
  await remote.takeFadeLonger.click();
  await remote.takeFadeLonger.click();
  await expect(remote.takeFadeShown).toHaveText('0.7 s');
  await observer.waitFor((s) => s.show.takeFadeMs === 700, 'the Fade kept at 0.7 s');
  await remote.takeFadeShorter.click();
  await observer.waitFor((s) => s.show.takeFadeMs === 600, 'the Fade kept at 0.6 s');
  await remote.takeFadeLength.fill('1.5');
  await remote.takeFadeLength.press('Enter');
  await observer.waitFor((s) => s.show.takeFadeMs === 1500, 'the Fade kept at 1.5 s');
  await expect(remote.takeMenu).toBeVisible();

  await remote.takeFade.click();
  await expect(remote.takeMenu).toBeHidden();
  await expect(remote.currentWords).toHaveText(GRACE_FIRST);
  expect(remote.commands('stack.take').at(-1).args).toEqual({
    stack: stage, transition: 'fade', durationMs: 1500,
  });

  // By a Cut: what went back to the Preview comes live again.
  await remote.letPass(1600);  // the 1500 ms fade ends
  await remote.serviceRow('Holy Holy Holy').dblclick();
  await expect(remote.previewCurrentWords).toHaveText(HOLY_FIRST);
  await remote.takeMenuButton.click();
  await remote.takeCut.click();
  await expect(remote.currentWords).toHaveText(HOLY_FIRST);
  expect(remote.commands('stack.take').at(-1).args).toEqual({
    stack: stage, transition: 'cut', durationMs: 0,
  });

  // Cleared, what went back is gone, and what is live stays.
  await expect(remote.previewCurrentWords).toHaveText(GRACE_FIRST);
  await remote.previewClear.click();
  await expect(remote.previewClear).toBeDisabled();
  await expect(remote.currentWords).toHaveText(HOLY_FIRST);
});

test('a service row sent to a stack with a Preview is not marked until it is live', async ({ app, remote, observer }) => {
  // Its one row, Amazing Grace, plays on Stage.
  await remote.openServiceFrom(observer, app.fixture.stageServiceId, 'Stage cues');
  const graceRow = (s) => s.rundown.items.find((i) => i.title === 'Amazing Grace');
  await observer.waitFor(graceRow, 'the rundown, as the observer has it');
  await remote.serviceRow('Amazing Grace').dblclick();
  await expect(remote.previewCurrentWords).toHaveText(GRACE_FIRST);
  // Cued: the Preview shows it; the rundown leaves it as it was.
  await observer.waitFor((s) => graceRow(s) && graceRow(s).cued, 'the row cued');
  await expect(remote.serviceRow('Amazing Grace')).not.toHaveClass(/\bplaying\b/);

  await remote.transition.click();
  await expect(remote.serviceRow('Amazing Grace')).toHaveClass(/\bplaying\b/);
});

test('a take with nothing cued sends what is live back; with neither side, nothing to take', async ({ app, remote, observer }) => {
  await cueGrace(app, remote, observer);
  await remote.page.keyboard.press('t');
  await expect(remote.currentWords).toHaveText(GRACE_FIRST);

  // Nothing cued, something live: the take sends it back to the Preview.
  await expect(remote.transition).toBeEnabled();
  await expect(remote.takeMenuButton).toBeEnabled();
  await remote.apart();
  await remote.page.keyboard.press('t');
  await observer.waitFor((s) => s.preview.content && !s.program.content,
    'Grace back in the Preview, nothing live on Stage');
  await expect(remote.previewCurrentWords).toHaveText(GRACE_FIRST);

  // Neither side holds anything: nothing to take, by button or key.
  await remote.previewClear.click();
  await observer.waitFor((s) => !s.preview.content && !s.program.content,
    'Stage empty on both sides');
  await expect(remote.transition).toBeDisabled();
  await expect(remote.takeMenuButton).toBeDisabled();
  await remote.page.keyboard.press('t');
  expect(remote.commands('stack.take')).toHaveLength(2);
});

test('the arrows drive what is live; T not while typing', async ({ app, remote, observer }) => {
  await cueGrace(app, remote, observer);
  await remote.page.keyboard.press('t');
  await expect(remote.currentWords).toHaveText(GRACE_FIRST);

  // Next is the next slide: Grace's are four lines each.
  await remote.page.keyboard.press('ArrowRight');
  await expect(remote.currentWords).toHaveText(GRACE_FIFTH);
  await observer.waitFor((s) => s.program.line === 4 && !s.preview.content,
    'what is live moved, nothing cued');

  // A T typed into a search box is a letter.
  await remote.apart();
  await remote.serviceRow('Holy Holy Holy').dblclick();
  await expect(remote.previewCurrentWords).toHaveText(HOLY_FIRST);
  await remote.librarySearch.click();
  await remote.page.keyboard.type('t');
  await expect(remote.librarySearch).toHaveValue('t');
  await expect(remote.previewCurrentWords).toHaveText(HOLY_FIRST);
  expect(remote.commands('stack.take')).toHaveLength(1);
});

test('a blank goes with its side at the take', async ({ app, remote, observer }) => {
  const stage = held(app);
  await cueGrace(app, remote, observer);
  await remote.transition.click();
  await expect(remote.currentWords).toHaveText(GRACE_FIRST);
  // Nothing cued has nothing to blank.
  await expect(remote.previewBlank).toBeDisabled();

  // What is live blanked: the take still shows what is cued, and what was
  // live comes back blanked.
  await remote.page.keyboard.press('Shift+B');
  await observer.waitFor((s) => stage(s) && stage(s).blank, 'Stage blanked');
  await remote.apart();
  await remote.serviceRow('Holy Holy Holy').dblclick();
  await expect(remote.previewCurrentWords).toHaveText(HOLY_FIRST);
  await expect(remote.previewBlank).toBeEnabled();
  await expect(remote.previewBlank).not.toHaveClass(/\bis-blank\b/);
  await expect(remote.takeHeld).toBeHidden();
  await remote.page.keyboard.press('t');
  await expect(remote.currentWords).toHaveText(HOLY_FIRST);
  await expect(remote.previewCurrentWords).toHaveText(GRACE_FIRST);
  await expect(remote.previewBlank).toHaveClass(/\bis-blank\b/);
  await observer.waitFor((s) => stage(s) && !stage(s).blank && stage(s).previewBlank,
    'what is live unblanked, what went back blanked');

  // The Preview's own Blank lifts it.
  await remote.previewBlank.click();
  await expect(remote.previewBlank).not.toHaveClass(/\bis-blank\b/);
  expect(remote.commands('stack.blank').at(-1).args).toEqual({
    stack: app.fixture.previewStack.id, side: 'preview',
  });
  await observer.waitFor((s) => stage(s) && !stage(s).previewBlank, 'nothing blanked');
});

test('a take onto a frozen stack says it will not show', async ({ app, remote, observer }) => {
  await cueGrace(app, remote, observer);
  await remote.transition.click();
  await expect(remote.currentWords).toHaveText(GRACE_FIRST);
  await expect(remote.takeHeld).toBeHidden();
  await remote.page.keyboard.press('Shift+F');
  await expect(remote.takeHeld).toHaveText('Frozen: the take will not show');
  await remote.page.keyboard.press('Shift+F');
  await expect(remote.takeHeld).toBeHidden();
});

test('Shift+click on a tab clears what is live, then what is cued; middle-click the same', async ({ app, remote, observer }) => {
  const stageId = app.fixture.previewStack.id;
  const stage = held(app);
  await cueGrace(app, remote, observer);
  await remote.transition.click();
  await expect(remote.currentWords).toHaveText(GRACE_FIRST);
  await remote.apart();
  await remote.serviceRow('Holy Holy Holy').dblclick();
  await expect(remote.previewCurrentWords).toHaveText(HOLY_FIRST);

  // Live and cued: the first clears what is live, and the tab stays for
  // what is cued.
  await remote.stackTab('Stage').click({ modifiers: ['Shift'] });
  await observer.waitFor((s) => stage(s) && !stage(s).live && stage(s).cued,
    'Stage cleared live, still cued');
  await expect(remote.currentWords).toHaveCount(0);
  await expect(remote.stackTab('Stage')).toBeVisible();
  await expect(remote.previewCurrentWords).toHaveText(HOLY_FIRST);

  // Only cued: the second closes the tab.
  await remote.stackTab('Stage').click({ modifiers: ['Shift'] });
  await observer.waitFor((s) => !stage(s), 'Stage holds nothing');
  await expect(remote.stackTab('Stage')).toHaveCount(0);

  // Cued alone from the first, one middle-click closes it.
  await remote.apart();
  await remote.serviceRow('Amazing Grace').dblclick();
  await expect(remote.previewCurrentWords).toHaveText(GRACE_FIRST);
  await remote.stackTab('Stage').click({ button: 'middle' });
  await observer.waitFor((s) => !stage(s), 'Stage holds nothing again');
  await expect(remote.stackTab('Stage')).toHaveCount(0);
  // Each was the tab's clear, which the server chose a side for.
  expect(remote.commands('stack.clear'))
    .toEqual(Array(3).fill({ name: 'stack.clear', args: { stack: stageId, side: 'either' } }));
});
