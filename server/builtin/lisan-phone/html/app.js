const RES = typeof GetParentResourceName === 'function' ? GetParentResourceName() : 'lisan-phone';

const phone = document.getElementById('phone');
const toastEl = document.getElementById('toast');
let toastTimer;
let currentPeer = null;
let seq = 0;
let oskShift = false;
let oskKeyIndex = -1;
let threadTitleName = '';

const post = (name, data = {}) =>
  fetch(`https://${RES}/${name}`, {
    method: 'POST',
    headers: { 'Content-Type': 'application/json; charset=UTF-8' },
    body: JSON.stringify(data),
  }).then(r => r.json()).then(reply => {
    if (!reply || typeof reply.ok !== 'boolean') throw new Error('Invalid reply');
    return reply;
  }).catch(() => ({ ok: false, error: 'Phone connection lost. Refresh to try again.' }));

function showToast(text, ms = 3500) {
  toastEl.textContent = text;
  toastEl.classList.remove('hidden');
  clearTimeout(toastTimer);
  toastTimer = setTimeout(() => toastEl.classList.add('hidden'), ms);
}

let testProbe;
function rpc(method, args = {}) {
  const probe = testProbe;
  const id = `r${++seq}-${Date.now()}`;
  return post('rpc', { id, method, args }).then(reply => {
    // Empty Lua lists can arrive as JSON objects.
    const data = reply.data;
    if (reply.ok && (!data || typeof data !== 'object')) {
      if (probe) probe.failed = true;
      return { ok: false, error: 'Missing phone data. Refresh to try again.' };
    }
    if (reply.ok) {
      for (const key of ['players', 'threads', 'messages', 'contacts', 'entries', 'vehicles', 'garages', 'lot', 'properties', 'businesses']) {
        if (data[key]) data[key] = Object.values(data[key]);
      }
      for (const home of data.properties || []) home.keys = Object.values(home.keys || {});
      for (const biz of [...(data.businesses || []), ...(data.business ? [data.business] : [])]) {
        for (const key of ['staff', 'upgrades']) biz[key] = Object.values(biz[key] || {});
      }
    }
    if (probe) {
      probe.calls++;
      if (!reply.ok) probe.failed = true;
    }
    return reply;
  });
}

function setView(name) {
  if (name !== 'messages') {
    currentPeer = null;
    document.getElementById('thread-panel').classList.add('hidden');
    document.getElementById('picker-panel').classList.add('hidden');
    setComposeOsk(false);
  }
  if (name !== 'homes') document.getElementById('home-panel').classList.add('hidden');
  if (name !== 'business') document.getElementById('biz-panel').classList.add('hidden');
  document.querySelectorAll('.view').forEach(v => v.classList.remove('active'));
  const el = document.getElementById(`view-${name}`);
  if (el) el.classList.add('active');
  bindFocusListForView(name);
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
    renderAttachment(bubble, m.body);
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
  li.className = 'online-row';
  li.dataset.idx = String(idx);
  li.innerHTML = `<div class="online-main"><strong></strong>
    <small style="color:var(--muted)">#${p.id}</small></div>
    <div class="btn-row">${actions}</div>`;
  li.querySelector("strong").textContent = p.name;
  return li;
}

let bankXferTo = null;

function renderBankBalances(wallets, err) {
  const box = document.getElementById('balances');
  box.innerHTML = '';
  if (err) {
    box.textContent = err;
    return;
  }
  const w = wallets || {};
  for (const key of ['cash', 'bank', 'dirty']) {
    const div = document.createElement('div');
    div.className = 'balance';
    div.innerHTML = `<span>${key}</span><strong>$${formatMoney(w[key])}</strong>`;
    box.appendChild(div);
  }
}

function renderBankLedger(entries) {
  const list = document.getElementById('ledger');
  list.innerHTML = '';
  if (!entries.length) list.appendChild(el('li', 'static', 'No transactions yet'));
  for (const row of entries || []) {
    const li = document.createElement('li');
    li.className = 'static';
    const sign = row.amount >= 0 ? '+' : '';
    const cls = row.amount >= 0 ? 'pos' : 'neg';
    li.innerHTML = `<div><span class="ledger-amount ${cls}">${sign}${formatMoney(row.amount)}</span>
      <small style="color:var(--muted);display:block;margin-top:4px"></small></div>`;
    li.querySelector("small").textContent = row.reason || "";
    list.appendChild(li);
  }
}

