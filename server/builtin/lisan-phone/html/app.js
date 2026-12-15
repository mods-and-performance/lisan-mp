const RES = typeof GetParentResourceName === 'function' ? GetParentResourceName() : 'lisan-phone';

const phone = document.getElementById('phone');
const toastEl = document.getElementById('toast');
let toastTimer;
let currentPeer = null;
let seq = 0;
let focusList = null;
let focusIndex = -1;
let oskShift = false;
let oskKeyIndex = -1;
let threadTitleName = '';

const post = (name, data = {}) =>
  fetch(`https://${RES}/${name}`, {
    method: 'POST',
    headers: { 'Content-Type': 'application/json; charset=UTF-8' },
    body: JSON.stringify(data),
  }).then(r => r.json().catch(() => ({})));

function showToast(text, ms = 3500) {
  toastEl.textContent = text;
  toastEl.classList.remove('hidden');
  clearTimeout(toastTimer);
  toastTimer = setTimeout(() => toastEl.classList.add('hidden'), ms);
}

function rpc(method, args = {}) {
  const id = `r${++seq}-${Date.now()}`;
  return post('rpc', { id, method, args });
}

function setView(name) {
  document.querySelectorAll('.view').forEach(v => v.classList.remove('active'));
  const el = document.getElementById(`view-${name}`);
  if (el) el.classList.add('active');
  bindFocusListForView(name);
}

function bindFocusListForView(name) {
  focusIndex = -1;
  if (name === 'messages') {
    const picker = document.getElementById('picker-panel');
    const thread = document.getElementById('thread-panel');
    if (!picker.classList.contains('hidden')) focusList = document.getElementById('online-msg');
    else if (!thread.classList.contains('hidden')) focusList = null;
    else focusList = document.getElementById('threads');
  } else if (name === 'contacts') {
    focusList = document.getElementById('online-contacts');
  } else if (name === 'services') {
    focusList = document.getElementById('service-list');
  } else if (name === 'homes') {
    const panel = document.getElementById('home-panel');
    focusList = document.getElementById(panel.classList.contains('hidden') ? 'homes-list' : 'home-actions');
  } else {
    focusList = null;
  }
  refreshListFocus();
}

function refreshListFocus() {
  if (!focusList) return;
  const items = focusList.querySelectorAll('li[data-idx]');
  items.forEach((el, i) => el.classList.toggle('selected', i === focusIndex));
  if (focusIndex >= 0 && items[focusIndex]) items[focusIndex].scrollIntoView({ block: 'nearest' });
}

function activateFocusItem() {
  if (!focusList || focusIndex < 0) return;
  const el = focusList.querySelector(`li[data-idx="${focusIndex}"]`);
  if (el) el.click();
}

function isTextField(el) {
  return el && /^(INPUT|TEXTAREA)$/.test(el.tagName);
}

function composeInput() {
  return document.getElementById('send-body');
}

function focusCompose() {
  const el = composeInput();
  if (el) el.focus();
}

function resizeComposeField() {
  const el = composeInput();
  if (!el) return;
  el.style.height = 'auto';
  const lineH = parseFloat(getComputedStyle(el).lineHeight) || 20;
  const maxH = lineH * 3 + 16;
  el.style.height = `${Math.min(el.scrollHeight, maxH)}px`;
}

function insertCompose(text) {
  const el = composeInput();
  if (!el) return;
  const start = el.selectionStart ?? el.value.length;
  const end = el.selectionEnd ?? start;
  const next = el.value.slice(0, start) + text + el.value.slice(end);
  if (next.length > Number(el.maxLength || 512)) return;
  el.value = next;
  const caret = start + text.length;
  el.setSelectionRange(caret, caret);
  resizeComposeField();
  el.focus();
}

function backspaceCompose() {
  const el = composeInput();
  if (!el) return;
  const start = el.selectionStart ?? el.value.length;
  const end = el.selectionEnd ?? start;
  if (start === end && start > 0) {
    el.value = el.value.slice(0, start - 1) + el.value.slice(end);
    el.setSelectionRange(start - 1, start - 1);
  } else if (start !== end) {
    el.value = el.value.slice(0, start) + el.value.slice(end);
    el.setSelectionRange(start, start);
  }
  resizeComposeField();
  el.focus();
}

