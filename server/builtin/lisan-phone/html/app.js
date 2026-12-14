const RES = typeof GetParentResourceName === 'function' ? GetParentResourceName() : 'lisan-phone';

const phone = document.getElementById('phone');
const toastEl = document.getElementById('toast');
let toastTimer;
let currentPeer = null;
let seq = 0;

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
}

function formatMoney(n) {
  const v = Number(n);
  if (!Number.isFinite(v)) return '—';
  return v.toLocaleString('en-US');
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
  if (!res.ok) {
    ul.innerHTML = `<li class="static">${res.error}</li>`;
    return;
  }
  for (const t of res.data.threads || []) {
    const li = document.createElement('li');
    li.textContent = t.name || t.peer;
    li.addEventListener('click', () => openThread(t.peer, t.name));
    ul.appendChild(li);
  }
}

async function openThread(peer, name) {
  currentPeer = peer;
  document.getElementById('thread-title').textContent = name || peer;
  document.getElementById('thread-panel').classList.remove('hidden');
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
}

async function loadContacts() {
  const res = await rpc('contacts.list');
  const ul = document.getElementById('contacts');
  ul.innerHTML = '';
  if (!res.ok) {
    ul.innerHTML = `<li class="static">${res.error}</li>`;
    return;
  }
  for (const c of res.data.contacts || []) {
    const li = document.createElement('li');
    li.className = 'static';
    li.innerHTML = `<div style="display:flex;justify-content:space-between;align-items:center;gap:8px">
      <div><strong>${c.label}</strong><br/><small style="color:var(--muted)">${c.name || c.peer}</small></div>
      <button type="button" class="danger" data-peer="${c.peer}">Remove</button></div>`;
    li.querySelector('button').addEventListener('click', async e => {
      e.stopPropagation();
      await rpc('contacts.remove', { peer: c.peer });
      loadContacts();
    });
    ul.appendChild(li);
  }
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
  loadThreads();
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
  const res = await rpc('contacts.add', { label: fd.get('label'), to: fd.get('to') });
  if (!res.ok) {
    msg.textContent = res.error || 'Could not save';
    msg.classList.add('err');
    return;
  }
  msg.textContent = 'Saved';
  msg.classList.add('ok');
  e.target.reset();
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

window.addEventListener('keydown', e => {
  if (e.key === 'Escape') {
    post('close', {});
  }
});