async function loadBank() {
  bankXferTo = null;
  document.getElementById('bank-msg').textContent = '';
  const res = await rpc('bank.balances');
  renderBankBalances(res.ok ? res.data.wallets : null, res.ok ? '' : res.error || 'Could not load balances');
  const hist = await rpc('bank.history');
  if (!hist.ok) showToast(hist.error);
  renderBankLedger(hist.ok ? hist.data.entries : []);
  renderBankMenu();
}

function renderBankMenu() {
  const ul = document.getElementById('bank-list');
  ul.innerHTML = '';
  let i = 0;
  const row = (label, run) => {
    const li = el('li', '', label);
    li.dataset.idx = String(i++);
    li.addEventListener('click', run);
    ul.appendChild(li);
  };
  row('Refresh balances', () => loadBank());
  row('Transfer to someone online…', () => bankPickPayee());
  row('Recent activity (below)', () => {
    document.getElementById('ledger').scrollIntoView({ block: 'nearest' });
    showToast('Scroll for ledger entries');
  });
  bindFocusListForView('bank');
}

async function bankPickPayee() {
  const ul = document.getElementById('bank-list');
  ul.innerHTML = '';
  let i = 0;
  const row = (label, run) => {
    const li = el('li', '', label);
    li.dataset.idx = String(i++);
    li.addEventListener('click', run);
    ul.appendChild(li);
  };
  row('« Back', () => renderBankMenu());
  const { players, error } = await fetchOnlinePlayers();
  if (error) {
    row(error, () => renderBankMenu());
    bindFocusListForView('bank');
    return;
  }
  if (!players.length) row('No one else online', () => renderBankMenu());
  for (const p of players) {
    row(`Send to ${p.name} (#${p.id})`, () => bankPickAmount(p));
  }
  bindFocusListForView('bank');
}

function bankPickAmount(p) {
  bankXferTo = p;
  const ul = document.getElementById('bank-list');
  ul.innerHTML = '';
  let i = 0;
  const row = (label, run) => {
    const li = el('li', '', label);
    li.dataset.idx = String(i++);
    li.addEventListener('click', run);
    ul.appendChild(li);
  };
  row('« Back', () => bankPickPayee());
  for (const amount of [100, 500, 1000, 5000, 25000]) {
    row(`Send $${formatMoney(amount)}`, () => bankSend(amount));
  }
  bindFocusListForView('bank');
}

let sendingMoney = false;
async function bankSend(amount) {
  if (sendingMoney || !bankXferTo) return;
  sendingMoney = true;
  const msg = document.getElementById('bank-msg');
  msg.className = 'hint';
  msg.textContent = 'Sending…';
  const res = await rpc('bank.transfer', { to: String(bankXferTo.id), amount });
  sendingMoney = false;
  if (!res.ok) {
    msg.textContent = res.error || 'Transfer failed';
    msg.classList.add('err');
    return;
  }
  msg.textContent = `Sent $${formatMoney(amount)}. Bank balance $${formatMoney(res.data.balance)}`;
  msg.classList.add('ok');
  showToast(msg.textContent);
  bankXferTo = null;
  loadBank();
}