function oskKeys() {
  const osk = document.getElementById('send-osk');
  if (!osk || osk.classList.contains('hidden')) return [];
  return [...osk.querySelectorAll('.osk-key')];
}

function refreshOskFocus() {
  oskKeys().forEach((el, i) => el.classList.toggle('osk-focus', i === oskKeyIndex));
  const focused = oskKeys()[oskKeyIndex];
  if (focused) focused.scrollIntoView({ block: 'nearest', inline: 'nearest' });
}

function activateOskKey() {
  const el = oskKeys()[oskKeyIndex];
  if (el) el.click();
}

function moveOskFocus(dx, dy) {
  const keys = oskKeys();
  if (!keys.length) return false;
  if (oskKeyIndex < 0) {
    oskKeyIndex = 0;
    refreshOskFocus();
    return true;
  }
  const rects = keys.map(k => k.getBoundingClientRect());
  const cur = rects[oskKeyIndex];
  const cx = cur.left + cur.width / 2;
  const cy = cur.top + cur.height / 2;
  let best = -1;
  let bestScore = Infinity;
  for (let i = 0; i < keys.length; i++) {
    if (i === oskKeyIndex) continue;
    const r = rects[i];
    const kx = r.left + r.width / 2;
    const ky = r.top + r.height / 2;
    const ox = kx - cx;
    const oy = ky - cy;
    if (dx < 0 && ox >= -4) continue;
    if (dx > 0 && ox <= 4) continue;
    if (dy < 0 && oy >= -4) continue;
    if (dy > 0 && oy <= 4) continue;
    const score = Math.hypot(ox - dx * 200, oy - dy * 200);
    if (score < bestScore) {
      bestScore = score;
      best = i;
    }
  }
  if (best < 0) return false;
  oskKeyIndex = best;
  refreshOskFocus();
  return true;
}

function isThreadOpen() {
  const p = document.getElementById('thread-panel');
  return p && !p.classList.contains('hidden');
}

function isOskVisible() {
  const osk = document.getElementById('send-osk');
  return isThreadOpen() && osk && !osk.classList.contains('hidden');
}

function handleOskArrowKey(e) {
  const active = document.activeElement;
  const inField = isTextField(active);
  if (!isOskVisible()) return false;
  const arrow = e.key === 'ArrowDown' || e.key === 'ArrowUp' || e.key === 'ArrowLeft' || e.key === 'ArrowRight';
  if (!arrow && e.key !== 'Enter') return false;
  if (inField) {
    if (!arrow) return false;
    active.blur();
    oskKeyIndex = 0;
  } else if (e.key === 'Enter' && oskKeyIndex < 0) {
    oskKeyIndex = 0;
  }
  e.preventDefault();
  if (e.key === 'ArrowDown') moveOskFocus(0, 1);
  else if (e.key === 'ArrowUp') moveOskFocus(0, -1);
  else if (e.key === 'ArrowLeft') moveOskFocus(-1, 0);
  else if (e.key === 'ArrowRight') moveOskFocus(1, 0);
  else if (e.key === 'Enter') activateOskKey();
  return true;
}

function toggleOskShift() {
  oskShift = !oskShift;
  const osk = document.getElementById('send-osk');
  if (!osk) return;
  osk.querySelectorAll('.osk-key[data-letter]').forEach(btn => {
    const base = btn.dataset.letter;
    btn.textContent = oskShift ? base.toUpperCase() : base;
  });
  const sh = osk.querySelector('[data-osk="shift"]');
  if (sh) sh.classList.toggle('osk-shift-on', oskShift);
}

