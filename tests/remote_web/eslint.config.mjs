// What `node lint.mjs` checks: the bundled client and these tests. Paths are
// from the top of the source tree, where lint.mjs runs ESLint.

import js from '@eslint/js';
import { defineConfig, globalIgnores } from 'eslint/config';
import globals from 'globals';

export default defineConfig([
  globalIgnores(['tests/remote_web/node_modules/', 'tests/remote_web/test-results/',
    'tests/remote_web/playwright-report/']),
  {
    files: ['src/remote/web/**/*.js'],
    extends: [js.configs.recommended],
    languageOptions: { sourceType: 'module', globals: globals.browser },
  },
  {
    // Node, with the browser's names for code a test runs in the page. A
    // test waits for what it expects (README.md): a fixed sleep is the
    // harness's apart() or letPass(), each saying why it is fixed.
    files: ['tests/remote_web/**/*.mjs'],
    extends: [js.configs.recommended],
    languageOptions: { sourceType: 'module', globals: { ...globals.node, ...globals.browser } },
    rules: {
      'no-restricted-syntax': ['error',
        {
          selector: "CallExpression[callee.property.name='waitForTimeout']",
          message: 'Wait for what the test expects (expect, observer.waitFor); a fixed sleep is '
            + "RemotePage's apart() or letPass() (README.md).",
        },
        {
          selector: "NewExpression[callee.name='Promise'] CallExpression[callee.name='setTimeout']"
            + '[arguments.0.type="Identifier"]',
          message: 'A promise that only sleeps is a fixed sleep: wait for what the test expects '
            + "(README.md), or use RemotePage's apart() or letPass().",
        },
      ],
    },
  },
]);