async function loadThreads() {
  currentPeer = null;
  const ul = document.getElementById('threads');
  ul.innerHTML = '';
  document.getElementById('thread-panel').classList.add('hidden');
  document.getElementById('picker-panel').classList.add('hidden');
  bindFocusListForView('messages');
  const res = await rpc('messages.threads');
  if (currentPeer) return;
  ul.replaceChildren();
  if (!res.ok) {
    ul.replaceChildren(el('li', 'static', res.error));
    return;
  }
  const threads = res.data.threads || [];
  if (!threads.length) ul.appendChild(el('li', 'static', 'No messages yet. Choose New to start a conversation.'));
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
    ul.replaceChildren(el('li', 'static', error));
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
  if (currentPeer !== peer) composeInput().value = '';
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
  if (peer !== currentPeer) return;
  if (!res.ok) {
    showToast(res.error);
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

let contactDraft = { label: '', to: '', peer: '' };

async function loadContacts() {
  document.getElementById('contact-msg').textContent = '';
  const ul = document.getElementById('contacts-list');
  ul.innerHTML = '';
  let idx = 0;
  const row = (label, run) => {
    const li = el('li', '', label);
    li.dataset.idx = String(idx++);
    li.addEventListener('click', run);
    ul.appendChild(li);
    return li;
  };
  const fieldRow = (label, key) => {
    const input = el('input');
    input.placeholder = label;
    input.value = contactDraft[key] || '';
    input.setAttribute('aria-label', label);
    input.addEventListener('input', () => { contactDraft[key] = input.value; if (key === 'to') contactDraft.peer = ''; });
    const li = row('', () => input.focus());
    li.append(input);
    input.addEventListener('keydown', e => {
      if (['Enter', 'ArrowDown', 'ArrowUp'].includes(e.key)) {
        e.stopPropagation();
        e.preventDefault();
        input.blur();
        const pos = Number(li.dataset.idx) + (e.key === 'ArrowUp' ? -1 : 1);
        const target = ul.querySelector(`li[data-idx="${pos}"]`);
        if (target) focusListRow(target);
      }
    });
  };
  fieldRow('Label (e.g. Work)', 'label');
  fieldRow('Player ID or name', 'to');
  row('Save contact', async () => {
    const msg = document.getElementById('contact-msg');
    msg.className = 'hint';
    const args = { label: contactDraft.label, to: contactDraft.to };
    if (contactDraft.peer) args.peer = contactDraft.peer;
    const res = await rpc('contacts.add', args);
    if (!res.ok) {
      msg.textContent = res.error || 'Could not save';
      msg.classList.add('err');
      return;
    }
    msg.textContent = 'Saved';
    msg.classList.add('ok');
    contactDraft = { label: '', to: '', peer: '' };
    loadContacts();
  });
  row('Refresh list', () => loadContacts());
  const { players, error } = await fetchOnlinePlayers();
  if (!error && players.length) {
    row('— Online —', () => {});
    for (const p of players) {
      row(`Message ${p.name} (#${p.id})`, () => {
        setView('messages');
        openThread(p.peer, p.name);
      });
      row(`Add ${p.name} to contacts`, () => {
        contactDraft = { label: p.name, to: String(p.id), peer: p.peer };
        loadContacts();
        showToast(`Label prefilled for ${p.name} — tap Save contact`);
      });
    }
  } else if (error) row(error, () => {});
  const res = await rpc('contacts.list');
  const list = res.ok ? res.data.contacts || [] : [];
  ul.appendChild(el('li', 'static', !res.ok ? res.error : list.length ? 'Saved' : 'No saved contacts yet. Add someone online.'));
  for (const c of list) {
    row(`${c.label} · ${c.name || c.peer}`, () => {
      setView('messages');
      openThread(c.peer, c.label);
    });
    row(`Remove ${c.label}`, async () => {
      const removed = await rpc('contacts.remove', { peer: c.peer });
      if (!removed.ok) return showToast(removed.error);
      loadContacts();
    });
  }
  bindFocusListForView('contacts');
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
  if (!list.length) ul.appendChild(el('li', 'static', homesTab === 'market' ? 'Nothing listed' : 'No homes yet. Browse Market to buy or rent.'));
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
      call('Name home: My Place', 'homes.custom.name', { name: 'My Place' });
      if (p.styleOptions && p.styleOptions.length) {
        for (const s of p.styleOptions) {
          call(`Style: ${s.label || s.id}`, 'homes.custom.style', { style: s.id });
        }
      }
      call('Lighting: day', 'homes.custom.lighting', { mood: 'day' });
      call('Lighting: evening', 'homes.custom.lighting', { mood: 'evening' });
      call('Lighting: party', 'homes.custom.lighting', { mood: 'party' });
      call(p.partyMode ? 'End party' : 'Party mode', 'homes.custom.party', { on: !p.partyMode, channel: 1 });
      call('Save layout template…', 'homes.custom.template.save', { name: 'My layout' });
      if ((p.layoutTemplates || []).length) {
        for (const t of p.layoutTemplates.slice(0, 5)) {
          call(`Load template: ${t.name}`, 'homes.custom.template.load', { templateId: t.id });
          call(`Share code: ${t.name}`, 'homes.custom.template.share', { templateId: t.id });
        }
      }
      if (p.doorbell && p.doorbell.visitorId) {
        call(`Let in ${p.doorbell.visitorName}`, 'homes.custom.doorbell.letin', { visitorId: p.doorbell.visitorId });
        call('Ignore doorbell', 'homes.custom.doorbell.ignore', { visitorId: p.doorbell.visitorId });
      }
    }
  } else {
    call('Ring the doorbell', 'homes.ring');
    call('Sign guest book', 'homes.custom.guestbook', { message: 'Lovely place!' });
  }
  return acts;
}