function bindComposeOsk() {
  const osk = document.getElementById('send-osk');
  if (!osk || osk.dataset.ready) return;
  osk.dataset.ready = '1';
  const rows = ['qwertyuiop', 'asdfghjkl', 'zxcvbnm'];
  for (const row of rows) {
    const line = document.createElement('div');
    line.className = 'osk-row';
    for (const ch of row) {
      const b = document.createElement('button');
      b.type = 'button';
      b.className = 'osk-key';
      b.dataset.letter = ch;
      b.textContent = ch;
      b.addEventListener('click', () => {
        insertCompose(oskShift ? ch.toUpperCase() : ch);
        if (oskShift) toggleOskShift();
      });
      line.appendChild(b);
    }
    osk.appendChild(line);
  }
  const line = document.createElement('div');
  line.className = 'osk-row';
  const shift = document.createElement('button');
  shift.type = 'button';
  shift.className = 'osk-key osk-fn';
  shift.dataset.osk = 'shift';
  shift.textContent = '⇧';
  shift.addEventListener('click', () => toggleOskShift());
  line.appendChild(shift);
  const space = document.createElement('button');
  space.type = 'button';
  space.className = 'osk-key osk-wide';
  space.dataset.osk = 'space';
  space.textContent = 'space';
  space.addEventListener('click', () => insertCompose(' '));
  line.appendChild(space);
  const back = document.createElement('button');
  back.type = 'button';
  back.className = 'osk-key osk-fn';
  back.dataset.osk = 'back';
  back.textContent = '⌫';
  back.addEventListener('click', () => backspaceCompose());
  line.appendChild(back);
  const send = document.createElement('button');
  send.type = 'button';
  send.className = 'osk-key osk-send';
  send.dataset.osk = 'send';
  send.textContent = 'send';
  send.addEventListener('click', () => document.getElementById('send-form').requestSubmit());
  line.appendChild(send);
  osk.appendChild(line);
}

function setComposeOsk(on) {
  const osk = document.getElementById('send-osk');
  if (!osk) return;
  bindComposeOsk();
  osk.classList.toggle('hidden', !on);
  if (!on) {
    oskKeyIndex = -1;
    oskShift = false;
    refreshOskFocus();
  }
}

function formatMsgTime(at) {
  if (!at) return '';
  const d = new Date(at.includes('T') ? at : `${at.replace(' ', 'T')}Z`);
  if (Number.isNaN(d.getTime())) return String(at).slice(11, 16) || '';
  const h = d.getHours();
  const m = d.getMinutes().toString().padStart(2, '0');
  const hr = h % 12 || 12;
  const ampm = h < 12 ? 'AM' : 'PM';
  return `${hr}:${m} ${ampm}`;
}

function renderChatMessages(msgs) {
  const ul = document.getElementById('messages');
  const empty = document.getElementById('messages-empty');
  ul.innerHTML = '';
  if (!msgs.length) {
    empty.classList.remove('hidden');
    return;
  }
  empty.classList.add('hidden');
  for (const m of msgs) {
    const li = document.createElement('li');
    li.className = `msg-row ${m.mine ? 'mine' : 'theirs'}`;
    const bubble = document.createElement('div');
    bubble.className = 'bubble';
    bubble.textContent = m.body;
    const time = document.createElement('time');
    time.className = 'msg-time';
    time.dateTime = m.at || '';
    time.textContent = formatMsgTime(m.at);
    li.appendChild(bubble);
    li.appendChild(time);
    ul.appendChild(li);
  }
  requestAnimationFrame(() => { ul.scrollTop = ul.scrollHeight; });
}

function closeThreadPanel() {
  document.getElementById('thread-panel').classList.add('hidden');
  setComposeOsk(false);
  currentPeer = null;
  const el = composeInput();
  if (el) {
    el.value = '';
    resizeComposeField();
  }
  loadThreads();
}

function formatMoney(n) {
  const v = Number(n);
  if (!Number.isFinite(v)) return '—';
  return v.toLocaleString('en-US');
}

async function fetchOnlinePlayers() {
  const res = await rpc('players.online');
  if (!res.ok) return { players: [], error: res.error };
  return { players: res.data.players || [] };
}

function renderOnlineRow(p, idx, actions) {
  const li = document.createElement('li');
  li.className = 'static online-row';
  li.dataset.idx = String(idx);
  li.innerHTML = `<div class="online-main"><strong>${p.name}</strong>
    <small style="color:var(--muted)">#${p.id}</small></div>
    <div class="btn-row">${actions}</div>`;
  return li;
}

