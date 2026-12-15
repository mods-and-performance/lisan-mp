// Shared phone navigation: NUI maps PS5/Xbox pad to Arrow keys, Enter (Cross), Escape (Circle).
// Every app registers where focus lives; one handler drives lists, grids and header buttons.

var focusList = null;
var focusIndex = -1;
var phoneFocusMode = 'list'; // list | grid
var phoneGridCols = 3;

const phoneFocusResolvers = {};

function registerPhoneFocus(view, resolver) {
  phoneFocusResolvers[view] = resolver;
}

function barFocusables(viewEl) {
  if (!viewEl) return [];
  const out = [];
  const bars = [
    ...viewEl.querySelectorAll('.thread-panel:not(.hidden) > header.bar'),
    ...viewEl.querySelectorAll(':scope > header.bar'),
  ];
  for (const bar of bars) {
    for (const b of bar.querySelectorAll('button')) {
      if (!b.disabled) out.push(b);
    }
  }
  return out;
}

function focusListRow(li) {
  const items = phoneFocusItems();
  const i = items.indexOf(li);
  focusIndex = i >= 0 ? i : 0;
  refreshListFocus();
}

function listFocusables(root) {
  if (!root) return [];
  if (root.classList.contains('app-grid')) {
    phoneFocusMode = 'grid';
    return [...root.querySelectorAll('.app')];
  }
  phoneFocusMode = 'list';
  const rows = [...root.querySelectorAll('li[data-idx]')];
  return rows.filter(li => !li.classList.contains('static') || li.onclick);
}

function phoneFocusItems() {
  const view = document.querySelector('.view.active');
  const bar = barFocusables(view);
  const list = listFocusables(focusList);
  return bar.length && focusList && !focusList.classList.contains('app-grid') ? bar.concat(list) : list.length ? list : bar;
}

function refreshListFocus() {
  const items = phoneFocusItems();
  document.querySelectorAll('.nav-focus').forEach(el => el.classList.remove('nav-focus'));
  items.forEach((el, i) => {
    const on = i === focusIndex;
    el.classList.toggle('selected', on && el.tagName === 'LI');
    el.classList.toggle('nav-focus', on);
  });
  const cur = items[focusIndex];
  if (cur) cur.scrollIntoView({ block: 'nearest', inline: 'nearest' });
  return items;
}

function activateFocusItem() {
  const items = phoneFocusItems();
  if (focusIndex < 0 && items.length) focusIndex = 0;
  const el = items[focusIndex];
  if (el) el.click();
}

function bindFocusListForView(name) {
  // A delayed response from a background app must not take over the controller.
  if (!document.getElementById('view-' + name)?.classList.contains('active')) return;
  focusIndex = -1;
  const resolver = phoneFocusResolvers[name];
  focusList = resolver ? resolver() : null;
  refreshListFocus();
}

function phoneNavMove(dx, dy) {
  const items = phoneFocusItems();
  if (!items.length) return;
  if (focusIndex < 0) focusIndex = 0;
  else if (phoneFocusMode === 'grid') {
    const col = focusIndex % phoneGridCols;
    const row = Math.floor(focusIndex / phoneGridCols);
    if (dx < 0 && col > 0) focusIndex -= 1;
    else if (dx > 0 && col < phoneGridCols - 1 && focusIndex + 1 < items.length) focusIndex += 1;
    else if (dy < 0 && row > 0) focusIndex -= phoneGridCols;
    else if (dy > 0 && focusIndex + phoneGridCols < items.length) focusIndex += phoneGridCols;
  } else {
    const step = dy !== 0 ? dy : dx;
    focusIndex = Math.max(0, Math.min(items.length - 1, focusIndex + (step || (dy > 0 || dx > 0 ? 1 : -1))));
  }
  refreshListFocus();
}

function phoneNavListKeys(active, inField, oskVisible) {
  return focusList && !inField && !oskVisible && !isTextField(active);
}

function phoneNavHandleArrows(e, active, inField, oskVisible) {
  if (!phoneNavListKeys(active, inField, oskVisible)) return false;
  const arrow =
    e.key === 'ArrowDown' || e.key === 'ArrowUp' || e.key === 'ArrowLeft' || e.key === 'ArrowRight';
  if (!arrow) return false;
  e.preventDefault();
  const dx = e.key === 'ArrowLeft' ? -1 : e.key === 'ArrowRight' ? 1 : 0;
  const dy = e.key === 'ArrowUp' ? -1 : e.key === 'ArrowDown' ? 1 : 0;
  phoneNavMove(dx, dy);
  return true;
}

function phoneNavHandleEnter(e, active, inField, oskVisible) {
  if (e.key !== 'Enter' && e.key !== 'NumpadEnter') return false;
  if (!phoneNavListKeys(active, inField, oskVisible)) return false;
  if (isTextField(active)) return false;
  const items = phoneFocusItems();
  if (!items.length) return false;
  e.preventDefault();
  activateFocusItem();
  return true;
}