function renderHomeInfo(p) {
  const box = document.getElementById('home-info');
  box.innerHTML = '';
  const line = text => box.appendChild(el('p', '', text));
  line(`${p.area} · ${p.kind} · ${p.storageSlots} storage slots · ${p.maxKeys} spare keys`);
  if (p.furnitureCount != null) line(`Furniture ${p.furnitureCount}/${p.furnitureLimit || 40}`);
  if (p.customName) line(`Known as: ${p.customName}`);
  if (p.lightingMood) line(`Lighting: ${p.lightingMood}`);
  if (p.interiorStyle) line(`Style: ${p.interiorStyle}`);
  if (p.partyMode) line('Party mode on');
  if (p.mailboxUnread) line(`Mailbox: ${p.mailboxUnread} new`);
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
      if (res.ok) refreshHome(p.id);
    });
    ul.appendChild(li);
  });
  bindFocusListForView('homes');
}

async function refreshHome(id) {
  const res = await rpc(homesTab === 'market' ? 'homes.list' : 'homes.mine');
  if (!res.ok) return homesMsg(res.error, 'err');
  const p = (res.data.properties || []).find(x => x.id === id);
  if (!document.getElementById('view-homes').classList.contains('active')) return;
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
    const hi = document.querySelector(`#home-actions li[data-idx="${i}"]`);
    if (hi) focusListRow(hi);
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
  if (d.code) showToast('Share code: ' + d.code, 10000);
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
  loadHomes();
}

document.getElementById('home-back').addEventListener('click', () => closeHomePanel());
document.getElementById('btn-homes-tab').addEventListener('click', () => {
  homesTab = homesTab === 'market' ? 'mine' : 'market';
  homesMsg('');
  loadHomes();
});

// ---- Business (lisan-business) -------------------------------------------------------------------------------------
// Controller-friendly like Homes: every action is a list row (arrows + Enter); amounts are preset steps, money moves
// ask "Press again" first.
let bizTab = 'mine';
let bizCurrent = null;
let bizConfirm = null;
let bizStaff = null; // the employee whose actions are shown

function bizMsg(text, cls = '') {
  const e = document.getElementById('biz-msg');
  e.className = `hint ${cls}`;
  e.textContent = text || '';
}

function bizTag(b) {
  if (b.status === 'available') return { text: `$${formatMoney(b.price)}`, cls: '' };
  if (b.status === 'mine') return { text: `till $${formatMoney(b.till)}`, cls: 'mine' };
  if (b.status === 'staff') return { text: 'you work here', cls: 'mine' };
  return { text: b.open ? 'open' : 'closed', cls: '' };
}

async function loadBusinesses() {
  document.getElementById('biz-panel').classList.add('hidden');
  bizStaff = null;
  document.getElementById('btn-biz-tab').textContent = bizTab === 'market' ? 'Mine' : 'Market';
  const ul = document.getElementById('biz-list');
  ul.innerHTML = '';
  const res = await rpc(bizTab === 'market' ? 'business.list' : 'business.mine');
  if (!res.ok) {
    bizMsg(res.error || 'Could not load businesses', 'err');
    bindFocusListForView('business');
    return;
  }
  const list = res.data.businesses || [];
  if (!list.length) ul.appendChild(el('li', 'static', bizTab === 'market' ? 'Nothing listed' : 'No businesses yet: see Market'));
  list.forEach((b, i) => {
    const li = el('li');
    li.dataset.idx = String(i);
    const row = el('div', 'home-row');
    const left = el('div');
    left.appendChild(el('strong', '', b.name));
    left.appendChild(el('small', '', `${b.label} · ${b.area} · $${formatMoney(b.dailyIncome)}/day`));
    const t = bizTag(b);
    row.appendChild(left);
    row.appendChild(el('span', `home-tag ${t.cls}`, t.text));
    li.appendChild(row);
    li.addEventListener('click', () => openBusiness(b));
    ul.appendChild(li);
  });
  bindFocusListForView('business');
}