async function loadBank() {
  const res = await rpc('bank.balances');
  const box = document.getElementById('balances');
  box.innerHTML = '';
  if (!res.ok) {
    box.textContent = res.error || 'Could not load balances';
    return;
  }
  const w = res.data.wallets || {};
  for (const key of ['cash', 'bank', 'dirty']) {
    const div = document.createElement('div');
    div.className = 'balance';
    div.innerHTML = `<span>${key}</span><strong>$${formatMoney(w[key])}</strong>`;
    box.appendChild(div);
  }
  const hist = await rpc('bank.history');
  const list = document.getElementById('ledger');
  list.innerHTML = '';
  if (!hist.ok) return;
  for (const row of hist.data.entries || []) {
    const li = document.createElement('li');
    li.className = 'static';
    const sign = row.amount >= 0 ? '+' : '';
    const cls = row.amount >= 0 ? 'pos' : 'neg';
    li.innerHTML = `<div><span class="ledger-amount ${cls}">${sign}${formatMoney(row.amount)}</span>
      <small style="color:var(--muted);display:block;margin-top:4px">${row.reason || ''}</small></div>`;
    list.appendChild(li);
  }
}

async function loadThreads() {
  const res = await rpc('messages.threads');
  const ul = document.getElementById('threads');
  ul.innerHTML = '';
  document.getElementById('thread-panel').classList.add('hidden');
  document.getElementById('picker-panel').classList.add('hidden');
  bindFocusListForView('messages');
  if (!res.ok) {
    ul.innerHTML = `<li class="static">${res.error}</li>`;
    return;
  }
  const threads = res.data.threads || [];
  threads.forEach((t, i) => {
    const li = document.createElement('li');
    li.dataset.idx = String(i);
    li.textContent = t.name || t.peer;
    li.addEventListener('click', () => openThread(t.peer, t.name));
    ul.appendChild(li);
  });
}

async function openOnlinePicker() {
  document.getElementById('thread-panel').classList.add('hidden');
  document.getElementById('picker-panel').classList.remove('hidden');
  const ul = document.getElementById('online-msg');
  ul.innerHTML = '';
  const { players, error } = await fetchOnlinePlayers();
  if (error) {
    ul.innerHTML = `<li class="static">${error}</li>`;
    bindFocusListForView('messages');
    return;
  }
  if (!players.length) {
    ul.innerHTML = '<li class="static">No one else online</li>';
    bindFocusListForView('messages');
    return;
  }
  players.forEach((p, i) => {
    const li = renderOnlineRow(
      p,
      i,
      `<button type="button" class="primary compact action">Message</button>`,
    );
    li.querySelector('button').addEventListener('click', e => {
      e.stopPropagation();
      document.getElementById('picker-panel').classList.add('hidden');
      openThread(p.peer, p.name);
    });
    li.addEventListener('click', () => {
      document.getElementById('picker-panel').classList.add('hidden');
      openThread(p.peer, p.name);
    });
    ul.appendChild(li);
  });
  bindFocusListForView('messages');
}

async function openThread(peer, name) {
  currentPeer = peer;
  document.getElementById('picker-panel').classList.add('hidden');
  threadTitleName = name || peer;
  document.getElementById('thread-title').textContent = threadTitleName;
  document.getElementById('thread-panel').classList.remove('hidden');
  renderChatMessages([]);
  bindFocusListForView('messages');
  setComposeOsk(true);
  oskKeyIndex = -1;
  refreshOskFocus();
  focusCompose();
  const res = await rpc('messages.thread', { peer });
  if (!res.ok) {
    renderChatMessages([]);
    return;
  }
  if (res.data.name) {
    threadTitleName = res.data.name;
    document.getElementById('thread-title').textContent = threadTitleName;
  }
  renderChatMessages(res.data.messages || []);
  focusCompose();
}

