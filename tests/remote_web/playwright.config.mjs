// Browser tests for the web remote. See README.md.

import { defineConfig } from '@playwright/test';

export default defineConfig({
  // The specs, or with a folder to write them to, the pictures for review.
  testDir: process.env.SEVENTHSLIDE_REMOTE_SHOTS_DIR ? './shots' : './specs',
  testMatch: '*.mjs',
  globalSetup: './harness/global-setup.mjs',
  // Every test has an app and a library of its own, so any two can run at once.
  fullyParallel: true,
  workers: process.env.CI ? 2 : undefined,
  // A test that passes only on a retry is a bug in the test or the remote.
  retries: 0,
  forbidOnly: !!process.env.CI,
  reporter: process.env.CI
    ? [['list'], ['html', { open: 'never' }]]
    : [['list']],
  use: {
    viewport: { width: 1280, height: 800 },
    trace: 'retain-on-failure',
    screenshot: 'only-on-failure',
  },
});