function bizActions(b) {
  const acts = [];
  const call = (label, method, args = {}, confirm) => acts.push({ label, method, args: { id: b.id, ...args }, confirm });
  if (bizStaff) {
    const s = bizStaff;
    call(`Raise ${s.name}'s wage to $${formatMoney(s.wage + 50)}`, 'business.wage', { account: s.account, wage: s.wage + 50 });
    if (s.wage >= 50) call(`Lower it to $${formatMoney(s.wage - 50)}`, 'business.wage', { account: s.account, wage: s.wage - 50 });
    call(`Let ${s.name} go`, 'business.fire', { account: s.account }, true);
    acts.push({ label: 'Back', back: true });
    return acts;
  }
  if (b.status === 'available') {
    call(`Buy for $${formatMoney(b.price)}`, 'business.buy', {}, true);
    if (b.rent > 0) call(`Rent for $${formatMoney(b.rent)} a week`, 'business.rent', {}, true);
    call(`Mortgage: $${formatMoney(b.mortgageDown)} down`, 'business.mortgage', {}, true);
    return acts;
  }
  if (b.status !== 'mine') return acts;
  if (b.till > 0) call(`Collect the till: $${formatMoney(b.till)} to the bank`, 'business.collect', { where: 'bank' });
  call(b.open ? 'Close the doors' : 'Open for business', 'business.open', { on: !b.open });
  for (const u of b.upgrades || []) {
    if (u.available) call(`Upgrade: ${u.label} ($${formatMoney(u.cost)})`, 'business.upgrade', { name: u.name }, true);
  }
  if (b.launder) {
    const room = Math.max(0, (b.launderMax || 0) - (b.washing || 0));
    for (const n of [1000, 5000, 20000]) {
      if (n <= room) call(`Launder $${formatMoney(n)} dirty (${b.launder.feeBp / 100}% fee)`, 'business.launder', { amount: n }, true);
    }
  }
  if (b.stock) {
    const room = b.stock.max - b.stock.level - (b.pendingUnits || 0);
    const steps = [...new Set([b.stock.perDay, Math.floor(b.stock.max / 2), room])].filter(n => n > 0 && n <= room);
    for (const n of steps) call(`Order ${n} stock ($${formatMoney(n * b.stock.unitCost)} from the till)`, 'business.restock', { units: n }, true);
  }
  if ((b.staff || []).length < b.maxStaff) acts.push({ label: `Hire someone ($${formatMoney(b.wage)} a shift)…`, pick: true });
  for (const s of b.staff || []) {
    acts.push({ label: `${s.name}: $${formatMoney(s.wage)} · ${s.onDuty ? 'on duty' : s.online ? 'off duty' : 'away'}`, staff: s });
  }
  return acts;
}

function renderBizInfo(b) {
  const box = document.getElementById('biz-info');
  box.innerHTML = '';
  const line = text => box.appendChild(el('p', '', text));
  line(`${b.label} · ${b.area} · ${b.open ? 'open' : 'closed'}`);
  line(`Income $${formatMoney(b.dailyIncome)} a game day · price $${formatMoney(b.price)}`);
  if (b.owner && b.status !== 'mine') line(`Owner: ${b.owner}`);
  if (b.status === 'mine') {
    line(`Till $${formatMoney(b.till)} · income held $${formatMoney(b.held)} of $${formatMoney(b.tillCap)}`);
    if (b.mode === 'rent' || b.mode === 'mortgage') line(`${b.mode} · $${formatMoney(b.instalment)} a week${b.missed ? ` · ${b.missed} missed` : ''}`);
  }
  if (b.status === 'staff') line(`Your wage: $${formatMoney(b.myWage)} a shift · /duty to clock in`);
  if (b.launder) line(`Launders $${formatMoney(b.launder.perDay)} a day · ${b.launder.feeBp / 100}% fee${b.washing ? ` · $${formatMoney(b.washing)} waiting` : ''}`);
  if (b.stock) line(`Stock ${b.stock.level}/${b.stock.max}${b.pendingUnits ? ` (+${b.pendingUnits} on order)` : ''} · sells ${b.stock.perDay} a day`);
}