async function loadOnlineContacts() {
  const ul = document.getElementById('online-contacts');
  ul.innerHTML = '';
  const { players, error } = await fetchOnlinePlayers();
  if (error) {
    ul.innerHTML = `<li class="static">${error}</li>`;
    return;
  }
  if (!players.length) {
    ul.innerHTML = '<li class="static">No one else online</li>';
    return;
  }
  players.forEach((p, i) => {
    const li = renderOnlineRow(
      p,
      i,
      `<button type="button" class="primary compact action" data-act="msg">Message</button>
       <button type="button" class="secondary compact action" data-act="add">Add</button>`,
    );
    li.querySelector('[data-act="msg"]').addEventListener('click', e => {
      e.stopPropagation();
      setView('messages');
      openThread(p.peer, p.name);
    });
    li.querySelector('[data-act="add"]').addEventListener('click', e => {
      e.stopPropagation();
      const form = document.getElementById('contact-form');
      form.elements.label.value = p.name;
      form.elements.to.value = String(p.id);
      form.elements.peer.value = p.peer;
      form.elements.label.focus();
      showToast(`Saving contact for ${p.name} — edit label and tap Save`);
    });
    ul.appendChild(li);
  });
}

async function loadContacts() {
  await loadOnlineContacts();
  const res = await rpc('contacts.list');
  const ul = document.getElementById('contacts');
  ul.innerHTML = '';
  if (!res.ok) {
    ul.innerHTML = `<li class="static">${res.error}</li>`;
    return;
  }
  const list = res.data.contacts || [];
  if (!list.length) {
    ul.innerHTML = '<li class="static">No saved contacts</li>';
    return;
  }
  list.forEach((c, i) => {
    const li = document.createElement('li');
    li.className = 'static';
    li.dataset.idx = String(i);
    li.innerHTML = `<div style="display:flex;justify-content:space-between;align-items:center;gap:8px">
      <div><strong>${c.label}</strong><br/><small style="color:var(--muted)">${c.name || c.peer}</small></div>
      <button type="button" class="danger action" data-peer="${c.peer}">Remove</button></div>`;
    li.querySelector('button').addEventListener('click', async e => {
      e.stopPropagation();
      await rpc('contacts.remove', { peer: c.peer });
      loadContacts();
    });
    ul.appendChild(li);
  });
}


// ---- Homes (lisan-property) ----------------------------------------------------------------------------------------
let homesTab = 'market';
let homeCurrent = null;
let homeConfirm = null;

function homesMsg(text, cls = '') {
  const el = document.getElementById('homes-msg');
  el.className = `hint ${cls}`;
  el.textContent = text || '';
}

function homeTag(p) {
  if (p.status === 'available') return { text: `$${formatMoney(p.price)}`, cls: '' };
  if (p.status === 'mine') return { text: p.mode === 'rent' ? 'renting' : p.mode === 'mortgage' ? 'mortgage' : 'yours', cls: 'mine' };
  if (p.status === 'key') return { text: 'key', cls: 'mine' };
  return { text: p.openHouse ? 'open house' : 'taken', cls: '' };
}

function el(tag, cls, text) {
  const e = document.createElement(tag);
  if (cls) e.className = cls;
  if (text !== undefined) e.textContent = text;
  return e;
}

async function loadHomes() {
  document.getElementById('home-panel').classList.add('hidden');
  document.getElementById('btn-homes-tab').textContent = homesTab === 'market' ? 'Mine' : 'Market';
  const ul = document.getElementById('homes-list');
  ul.innerHTML = '';
  const res = await rpc(homesTab === 'market' ? 'homes.list' : 'homes.mine');
  if (!res.ok) {
    homesMsg(res.error || 'Could not load homes', 'err');
    bindFocusListForView('homes');
    return;
  }
  const list = res.data.properties || [];
  if (!list.length) ul.appendChild(el('li', 'static', homesTab === 'market' ? 'Nothing listed' : 'You have no homes yet'));
  list.forEach((p, i) => {
    const li = el('li');
    li.dataset.idx = String(i);
    const row = el('div', 'home-row');
    const left = el('div');
    left.appendChild(el('strong', '', p.name));
    left.appendChild(el('small', '', `${p.area} · ${p.kind}`));
    const t = homeTag(p);
    row.appendChild(left);
    row.appendChild(el('span', `home-tag ${t.cls}`, t.text));
    li.appendChild(row);
    li.addEventListener('click', () => openHome(p));
    ul.appendChild(li);
  });
  bindFocusListForView('homes');
}

