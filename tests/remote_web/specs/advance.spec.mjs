// Auto-advance: the chip, its settings, and slides moving on their own.

import { expect, test } from '../harness/test.mjs';

/** Amazing Grace live (two slides: lines 0 and 4) with a one-second interval. */
async function songWithOneSecond(remote, observer) {
  await remote.playFromLibrary('Songs', 'Amazing Grace');
  await expect(remote.currentWords).toHaveText('Amazing grace how sweet the sound');
  await remote.openControllerMenu();
  await remote.advanceInterval.fill('1');
  await remote.advanceInterval.press('Tab');
  await observer.waitFor((s) => s.autoAdvance.stacks.main?.intervalSec === 1, 'a one-second interval');
}

/** No stack is moving on its own. */
const noneAdvancing = (s) => Object.values(s.autoAdvance.stacks).every((a) => !a.enabled);

test('it moves through the slides on its own and stops at the end', async ({ remote, observer }) => {
  await songWithOneSecond(remote, observer);
  await remote.page.locator('#u_lines').click({ position: { x: 5, y: 5 } });  // close the menu

  await remote.autoAdvance.click();
  await expect(remote.autoAdvance).toHaveClass(/\bis-on\b/);
  await observer.waitFor((s) => s.autoAdvance.stacks.main.enabled, 'Main advancing');
  await observer.waitFor((s) => s.program.line === 4, 'the second slide, unasked', 4_000);
  await expect(remote.currentWords).toHaveText('Twas grace that taught my heart to fear');
  // Nothing after the last slide: it stops there.
  await observer.waitFor(noneAdvancing, 'advancing stopped', 4_000);
  expect(observer.program.line).toBe(4);
});

test('Loop goes round to the first slide again', async ({ remote, observer }) => {
  await songWithOneSecond(remote, observer);
  await remote.page.locator('label[for="autoAdvanceLoop"] ~ .toggle-switch').click();
  await expect(remote.advanceLoop).toBeChecked();
  await observer.waitFor((s) => s.autoAdvance.stacks.main?.loop === true, 'Loop on');
  await remote.page.locator('#u_lines').click({ position: { x: 5, y: 5 } });

  await remote.autoAdvance.click();
  await observer.waitFor((s) => s.program.line === 4, 'the second slide', 4_000);
  await observer.waitFor((s) => s.program.line === 0, 'round to the first', 4_000);
  expect(observer.advance.main.enabled).toBe(true);
});

test('a change sends only the setting changed, and leaves the others as they are',
  async ({ remote, observer }) => {
    await songWithOneSecond(remote, observer);
    // Another device sets the interval just before the phone flips Loop.
    await observer.run('stack.setAutoAdvance', { stack: 'main', intervalSec: 7 });
    const before = remote.sent.length;
    await remote.page.locator('label[for="autoAdvanceLoop"] ~ .toggle-switch').click();
    await observer.waitFor((s) => s.autoAdvance.stacks.main?.loop === true, 'Loop on');
    const sent = remote.sent.slice(before).filter((c) => c.name === 'stack.setAutoAdvance');
    expect(sent).toHaveLength(1);
    // What the phone last heard of the others is not sent back over theirs.
    expect(Object.keys(sent[0].args).sort()).toEqual(['loop', 'stack']);
    expect(observer.advance.main.intervalSec).toBe(7);
  });

test('turning it off stops it', async ({ remote, observer }) => {
  await songWithOneSecond(remote, observer);
  await remote.page.locator('#u_lines').click({ position: { x: 5, y: 5 } });
  await remote.autoAdvance.click();
  await observer.waitFor((s) => s.autoAdvance.stacks.main.enabled, 'Main advancing');
  await remote.autoAdvance.click();
  await expect(remote.autoAdvance).not.toHaveClass(/\bis-on\b/);
  await observer.waitFor(noneAdvancing, 'advancing stopped');

  await remote.letPass(1_500);
  expect(observer.program.line).toBe(0);
});

test('the interval is the stack\'s, and one that is no number of seconds is not sent',
  async ({ remote, observer }) => {
    await remote.playFromLibrary('Songs', 'Amazing Grace');
    await remote.openControllerMenu();
    // The server's default, as the console shows it.
    await expect(remote.advanceInterval).toHaveValue(String(observer.advance.main.intervalSec));
    await remote.advanceInterval.fill('1');
    await remote.advanceInterval.press('Tab');
    await observer.waitFor((s) => s.autoAdvance.stacks.main?.intervalSec === 1, 'a one-second interval');

    const before = remote.sent.length;
    await remote.advanceInterval.fill('');
    await remote.advanceInterval.press('Tab');
    await expect(remote.advanceInterval).toHaveValue('1');
    expect(remote.sent.slice(before).map((c) => c.name)).not.toContain('stack.setAutoAdvance');
    expect(observer.advance.main.intervalSec).toBe(1);
  });