function renderBizActions(b, acts) {
  const ul = document.getElementById('biz-actions');
  ul.innerHTML = '';
  if (!acts.length) ul.appendChild(el('li', 'static', 'Nothing to do here'));
  acts.forEach((a, i) => {
    const li = el('li', '', bizConfirm === i ? `Press again: ${a.label}` : a.label);
    li.dataset.idx = String(i);
    li.addEventListener('click', () => runBizAction(b, acts, i));
    ul.appendChild(li);
  });
  bindFocusListForView('business');
}

function openBusiness(b) {
  bizCurrent = b;
  bizConfirm = null;
  bizMsg('');
  document.getElementById('biz-title').textContent = b.name;
  document.getElementById('biz-panel').classList.remove('hidden');
  renderBizInfo(b);
  renderBizActions(b, bizActions(b));
}

async function pickEmployee(b) {
  const ul = document.getElementById('biz-actions');
  ul.innerHTML = '';
  const { players, error } = await fetchOnlinePlayers();
  if (error || !players.length) {
    ul.appendChild(el('li', 'static', error || 'No one else online'));
    return;
  }
  players.forEach((pl, i) => {
    const li = el('li', '', `Hire ${pl.name} (#${pl.id}) at $${formatMoney(b.wage)}`);
    li.dataset.idx = String(i);
    li.addEventListener('click', async () => {
      const res = await rpc('business.hire', { id: b.id, to: pl.id, wage: b.wage });
      bizMsg(res.ok ? `${pl.name} hired` : res.error, res.ok ? 'ok' : 'err');
      if (res.ok) refreshBusiness(b.id);
    });
    ul.appendChild(li);
  });
  bindFocusListForView('business');
}

async function refreshBusiness(id) {
  const res = await rpc('business.info', { id });
  if (!res.ok) return bizMsg(res.error, 'err');
  const b = res.data.business;
  if (!document.getElementById('view-business').classList.contains('active')) return;
  if (b) {
    if (bizStaff) bizStaff = (b.staff || []).find(s => s.account === bizStaff.account) || null;
    openBusiness(b);
  } else {
    bizTab = 'mine';
    loadBusinesses();
  }
}

async function runBizAction(b, acts, i) {
  const a = acts[i];
  if (a.pick) return pickEmployee(b);
  if (a.staff) {
    bizStaff = a.staff;
    bizConfirm = null;
    return renderBizActions(b, bizActions(b));
  }
  if (a.back) {
    bizStaff = null;
    bizConfirm = null;
    return renderBizActions(b, bizActions(b));
  }
  if (a.confirm && bizConfirm !== i) {
    bizConfirm = i;
    renderBizActions(b, acts);
    const bi = document.querySelector(`#biz-actions li[data-idx="${i}"]`);
    if (bi) focusListRow(bi);
    return;
  }
  bizConfirm = null;
  bizMsg('Working…');
  const res = await rpc(a.method, a.args);
  if (!res.ok) {
    bizMsg(res.error || 'Failed', 'err');
    renderBizActions(b, acts);
    return;
  }
  const d = res.data || {};
  let text = 'Done';
  if (d.amount !== undefined) text = `Collected $${formatMoney(d.amount)}`;
  else if (d.washing !== undefined) text = `$${formatMoney(d.washing)} waiting to be laundered`;
  else if (d.order) text = `Order #${d.order.id} placed: awaiting delivery`;
  else if (d.cost !== undefined) text = `Upgrade bought for $${formatMoney(d.cost)}`;
  bizMsg(text, 'ok');
  showToast(text);
  if (a.method === 'business.fire') bizStaff = null;
  if (a.method === 'business.buy' || a.method === 'business.rent' || a.method === 'business.mortgage') bizTab = 'mine';
  refreshBusiness(b.id);
}