function homeActions(p) {
  const acts = [];
  const call = (label, method, args = {}, confirm) => acts.push({ label, method, args: { id: p.id, ...args }, confirm });
  if (p.status === 'available') {
    call(`Buy for $${formatMoney(p.price)}`, 'homes.buy', {}, true);
    if (p.rent > 0) call(`Rent for $${formatMoney(p.rent)} a week`, 'homes.rent', {}, true);
    call(`Mortgage: $${formatMoney(p.mortgageDown)} down`, 'homes.mortgage', {}, true);
  } else if (p.status === 'mine' || p.status === 'key') {
    call(p.locked ? 'Unlock' : 'Lock', 'homes.lock', { locked: !p.locked });
    if (p.status === 'mine') {
      call(p.openHouse ? 'End open house' : 'Open house', 'homes.openhouse', { on: !p.openHouse });
      call(p.crewAccess ? 'Crew access: off' : 'Crew access: on', 'homes.crew', { on: !p.crewAccess });
      acts.push({ label: 'Give a key…', pick: true });
      for (const k of p.keys || []) call(`Take key from ${k.name}`, 'homes.key.remove', { account: k.account });
      if (p.mode === 'rent') call('End tenancy', 'homes.endrent', {}, true);
      else call(`Sell back for $${formatMoney(p.sellback)}`, 'homes.sell', {}, true);
    }
  } else {
    call('Ring the doorbell', 'homes.ring');
  }
  return acts;
}

function renderHomeInfo(p) {
  const box = document.getElementById('home-info');
  box.innerHTML = '';
  const line = text => box.appendChild(el('p', '', text));
  line(`${p.area} · ${p.kind} · ${p.storageSlots} storage slots · ${p.maxKeys} spare keys`);
  line(`Price $${formatMoney(p.price)} · rent $${formatMoney(p.rent)} a week`);
  if (p.owner) line(`Owner: ${p.owner}${p.locked ? ' · locked' : ' · unlocked'}`);
  if (p.mode === 'mortgage') line(`Owed $${formatMoney(p.remaining)} · $${formatMoney(p.instalment)} a week`);
  if (p.missed) line(`Missed payments: ${p.missed}`);
  if (p.safe) line(`Safe: $${formatMoney(p.safe.clean)} clean · $${formatMoney(p.safe.dirty)} dirty`);
  if (!p.doorKnown) line('Door not surveyed yet: /property enter works from anywhere.');
}

function renderHomeActions(p, acts) {
  const ul = document.getElementById('home-actions');
  ul.innerHTML = '';
  acts.forEach((a, i) => {
    const li = el('li', '', homeConfirm === i ? `Press again: ${a.label}` : a.label);
    li.dataset.idx = String(i);
    li.addEventListener('click', () => runHomeAction(p, acts, i));
    ul.appendChild(li);
  });
  bindFocusListForView('homes');
}

function openHome(p) {
  homeCurrent = p;
  homeConfirm = null;
  homesMsg('');
  document.getElementById('home-title').textContent = p.name;
  document.getElementById('home-panel').classList.remove('hidden');
  renderHomeInfo(p);
  renderHomeActions(p, homeActions(p));
}

async function pickKeyHolder(p) {
  const ul = document.getElementById('home-actions');
  ul.innerHTML = '';
  const { players, error } = await fetchOnlinePlayers();
  if (error || !players.length) {
    ul.appendChild(el('li', 'static', error || 'No one else online'));
    return;
  }
  players.forEach((pl, i) => {
    const li = el('li', '', `Give a key to ${pl.name} (#${pl.id})`);
    li.dataset.idx = String(i);
    li.addEventListener('click', async () => {
      const res = await rpc('homes.key.give', { id: p.id, to: pl.id });
      homesMsg(res.ok ? `Key given to ${pl.name}` : res.error, res.ok ? 'ok' : 'err');
      refreshHome(p.id);
    });
    ul.appendChild(li);
  });
  bindFocusListForView('homes');
}

async function refreshHome(id) {
  const res = await rpc(homesTab === 'market' ? 'homes.list' : 'homes.mine');
  const p = res.ok && (res.data.properties || []).find(x => x.id === id);
  if (p) openHome(p);
  else {
    homesTab = 'mine';
    loadHomes();
  }
}

