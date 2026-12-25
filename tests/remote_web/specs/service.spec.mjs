// The service: the one the console has open, and playing its rundown.

import { RemotePage } from '../harness/remote-page.mjs';
import { expect, test } from '../harness/test.mjs';

const SUNDAY = [
  '1. Amazing Grace', '2. Holy Holy Holy', 'Scripture', '3. John 3:16-17', '4. sunrise.png',
  '5. ocean.png', '6. forest.png', '7. Welcome',
];

test('the panel shows the service the console has open, and offers no edits', async ({ app, remote, observer }) => {
  await remote.expectService('');
  // No service open: the well is empty.
  await expect(remote.serviceList).toBeEmpty();

  await remote.openServiceFrom(observer, app.fixture.serviceId, 'Sunday Service');
  await expect.poll(() => remote.serviceTitles()).toEqual(SUNDAY);
  // A playback remote: the panel is its title bar and the rundown, with no
  // toolbar; nothing in it adds, removes, moves or opens.
  await expect(remote.servicePanel.locator('.dock-title')).toHaveText('Service');
  await expect(remote.servicePanel.locator('.dock-title + .panel-body > *')).toHaveCount(1);
  await expect(remote.servicePanel.getByRole('button')).toHaveCount(0);
  await expect(remote.serviceList.locator('[draggable="true"]')).toHaveCount(0);

  // The console opens another; the panel follows.
  await remote.openServiceFrom(observer, app.fixture.otherServiceId, 'Good Friday');
  await expect(remote.serviceList).toBeEmpty();
});

test('a first click, however soon after the page loads, selects and does not open', async ({ app, page }) => {
  // The page's clock held a moment after loading: a click there is still a
  // first click, not the second of a double.
  await page.clock.install({ time: new Date('2026-10-19T10:00:00') });
  await page.clock.pauseAt(new Date('2026-10-19T10:00:00.100'));
  const remote = new RemotePage(page, app);
  await remote.open();
  await remote.signIn();

  await remote.showLibrary('Images');
  await remote.libraryRow('Backgrounds').click();
  await expect(remote.libraryRow('Backgrounds')).toHaveClass(/\bmarquee-selected\b/);
  await expect(remote.libraryRow('city.png')).toBeVisible();
});

test.describe('the rundown', () => {
  test.beforeEach(async ({ app, remote, observer }) => {
    await remote.openServiceFrom(observer, app.fixture.serviceId, 'Sunday Service');
  });

  test('a double-click puts an item live, once', async ({ remote, observer }) => {
    const holy = await observer.itemId('Holy Holy Holy');
    const grace = await observer.itemId('Amazing Grace');
    await remote.serviceRow('Holy Holy Holy').dblclick();
    await observer.waitFor((s) => s.program.item === holy, 'item 2 live');
    await expect(remote.serviceRow('Holy Holy Holy')).toHaveClass(/\bplaying\b/);
    await expect(remote.currentWords).toHaveText('Holy holy holy');
    expect(remote.commands('rundown.play')).toEqual([
      { name: 'rundown.play', args: { item: holy } },
    ]);

    // Selected already: the first click plays, the second does not again.
    await remote.apart();
    await remote.serviceRow('Amazing Grace').click();
    await remote.apart();
    await remote.serviceRow('Amazing Grace').dblclick();
    await observer.waitFor((s) => s.program.item === grace, 'item 1 live');
    await expect(remote.serviceRow('Holy Holy Holy')).not.toHaveClass(/\bplaying\b/);
    await remote.letPass(300);
    expect(remote.commands('rundown.play')).toHaveLength(2);
  });

  test('an item sent once to another stack is not marked there', async ({ app, remote, observer }) => {
    const item = await observer.itemId('Amazing Grace');
    await observer.run('rundown.play', { item, stack: app.fixture.secondStack.id });
    await expect(remote.currentWords).toHaveText('Amazing grace how sweet the sound');
    await expect(remote.stackTab('Lower thirds')).toHaveClass(/\bis-active\b/);
    await expect(remote.serviceRow('Amazing Grace')).not.toHaveClass(/\bplaying\b/);

    // Played from the rundown it goes to its own stack, and is marked.
    await remote.serviceRow('Amazing Grace').dblclick();
    await expect(remote.serviceRow('Amazing Grace')).toHaveClass(/\bplaying\b/);
  });

  test('a rundown changed on the console shows as it is now', async ({ remote, observer }) => {
    await remote.serviceRow('Welcome').click();
    const item = await observer.itemId('Holy Holy Holy');
    await observer.run('rundown.move', { item, index: 0 });
    await observer.run('rundown.remove', { item: await observer.itemId('sunrise.png') });
    await expect.poll(() => remote.serviceTitles()).toEqual([
      '1. Holy Holy Holy', '2. Amazing Grace', 'Scripture', '3. John 3:16-17', '4. ocean.png',
      '5. forest.png', '6. Welcome',
    ]);
    await expect(remote.serviceRow('Welcome')).toHaveAttribute('aria-selected', 'true');
    await expect(remote.serviceList.locator('.marquee-selected')).toHaveCount(1);

    // A row plays the item it now shows, and the others stay as they are.
    const other = await remote.serviceRow('Amazing Grace').elementHandle();
    await remote.serviceRow('Holy Holy Holy').dblclick();
    await expect(remote.serviceRow('Holy Holy Holy')).toHaveClass(/\bplaying\b/);
    expect(remote.commands('rundown.play')).toEqual([{ name: 'rundown.play', args: { item } }]);
    expect(await other.evaluate((row) => row.isConnected)).toBe(true);
  });

  test('a rundown emptied and opened again has no row selected', async ({ app, remote, observer }) => {
    await remote.serviceRow('Holy Holy Holy').click();
    await remote.openServiceFrom(observer, app.fixture.otherServiceId, 'Good Friday');
    await expect(remote.serviceList).toBeEmpty();
    await remote.openServiceFrom(observer, app.fixture.serviceId, 'Sunday Service');
    await expect(remote.serviceRow('Holy Holy Holy')).toHaveAttribute('aria-selected', 'false');
  });

  test('one row is selected at a time', async ({ remote }) => {
    await remote.serviceRow('Holy Holy Holy').click();
    await expect(remote.serviceRow('Holy Holy Holy')).toHaveAttribute('aria-selected', 'true');
    await remote.serviceRow('sunrise.png').click({ modifiers: ['ControlOrMeta'] });
    await expect(remote.serviceRow('sunrise.png')).toHaveClass(/\bmarquee-selected\b/);
    await expect(remote.serviceRow('sunrise.png')).toHaveAttribute('aria-selected', 'true');
    await expect(remote.serviceRow('Holy Holy Holy')).toHaveAttribute('aria-selected', 'false');
    await expect(remote.serviceList.locator('.marquee-selected')).toHaveCount(1);
  });

  test('an item with actions is marked', async ({ remote, observer }) => {
    const marked = remote.serviceRows.filter({ has: remote.page.locator('.svc-mark') })
      .locator('.row-title');
    await expect(remote.serviceRow('Amazing Grace')).toBeVisible();
    await expect(marked).toHaveCount(0);

    const item = await observer.itemId('Amazing Grace');
    const play = await observer.itemId('John 3:16-17');
    await observer.run('rundown.setActions', { item, actions: [{ play }] });
    await expect(marked).toHaveText(['Amazing Grace']);

    await observer.run('rundown.setActions', { item, actions: [] });
    await expect(marked).toHaveCount(0);
  });
});