function closeBizPanel() {
  document.getElementById('biz-panel').classList.add('hidden');
  bizCurrent = null;
  bizConfirm = null;
  bizStaff = null;
  loadBusinesses();
}

document.getElementById('biz-back').addEventListener('click', () => closeBizPanel());
document.getElementById('btn-biz-tab').addEventListener('click', () => {
  bizTab = bizTab === 'market' ? 'mine' : 'market';
  bizMsg('');
  loadBusinesses();
});

async function services(action = 'list', id) {
  const list = document.getElementById('service-list');
  const status = document.getElementById('service-status');
  list.replaceChildren();
  status.textContent = 'Contacting dispatch...';
  const res = await rpc('services', { action, id });
  status.textContent = res.ok ? res.data.message || 'Select a service or take a call.' : res.error;
  function add(label, method, callId) {
    const li = document.createElement('li');
    li.dataset.idx = list.children.length;
    li.textContent = label;
    li.onclick = () => services(method, callId);
    list.appendChild(li);
  }
  if (!res.ok) {
    add('Retry', 'list');
    return bindFocusListForView('services');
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
    const load = () => {
      if (app === 'social') return loadSocial(btn.dataset.social);
      if (app === 'bank') return loadBank();
      if (app === 'messages') return loadThreads();
      if (app === 'contacts') return loadContacts();
      if (app === 'homes') return loadHomes();
      if (app === 'business') return loadBusinesses();
      if (app === 'services') return services();
      if (app === 'garage' && typeof loadGarage === 'function') return loadGarage();
    };
    const task = load();
    if (testProbe) testProbe.task = task;
  });
});

document.querySelectorAll('[data-back]').forEach(b => b.addEventListener('click', () => setView('home')));
document.getElementById('thread-back').addEventListener('click', () => closeThreadPanel());
document.getElementById('btn-new-msg').addEventListener('click', () => openOnlinePicker());
document.getElementById('picker-back').addEventListener('click', () => {
  document.getElementById('picker-panel').classList.add('hidden');
  bindFocusListForView('messages');
});

