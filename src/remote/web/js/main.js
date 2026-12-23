/* SeventhSlide web remote.
 *
 * Left rail (Service + Library), centre controller (and a stack's Preview beside what is
 * live), click-to-select / double-click-to-go-live. A remote for playback: choosing and editing services, the library, outputs and
 * settings stay on the console.
 *
 * This module starts the page and redraws it from what the server sends. Each part of the
 * page is a module beside it; connection.js talks to the server, and state.js holds what
 * the page knows.
 */

import { startConnection } from './connection.js';
import { wirePanels } from './panels.js';
import {
  controllerKeydown, renderAdvance, renderLive, resetFollow, wireController,
} from './controller.js';
import { wireStacks } from './stacks.js';
import { wirePreview } from './preview.js';
import { patchServiceChrome, renderService } from './service.js';
import { loadLibraryIfEmpty, renderLibTabs, wireLibrary } from './library.js';
import { wireBible } from './bible.js';
import { menuKeydown, wireMenus } from './menus.js';
import { listKeydown } from './gestures.js';

function renderAll() {
  renderService();
  renderLive();
  renderAdvance();
}

/* Redraw what reads the sections a patch brought. */
function renderPatched(keys) {
  const any = (...sections) => sections.some((s) => keys.includes(s));
  if (any('rundown', 'stacks')) renderService();
  else if (any('program')) patchServiceChrome();
  // All but the rundown show in the controller.
  if (keys.some((key) => key !== 'rundown')) renderLive();
  if (any('autoAdvance', 'stacks', 'program')) renderAdvance();
}

wireMenus();
wireController();
wirePreview();
wireStacks();
wireLibrary();
wireBible();
wirePanels();

window.addEventListener('keydown', (e) => {
  if (menuKeydown(e)) return;
  if (listKeydown(e)) return;
  if (e.target.matches('input, select, textarea')) return;
  controllerKeydown(e);
});

renderLibTabs();
startConnection({
  snapshot() {
    resetFollow();
    renderAll();
  },
  patch: renderPatched,
  refused: renderLive,
  signedIn: loadLibraryIfEmpty,
});