async function runHomeAction(p, acts, i) {
  const a = acts[i];
  if (a.pick) return pickKeyHolder(p);
  if (a.confirm && homeConfirm !== i) {
    homeConfirm = i;
    renderHomeActions(p, acts);
    focusIndex = i;
    refreshListFocus();
    return;
  }
  homeConfirm = null;
  homesMsg('Working…');
  const res = await rpc(a.method, a.args);
  if (!res.ok) {
    homesMsg(res.error || 'Failed', 'err');
    renderHomeActions(p, acts);
    return;
  }
  const d = res.data || {};
  homesMsg(d.payout !== undefined ? `Sold: $${formatMoney(d.payout)} to your bank` : 'Done', 'ok');
  if (a.method === 'homes.buy' || a.method === 'homes.rent' || a.method === 'homes.mortgage') homesTab = 'mine';
  if (a.method === 'homes.sell' || a.method === 'homes.endrent') {
    loadHomes();
    return;
  }
  refreshHome(p.id);
}

function closeHomePanel() {
  document.getElementById('home-panel').classList.add('hidden');
  homeCurrent = null;
  homeConfirm = null;
  bindFocusListForView('homes');
}

document.getElementById('home-back').addEventListener('click', () => closeHomePanel());
document.getElementById('btn-homes-tab').addEventListener('click', () => {
  homesTab = homesTab === 'market' ? 'mine' : 'market';
  homesMsg('');
  loadHomes();
});

async function services(action = 'list', id) {
  const list = document.getElementById('service-list');
  const status = document.getElementById('service-status');
  list.replaceChildren();
  status.textContent = 'Contacting dispatch...';
  const res = await rpc('services', { action, id });
  status.textContent = res.ok ? res.data.message || 'Select a service or take a call.' : res.error;
  if (!res.ok) return;
  function add(label, method, callId) {
    const li = document.createElement('li');
    li.dataset.idx = list.children.length;
    li.textContent = label;
    li.onclick = () => services(method, callId);
    list.appendChild(li);
  }
  add('911 - Medical', 'ems');
  add('911 - Police', 'police');
  add('Taxi - $25 + $0.40/m, max $450', 'taxi');
  add('Tow my car', 'tow');
  add('Cancel my request', 'cancel');
  add('Refresh callouts', 'list');
  for (const row of Object.values(res.data.rows || {})) add('Take ' + row.label, 'take', row.id);
  if (document.getElementById('view-services').classList.contains('active')) bindFocusListForView('services');
}

document.querySelectorAll('.app').forEach(btn => {
  btn.addEventListener('click', () => {
    const app = btn.dataset.app;
    setView(app);
    if (app === 'bank') loadBank();
    if (app === 'messages') loadThreads();
    if (app === 'contacts') loadContacts();
    if (app === 'homes') loadHomes();
    if (app === 'services') services();
  });
});

document.querySelectorAll('[data-back]').forEach(b => b.addEventListener('click', () => setView('home')));
document.getElementById('thread-back').addEventListener('click', () => closeThreadPanel());
document.getElementById('btn-new-msg').addEventListener('click', () => openOnlinePicker());
document.getElementById('picker-back').addEventListener('click', () => {
  document.getElementById('picker-panel').classList.add('hidden');
  bindFocusListForView('messages');
});

document.getElementById('transfer-form').addEventListener('submit', async e => {
  e.preventDefault();
  const fd = new FormData(e.target);
  const msg = document.getElementById('transfer-msg');
  msg.className = 'hint';
  const res = await rpc('bank.transfer', { to: fd.get('to'), amount: fd.get('amount') });
  if (!res.ok) {
    msg.textContent = res.error || 'Transfer failed';
    msg.classList.add('err');
    return;
  }
  msg.textContent = `Sent. Balance: $${formatMoney(res.data.balance)}`;
  msg.classList.add('ok');
  e.target.reset();
  loadBank();
});