document.getElementById('send-form').addEventListener('submit', async e => {
  e.preventDefault();
  if (!currentPeer) return;
  const body = withAttachment(document.getElementById('send-body').value.trim());
  if (!body) return;
  const peer = currentPeer;
  const send = e.currentTarget.querySelector('button[type=submit]');
  if (send.disabled) return;
  send.disabled = true;
  const res = await rpc('messages.send', { peer, body });
  send.disabled = false;
  if (peer !== currentPeer) return;
  if (!res.ok) {
    showToast(res.error || 'Send failed');
    return;
  }
  selectedPhoto = null;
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

function updateClock() {
  const d = new Date();
  const h = d.getHours().toString().padStart(2, '0');
  const m = d.getMinutes().toString().padStart(2, '0');
  document.getElementById('clock').textContent = `${h}:${m}`;
}
setInterval(updateClock, 15000);
updateClock();

// Exercise the same launcher click and async render as a player. A static
// heading or an error row alone cannot satisfy the probe.
async function probePhoneApp(app) {
  const probe = { calls: 0, failed: false };
  let ok = false;
  try {
    setView('home');
    const button = Array.from(document.querySelectorAll('.app')).find(b =>
      (b.dataset.social || b.dataset.app) === app);
    if (!button || !phone.classList.contains('open')) return;
    testProbe = probe;
    button.click();
    await probe.task;
    await new Promise(resolve => requestAnimationFrame(resolve));
    const view = document.getElementById('view-' + button.dataset.app);
    ok = probe.calls > 0 && !probe.failed && view.classList.contains('active') &&
      phone.classList.contains('open') && Array.from(view.querySelectorAll('li')).some(row =>
        row.getClientRects().length && row.innerText.trim());
  } catch (_) {
    ok = false;
  } finally {
    if (testProbe === probe) testProbe = undefined;
    post('selftest', { app, ok });
  }
}

window.addEventListener('message', e => {
  const d = e.data || {};
  if (d.action === 'selftest') {
    if (d.app === 'close') {
      document.dispatchEvent(new KeyboardEvent('keydown', { key: 'Escape', bubbles: true }));
    } else probePhoneApp(d.app);
    return;
  }
  if (d.action === 'visibility') {
    phone.classList.toggle('open', !!d.open);
    phone.classList.toggle('hidden', !d.open);
    phone.setAttribute('aria-hidden', d.open ? 'false' : 'true');
    if (d.open) setView('home');
  }
  if (d.action === 'openApp' && d.app) {
    phone.classList.add('open');
    phone.classList.remove('hidden');
    phone.setAttribute('aria-hidden', 'false');
    if (socialNames[d.app]) {
      setView('social');
      return loadSocial(d.app);
    }
    setView(d.app);
    if (d.app === 'garage') loadGarage();
    if (d.app === 'services') services();
    if (d.app === 'bank') loadBank();
    if (d.app === 'messages') loadThreads();
    if (d.app === 'contacts') loadContacts();
    if (d.app === 'business') loadBusinesses();
    if (d.app === 'homes') {
      const opts = d.opts || {};
      homesTab = 'market';
      loadHomes().then(() => {
        if (opts.propertyId) refreshHome(opts.propertyId);
      });
    }
  }
  if (d.action === 'notify' && d.note) {
    const n = d.note;
    socialNotice(n);
    if (n.kind === 'message') {
      if (document.getElementById('view-messages').classList.contains('active')) {
        if (!document.getElementById('thread-panel').classList.contains('hidden')) {
          if (currentPeer === n.fromAccount) {
            rpc('messages.thread', { peer: currentPeer }).then(res => {
              if (res.ok && currentPeer === n.fromAccount) renderChatMessages(res.data.messages || []);
            });
          }
        } else if (document.getElementById('picker-panel').classList.contains('hidden')) loadThreads();
      }
      showToast(`Message from ${n.from}: ${n.preview || ''}`);
    }
    if (n.kind === 'doorbell') {
      const act = n.actions ? ' — open Homes to respond' : '';
      showToast(`${n.from} rings at ${n.title}${act}`);
    }
    if (n.kind === 'business') {
      showToast(`${n.title}: ${n.body || ''}`);
    }
    if (n.kind === 'property' || n.kind === 'garage') {
      showToast(`${n.title}: ${n.body || ''}`);
    }
  }
});

document.addEventListener('keydown', e => {
  if (!phone.classList.contains('open')) return;
  if (e.key === 'Escape') {
    e.preventDefault();
    if (document.getElementById('view-social').classList.contains('active')) {
      setView('home');
      return;
    }
    if (document.getElementById('view-bank').classList.contains('active')) {
      const backRow = document.querySelector('#bank-list li[data-idx]');
      if (backRow && backRow.textContent.startsWith('«')) {
        backRow.click();
        return;
      }
    }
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
    if (!document.getElementById('biz-panel').classList.contains('hidden')) {
      if (bizStaff) {
        bizStaff = null;
        bizConfirm = null;
        renderBizActions(bizCurrent, bizActions(bizCurrent));
        return;
      }
      closeBizPanel();
      return;
    }
    if (typeof garageBack === 'function' && garageBack()) return;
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
  if (phoneNavHandleArrows(e, active, inField, isOskVisible())) return;
  phoneNavHandleEnter(e, active, inField, isOskVisible());
});

registerPhoneFocus('home', () => document.getElementById('app-grid'));
registerPhoneFocus('social', () => document.getElementById('social-list'));
registerPhoneFocus('messages', () => {
  const picker = document.getElementById('picker-panel');
  const thread = document.getElementById('thread-panel');
  if (!picker.classList.contains('hidden')) return document.getElementById('online-msg');
  if (!thread.classList.contains('hidden')) return null;
  return document.getElementById('threads');
});
registerPhoneFocus('contacts', () => document.getElementById('contacts-list'));
registerPhoneFocus('bank', () => document.getElementById('bank-list'));
registerPhoneFocus('business', () => {
  const panel = document.getElementById('biz-panel');
  return document.getElementById(panel.classList.contains('hidden') ? 'biz-list' : 'biz-actions');
});
registerPhoneFocus('services', () => document.getElementById('service-list'));
registerPhoneFocus('homes', () => {
  const panel = document.getElementById('home-panel');
  return document.getElementById(panel.classList.contains('hidden') ? 'homes-list' : 'home-actions');
});

bindComposeOsk();