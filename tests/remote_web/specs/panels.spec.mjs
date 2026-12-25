// The left column's two panels: folding one away, and the line between them.

import { expect, test } from '../harness/test.mjs';

test('a panel folds away under its title, and the other takes the room', async ({ remote }) => {
  const height = async (panel) => (await panel.boundingBox()).height;
  for (const [title, list, other] of [
    [remote.serviceTitleBar, remote.serviceList, remote.libraryPanel],
    [remote.libraryTitleBar, remote.libraryList, remote.servicePanel],
  ]) {
    const before = await height(other);
    await title.click();
    await expect(list).toBeHidden();
    await expect(title).toBeVisible();
    expect(await height(other)).toBeGreaterThan(before);

    await title.click();
    await expect(list).toBeVisible();
    expect(await height(other)).toBe(before);
  }
});

test('the line between the panels is dragged to resize them', async ({ remote }) => {
  const { mouse } = remote.page;
  const { x, y } = await remote.panelDivider();
  // Over it, not pressed: it stays.
  await mouse.move(x, y);
  await mouse.move(x, y + 3);
  expect((await remote.panelDivider()).y).toBe(y);

  await mouse.move(x, y);
  await mouse.down();
  await mouse.move(x, y + 80, { steps: 4 });
  await expect.poll(async () => Math.abs((await remote.panelDivider()).y - (y + 80))).toBeLessThan(2);
  await mouse.up();

  // Let go, it stays there, and the column takes clicks again.
  const dropped = (await remote.panelDivider()).y;
  await mouse.move(x, y + 77);
  expect((await remote.panelDivider()).y).toBe(dropped);
  await remote.serviceTitleBar.click();
  await expect(remote.serviceList).toBeHidden();
});
