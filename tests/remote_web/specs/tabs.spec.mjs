// The library tabs behind the strip's arrow: Audio, Browser and Live.

import { expect, test } from '../harness/test.mjs';

test('the strip shows five tabs, and its arrow the rest', async ({ remote }) => {
  const shown = remote.libraryTabs.locator('.tab-page:not([inert]) .tab-btn');
  await expect(shown).toHaveText(['Songs', 'Freeform', 'Bibles', 'Videos', 'Images']);
  await remote.moreTabs.click();
  await expect(shown).toHaveText(['Audio', 'Browser', 'Live']);
  await remote.firstTabs.click();
  await expect(shown).toHaveText(['Songs', 'Freeform', 'Bibles', 'Videos', 'Images']);
});

test('the tab shown is kept across a reload', async ({ remote }) => {
  await remote.showLibrary('Live');
  await remote.page.reload();
  await remote.waitForSnapshot();
  await expect(remote.libraryTab('Live')).toHaveClass(/\bactive\b/);
  await expect(remote.librarySearch).toHaveAttribute('placeholder', 'Search Live…');
});

test('Audio lists its folders and files, and a double-click plays one', async ({ remote, observer }) => {
  await remote.showLibrary('Audio');
  await expect(remote.libraryTitles)
    .toHaveText(['Preludes', 'Gathering pad.wav', 'Postlude.flac', 'Tone.wav']);

  await remote.libraryRow('Tone.wav').dblclick();
  await observer.waitFor((s) => s.program.content === 'audio', 'the audio live');
  expect(remote.commands('audio.play')).toEqual([
    { name: 'audio.play', args: { filename: 'Tone.wav' } },
  ]);
  // No picture and no words: the app's mark, and the transport.
  await expect(remote.liveMark).toBeVisible();
  await expect(remote.videoPlay).toBeVisible();

  await remote.libraryRow('Preludes').dblclick();
  await expect(remote.libraryTitles).toHaveText(['..', 'Prelude in G.mp3']);
});

test('Browser lists the pages, and one plays with Previous and Reload', async ({ remote, observer }) => {
  const pictures = remote.outputPictures();
  await remote.showLibrary('Browser');
  await expect(remote.libraryTitles)
    .toHaveText(['Announcements', 'Countdown', 'Welcome slides']);

  await remote.libraryRow('Countdown').dblclick();
  await observer.waitFor((s) => s.program.content === 'web', 'the page live');
  expect(remote.commands('webPage.play')).toHaveLength(1);
  await expect(remote.transportButtons).toHaveText(['Previous', 'Blank', 'Freeze', 'Reload']);
  // No page before this one yet.
  await expect(remote.webBack).toBeDisabled();
  await remote.webReload.click();
  await expect.poll(() => remote.commands('webPage.reload').length).toBe(1);
  // The app's mark alone: no words, and no picture of it asked for.
  await expect(remote.liveMark).toBeVisible();
  await expect(remote.live).toHaveText('');
  await expect(remote.live.locator('img')).toHaveCount(0);
  expect(pictures).toEqual([]);
});

test('Live lists the sources, and one plays', async ({ remote, observer }) => {
  const pictures = remote.outputPictures();
  await remote.showLibrary('Live');
  // The stream is kept by the library; the list comes as it is read again.
  const stream = remote.libraryRow('Overflow room');
  await expect(stream).toBeVisible({ timeout: 8_000 });
  // Its kind on its second line, as on the console.
  await expect(stream.locator('.row-sub')).toHaveText('Stream');

  await stream.dblclick();
  await observer.waitFor((s) => s.program.liveSource?.problem, 'the source live, not connected');
  expect(remote.commands('liveSource.play')).toEqual([
    { name: 'liveSource.play', args: { source: 'stream:srt://127.0.0.1:9' } },
  ]);
  await expect(remote.title).toHaveText('Overflow room');
  // The app's mark alone: not why it does not show, and no picture asked for.
  await expect(remote.liveMark).toBeVisible();
  await expect(remote.live).toHaveText('');
  await expect(remote.live.locator('img')).toHaveCount(0);
  expect(pictures).toEqual([]);
});
