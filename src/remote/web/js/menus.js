// Pop-up menus, as the app's AppMenu: each hangs off the button that opens
// it, one is open at a time, and Escape, a tap outside it or choosing one of
// its items closes it. A menu's items are role="menuitem"; anything else in
// it (a switch, a field) leaves it open.

// The menu open now, as { menu, button }.
let shown = null;

/* ``button`` opens and closes ``menu``; ``onOpen`` fills it first. */
export function wireMenu(button, menu, onOpen) {
  button.addEventListener('click', (e) => {
    e.stopPropagation();
    const open = menuOpen(menu);
    closeMenu();
    if (open) return;
    onOpen();
    menu.classList.add('open');
    button.classList.add('open');
    button.setAttribute('aria-expanded', 'true');
    shown = { menu, button };
  });
  // A choice closes it, after the item's own handler has run.
  menu.addEventListener('click', (e) => {
    if (e.target.closest('[role="menuitem"], [role="menuitemradio"]')) closeMenu();
  });
}

export function closeMenu() {
  if (!shown) return;
  const { menu, button } = shown;
  menu.classList.remove('open');
  button.classList.remove('open');
  button.setAttribute('aria-expanded', 'false');
  shown = null;
}

export function menuOpen(menu) {
  return shown?.menu === menu;
}

/* Escape closes the open menu and gives its button the focus back. Answers
   whether it did, so the key does nothing else. */
export function menuKeydown(e) {
  if (e.key !== 'Escape' || !shown) return false;
  const { button } = shown;
  closeMenu();
  button.focus();
  e.preventDefault();
  return true;
}

export function wireMenus() {
  document.addEventListener('click', (e) => {
    if (!shown) return;
    if (!shown.menu.contains(e.target) && !shown.button.contains(e.target)) closeMenu();
  });
}
