/* SeventhSlide web remote: a remote for playback. Choosing and editing
 * services, and changing the library, the outputs or the settings, stay on
 * the console.
 *
 * This module starts the page and redraws it from what the server sends.
 */

import { startConnection } from './connection.js';
import { wirePanels } from './panels.js';
import {
  controllerKeydown, renderAdvance, renderLive, resetFollow, wireController,
} from './controller.js';
import { wireStacks } from './stacks.js';
import { wirePreview } from './preview.js';
import { renderService } from './service.js';
import { followLibrary, loadLibraryIfEmpty, renderLibTabs, wireLibrary } from './library.js';
import { wireBible } from './bible.js';
import { menuKeydown, wireMenus } from './menus.js';
import { listKeydown } from './gestures.js';

/* Redraw what reads the sections a patch brought. */
function renderPatched(keys) {
  const any = (...sections) => sections.some((s) => keys.includes(s));
  if (any('rundown', 'stacks')) renderService();
  // All but the rundown show in the controller.
  if (keys.some((key) => key !== 'rundown')) renderLive();
  if (any('autoAdvance', 'stacks', 'program')) renderAdvance();
  if (any('show')) followLibrary();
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
    renderService();
    renderLive();
    renderAdvance();
    followLibrary();
  },
  patch: renderPatched,
  refused: renderLive,
  signedIn: loadLibraryIfEmpty,
});
