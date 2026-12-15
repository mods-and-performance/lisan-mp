const RES = typeof GetParentResourceName === 'function' ? GetParentResourceName() : 'lisan-phone';

const phone = document.getElementById('phone');
const toastEl = document.getElementById('toast');
let toastTimer;
let currentPeer = null;
let seq = 0;
let focusList = null;
let focusIndex = -1;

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
  el.focus();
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
      b.textContent = ch;
      b.addEventListener('click', () => insertCompose(ch));
      line.appendChild(b);
    }
    osk.appendChild(line);
  }
  const line = document.createElement('div');
  line.className = 'osk-row';
  const space = document.createElement('button');
  space.type = 'button';
  space.className = 'osk-key osk-wide';
  space.textContent = 'Space';
  space.addEventListener('click', () => insertCompose(' '));
  line.appendChild(space);
  const back = document.createElement('button');
  back.type = 'button';
  back.className = 'osk-key';
  back.textContent = '⌫';
  back.addEventListener('click', () => {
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
    el.focus();
  });
  line.appendChild(back);
  osk.appendChild(line);
}

function setComposeOsk(on) {
  const osk = document.getElementById('send-osk');
  if (!osk) return;
  bindComposeOsk();
  osk.classList.toggle('hidden', !on);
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
  document.getElementById('thread-title').textContent = name || peer;
  document.getElementById('thread-panel').classList.remove('hidden');
  bindFocusListForView('messages');
  setComposeOsk(true);
  focusCompose();
  const res = await rpc('messages.thread', { peer });
  const ul = document.getElementById('messages');
  ul.innerHTML = '';
  if (!res.ok) return;
  for (const m of res.data.messages || []) {
    const li = document.createElement('li');
    li.className = `bubble ${m.mine ? 'mine' : 'theirs'}`;
    li.textContent = m.body;
    ul.appendChild(li);
  }
  ul.scrollTop = ul.scrollHeight;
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

document.querySelectorAll('.app').forEach(btn => {
  btn.addEventListener('click', () => {
    const app = btn.dataset.app;
    setView(app);
    if (app === 'bank') loadBank();
    if (app === 'messages') loadThreads();
    if (app === 'contacts') loadContacts();
  });
});

document.querySelectorAll('[data-back]').forEach(b => b.addEventListener('click', () => setView('home')));
document.getElementById('thread-back').addEventListener('click', () => {
  document.getElementById('thread-panel').classList.add('hidden');
  setComposeOsk(false);
  loadThreads();
});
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
  document.getElementById('send-body').value = '';
  openThread(currentPeer, document.getElementById('thread-title').textContent);
});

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
  }
});

document.addEventListener('keydown', e => {
  if (!phone.classList.contains('open')) return;
  if (e.key === 'Escape') {
    e.preventDefault();
    post('close', {});
    return;
  }
  const active = document.activeElement;
  const inField = isTextField(active);
  const listKeys = focusList && !inField;
  if (listKeys && (e.key === 'ArrowDown' || e.key === 'ArrowUp')) {
    const items = focusList.querySelectorAll('li[data-idx]');
    if (!items.length) return;
    e.preventDefault();
    if (e.key === 'ArrowDown') focusIndex = Math.min(items.length - 1, focusIndex + 1);
    else focusIndex = Math.max(0, focusIndex <= 0 ? 0 : focusIndex - 1);
    if (focusIndex < 0) focusIndex = 0;
    refreshListFocus();
    // Do not focus() the list: that steals keys from inputs and blocks typing in WebView2.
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