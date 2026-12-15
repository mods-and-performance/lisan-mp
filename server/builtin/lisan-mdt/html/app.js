const RES = typeof GetParentResourceName === 'function' ? GetParentResourceName() : 'lisan-mdt';

const mdt = document.getElementById('mdt');
const toastEl = document.getElementById('toast');
let toastTimer;
let seq = 0;
let people = [];
let selectedPerson = null;
let focusList = null;
let focusIndex = -1;

const post = (name, data = {}) =>
  fetch(`https://${RES}/${name}`, {
    method: 'POST',
    headers: { 'Content-Type': 'application/json; charset=UTF-8' },
    body: JSON.stringify(data),
  }).then(r => r.json().catch(() => ({})));

function showToast(text, ms = 4000) {
  toastEl.textContent = text;
  toastEl.classList.remove('hidden');
  clearTimeout(toastTimer);
  toastTimer = setTimeout(() => toastEl.classList.add('hidden'), ms);
}

function rpc(method, args = {}) {
  const id = `r${++seq}-${Date.now()}`;
  return post('rpc', { id, method, args });
}

function setTab(name) {
  document.querySelectorAll('.tab').forEach(t => t.classList.toggle('active', t.dataset.tab === name));
  document.querySelectorAll('.panel').forEach(p => p.classList.toggle('active', p.id === `panel-${name}`));
  focusList = document.querySelector(`#panel-${name} .focusable`);
  focusIndex = -1;
  if (focusList) refreshListFocus();
  if (name === 'bolo') loadBolos();
  if (name === 'dispatch') loadDispatch();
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

document.querySelectorAll('.tab').forEach(btn => {
  btn.addEventListener('click', () => setTab(btn.dataset.tab));
});

document.getElementById('btn-close').addEventListener('click', () => post('close'));

window.addEventListener('message', ev => {
  const msg = ev.data || {};
  if (msg.action === 'visibility') {
    mdt.classList.toggle('open', !!msg.open);
    mdt.classList.toggle('hidden', !msg.open);
    mdt.setAttribute('aria-hidden', msg.open ? 'false' : 'true');
    if (msg.open) {
      setTab('people');
      document.getElementById('search-q').focus();
    }
  }
  if (msg.action === 'notify') {
    const n = msg.note || {};
    if (n.kind === 'bolo') showToast(`BOLO: ${n.title} — ${n.body}`);
  else if (n.kind === 'dispatch') showToast(`${n.code} ${n.message}`);
  else showToast(n.message || 'Alert');
  }
});

document.addEventListener('keydown', e => {
  if (!mdt.classList.contains('open')) return;
  if (e.key === 'Escape') {
    e.preventDefault();
    post('close');
    return;
  }
  const listKeys = focusList && document.activeElement !== document.getElementById('search-q');
  if (listKeys && (e.key === 'ArrowDown' || e.key === 'ArrowUp')) {
    const items = focusList.querySelectorAll('li[data-idx]');
    if (!items.length) return;
    e.preventDefault();
    if (e.key === 'ArrowDown') focusIndex = Math.min(items.length - 1, focusIndex + 1);
    else focusIndex = Math.max(0, focusIndex <= 0 ? 0 : focusIndex - 1);
    if (focusIndex < 0) focusIndex = 0;
    refreshListFocus();
  }
  if (e.key === 'Enter' && listKeys && focusList.contains(document.activeElement) === false) {
    const tag = document.activeElement.tagName;
    if (tag !== 'TEXTAREA' && tag !== 'INPUT') {
      e.preventDefault();
      activateFocusItem();
    }
  }
});

function renderPeople(results) {
  people = results || [];
  const ul = document.getElementById('people-list');
  ul.innerHTML = '';
  selectedPerson = null;
  document.getElementById('person-detail').classList.add('hidden');
  if (!people.length) {
    ul.innerHTML = '<li class="muted static">No matches online</li>';
    return;
  }
  people.forEach((p, i) => {
    const li = document.createElement('li');
    li.dataset.idx = String(i);
    li.textContent = p.name;
    li.addEventListener('click', () => selectPerson(i));
    ul.appendChild(li);
  });
  focusList = ul;
  focusIndex = 0;
  refreshListFocus();
}

function selectPerson(i) {
  selectedPerson = people[i];
  if (!selectedPerson) return;
  const d = document.getElementById('person-detail');
  d.classList.remove('hidden');
  document.getElementById('person-name').textContent = selectedPerson.name;
  const job = selectedPerson.job;
  document.getElementById('person-job').textContent = job
    ? `${job.label} — ${job.gradeLabel}${job.onDuty ? ' (on duty)' : ''}`
    : 'Job unknown';
  const notes = document.getElementById('person-notes');
  notes.innerHTML = '';
  for (const n of selectedPerson.notes || []) {
    const li = document.createElement('li');
    li.textContent = `${n.created_at}: ${n.body}`;
    notes.appendChild(li);
  }
  const warrants = document.getElementById('person-warrants');
  warrants.innerHTML = '';
  for (const w of selectedPerson.warrants || []) {
    const li = document.createElement('li');
    const active = Number(w.active) !== 0;
    li.textContent = `${active ? 'ACTIVE' : 'closed'} — ${w.reason} (${w.created_at})`;
    warrants.appendChild(li);
  }
}

document.getElementById('search-form').addEventListener('submit', async e => {
  e.preventDefault();
  const q = document.getElementById('search-q').value;
  const res = await rpc('people.search', { q });
  if (!res.ok) return showToast(res.error || 'Search failed');
  renderPeople(res.data.results);
});

document.getElementById('note-form').addEventListener('submit', async e => {
  e.preventDefault();
  if (!selectedPerson) return;
  const body = document.getElementById('note-body').value;
  const res = await rpc('people.note', { account: selectedPerson.account, body });
  if (!res.ok) return showToast(res.error || 'Could not save');
  document.getElementById('note-body').value = '';
  showToast('Note saved');
  document.getElementById('search-form').dispatchEvent(new Event('submit'));
});

document.getElementById('warrant-form').addEventListener('submit', async e => {
  e.preventDefault();
  if (!selectedPerson) return;
  const reason = document.getElementById('warrant-reason').value;
  const res = await rpc('people.warrant', { account: selectedPerson.account, reason });
  if (!res.ok) return showToast(res.error || 'Could not issue');
  document.getElementById('warrant-reason').value = '';
  showToast('Warrant filed');
  document.getElementById('search-form').dispatchEvent(new Event('submit'));
});

async function loadBolos() {
  const res = await rpc('bolo.list');
  const ul = document.getElementById('bolo-list');
  ul.innerHTML = '';
  if (!res.ok) {
    ul.innerHTML = `<li class="static">${res.error}</li>`;
    return;
  }
  const bolos = res.data.bolos || [];
  if (!bolos.length) ul.innerHTML = '<li class="static muted">No active BOLOs</li>';
  bolos.forEach((b, i) => {
    const li = document.createElement('li');
    li.dataset.idx = String(i);
    li.innerHTML = `<strong>${b.title}</strong><br><span class="muted">${b.body}</span>`;
    li.addEventListener('click', async () => {
      const r = await rpc('bolo.close', { id: b.id });
      if (!r.ok) showToast(r.error || 'Failed');
      else loadBolos();
    });
    ul.appendChild(li);
  });
  focusList = ul;
  focusIndex = bolos.length ? 0 : -1;
  refreshListFocus();
}

// Vehicles (lisan-garages): look a saved car up by plate, impound it (docs/GARAGES.md).
function vehicleArgs() {
  const fee = document.getElementById('vehicle-fee').value;
  return {
    plate: document.getElementById('vehicle-plate').value.trim(),
    fee: fee === '' ? undefined : Number(fee),
    reason: document.getElementById('vehicle-reason').value,
  };
}

document.getElementById('vehicle-form').addEventListener('submit', async e => {
  e.preventDefault();
  const out = document.getElementById('vehicle-result');
  const res = await rpc('vehicles.lookup', vehicleArgs());
  if (!res.ok) return (out.textContent = res.error || 'Not found');
  const v = res.data;
  out.textContent = `${v.label} [${v.plate}]: ${v.state}${v.insured ? ', insured' : ''}${v.impound ? `, impound fee $${v.impound.fee}` : ''}`;
});

document.getElementById('vehicle-impound').addEventListener('click', async () => {
  const res = await rpc('vehicles.impound', vehicleArgs());
  document.getElementById('vehicle-result').textContent = res.ok ? 'Impounded.' : res.error || 'Failed';
});

document.getElementById('bolo-form').addEventListener('submit', async e => {
  e.preventDefault();
  const title = document.getElementById('bolo-title').value;
  const body = document.getElementById('bolo-body').value;
  const res = await rpc('bolo.create', { title, body });
  if (!res.ok) return showToast(res.error || 'Failed');
  document.getElementById('bolo-title').value = '';
  document.getElementById('bolo-body').value = '';
  showToast('BOLO sent');
  loadBolos();
});

async function loadDispatch() {
  const res = await rpc('dispatch.list');
  const ul = document.getElementById('dispatch-list');
  ul.innerHTML = '';
  if (!res.ok) {
    ul.innerHTML = `<li class="static">${res.error}</li>`;
    return;
  }
  const calls = res.data.calls || [];
  if (!calls.length) ul.innerHTML = '<li class="static muted">No calls yet</li>';
  calls.forEach((c, i) => {
    const li = document.createElement('li');
    li.dataset.idx = String(i);
    li.innerHTML = `<span class="dispatch-code">${c.code}</span>${c.message}<br><small class="muted">${c.location || ''} · ${c.created_at}</small>`;
    ul.appendChild(li);
  });
  focusList = ul;
  focusIndex = calls.length ? 0 : -1;
  refreshListFocus();
}

if (!window.GetParentResourceName) {
  mdt.classList.add('open');
  mdt.classList.remove('hidden');
  setTab('dispatch');
}