document.getElementById('send-form').addEventListener('submit', async e => {
  e.preventDefault();
  if (!currentPeer) return;
  const body = document.getElementById('send-body').value.trim();
  if (!body) return;
  const res = await rpc('messages.send', { peer: currentPeer, body });
  if (!res.ok) {
    showToast(res.error || 'Send failed');
    return;
  }
  const el = composeInput();
  if (el) {
    el.value = '';
    resizeComposeField();
  }
  openThread(currentPeer, threadTitleName);
});

const sendBodyEl = document.getElementById('send-body');
if (sendBodyEl) {
  sendBodyEl.addEventListener('input', resizeComposeField);
  sendBodyEl.addEventListener('keydown', e => {
    if (e.key === 'Enter' && !e.shiftKey) {
      e.preventDefault();
      document.getElementById('send-form').requestSubmit();
    }
  });
}

document.getElementById('contact-form').addEventListener('submit', async e => {
  e.preventDefault();
  const fd = new FormData(e.target);
  const msg = document.getElementById('contact-msg');
  msg.className = 'hint';
  const args = { label: fd.get('label'), to: fd.get('to') };
  const peer = (fd.get('peer') || '').toString().trim();
  if (peer) args.peer = peer;
  const res = await rpc('contacts.add', args);
  if (!res.ok) {
    msg.textContent = res.error || 'Could not save';
    msg.classList.add('err');
    return;
  }
  msg.textContent = 'Saved';
  msg.classList.add('ok');
  e.target.reset();
  e.target.elements.peer.value = '';
  loadContacts();
});

function updateClock() {
  const d = new Date();
  const h = d.getHours().toString().padStart(2, '0');
  const m = d.getMinutes().toString().padStart(2, '0');
  document.getElementById('clock').textContent = `${h}:${m}`;
}
setInterval(updateClock, 15000);
updateClock();

window.addEventListener('message', e => {
  const d = e.data || {};
  if (d.action === 'visibility') {
    phone.classList.toggle('open', !!d.open);
    phone.classList.toggle('hidden', !d.open);
    phone.setAttribute('aria-hidden', d.open ? 'false' : 'true');
    if (d.open) setView('home');
  }
  if (d.action === 'notify' && d.note) {
    const n = d.note;
    if (n.kind === 'message') {
      showToast(`Message from ${n.from}: ${n.preview || ''}`);
    }
    if (n.kind === 'doorbell') {
      showToast(`${n.from} rings at ${n.title}`);
    }
    if (n.kind === 'property') {
      showToast(`${n.title}: ${n.body || ''}`);
    }
  }
});

document.addEventListener('keydown', e => {
  if (!phone.classList.contains('open')) return;
  if (e.key === 'Escape') {
    e.preventDefault();
    if (isOskVisible()) {
      setComposeOsk(false);
      return;
    }
    if (isThreadOpen()) {
      closeThreadPanel();
      return;
    }
    if (!document.getElementById('home-panel').classList.contains('hidden')) {
      closeHomePanel();
      return;
    }
    const picker = document.getElementById('picker-panel');
    if (picker && !picker.classList.contains('hidden')) {
      picker.classList.add('hidden');
      bindFocusListForView('messages');
      return;
    }
    post('close', {});
    return;
  }
  const active = document.activeElement;
  const inField = isTextField(active);
  if (handleOskArrowKey(e)) return;
  const listKeys = focusList && !inField && !isOskVisible();
  if (listKeys && (e.key === 'ArrowDown' || e.key === 'ArrowUp')) {
    const items = focusList.querySelectorAll('li[data-idx]');
    if (!items.length) return;
    e.preventDefault();
    if (e.key === 'ArrowDown') focusIndex = Math.min(items.length - 1, focusIndex + 1);
    else focusIndex = Math.max(0, focusIndex <= 0 ? 0 : focusIndex - 1);
    if (focusIndex < 0) focusIndex = 0;
    refreshListFocus();
  }
  if (e.key === 'Enter' && listKeys && focusList && !focusList.contains(active)) {
    const items = focusList.querySelectorAll('li[data-idx]');
    if (items.length) {
      e.preventDefault();
      if (focusIndex < 0) focusIndex = 0;
      activateFocusItem();
    }
  }
});

bindComposeOsk();