// ---- Garage (lisan-garages, docs/GARAGES.md) -----------------------------------------------------------------------
// Uses app.js's rpc, el, formatMoney, bindFocusListForView, focusIndex and refreshListFocus (loaded first).
const garageTabs = ['cars', 'garages', 'lots'];
let garageTab = 'cars';
let garageData = null;
let garageCurrent = null;
let garageConfirm = null;

function garageMsg(text, cls = '') {
  const m = document.getElementById('garage-msg');
  m.className = `hint ${cls}`;
  m.textContent = text || '';
}

function garagePanelOpen() {
  return !document.getElementById('garage-panel').classList.contains('hidden');
}

// For app.js: which list the arrow keys move in.
function garageFocusList() {
  return document.getElementById(garagePanelOpen() ? 'garage-actions' : 'garage-list');
}

// For app.js's Escape: close the details first. Whether it did something.
function garageBack() {
  if (!document.getElementById('view-garage').classList.contains('active') || !garagePanelOpen()) return false;
  closeGaragePanel();
  return true;
}

function garageWhere(v) {
  if (v.state === 'garage') return { text: `${v.garageName}${v.bay ? ` · bay ${v.bay}` : ''}`, cls: 'mine' };
  if (v.state === 'impounded') return { text: `impounded · $${formatMoney(v.impoundFee || 0)}`, cls: '' };
  if (v.state === 'destroyed') return { text: v.claimable ? 'destroyed · insured' : 'destroyed', cls: '' };
  if (v.state === 'storage') return { text: 'storage', cls: '' };
  return { text: 'out', cls: 'mine' };
}

function garageRow(li, title, sub, tag) {
  const row = el('div', 'home-row');
  const left = el('div');
  left.appendChild(el('strong', '', title));
  left.appendChild(el('small', '', sub));
  row.appendChild(left);
  row.appendChild(el('span', `home-tag ${tag.cls || ''}`, tag.text));
  li.appendChild(row);
}

async function loadGarage() {
  document.getElementById('garage-panel').classList.add('hidden');
  const next = garageTabs[(garageTabs.indexOf(garageTab) + 1) % garageTabs.length];
  document.getElementById('btn-garage-tab').textContent = next[0].toUpperCase() + next.slice(1);
  const ul = document.getElementById('garage-list');
  ul.innerHTML = '';
  const res = await rpc('garage.list');
  if (!res.ok) {
    garageData = null;
    garageMsg(res.error || 'Could not load the garage', 'err');
    bindFocusListForView('garage');
    return;
  }
  garageData = res.data;
  let items = [];
  if (garageTab === 'cars') {
    items = garageData.vehicles || [];
    if (!items.length) ul.appendChild(el('li', 'static', 'No vehicles yet: visit the dealership'));
    items.forEach((v, i) => {
      const li = el('li');
      li.dataset.idx = String(i);
      garageRow(li, `#${v.id} ${v.label}`, `${v.plate}${v.insured ? ' · insured' : ''}`, garageWhere(v));
      li.addEventListener('click', () => openGarageCar(v));
      ul.appendChild(li);
    });
  } else if (garageTab === 'garages') {
    items = garageData.garages || [];
    if (!items.length) ul.appendChild(el('li', 'static', 'You own no garage: Homes lists them'));
    items.forEach((g, i) => {
      const li = el('li');
      li.dataset.idx = String(i);
      garageRow(li, g.name, `up to ${g.maxBays} bays`, { text: `${g.used}/${g.bays} bays`, cls: 'mine' });
      li.addEventListener('click', () => openGarageGarage(g));
      ul.appendChild(li);
    });
  } else {
    items = garageData.lot || [];
    if (!items.length) ul.appendChild(el('li', 'static', 'Nothing parked in a lot'));
    items.forEach(l => {
      const li = el('li', 'static');
      garageRow(li, l.label, `${l.plate} · /garage unpark ${l.id}`, { text: l.lotName });
      ul.appendChild(li);
    });
  }
  bindFocusListForView('garage');
}

function garageCarActions(v) {
  const acts = [];
  const call = (label, method, args = {}, confirm) => acts.push({ label, method, args: { id: v.id, ...args }, confirm });
  if (v.state === 'out') call('Park at this garage', 'garage.store');
  if (v.state === 'garage' || v.state === 'storage') call('Retrieve at garage', 'garage.retrieve');
  if (v.state === 'impounded') call(`Pay the impound fee: $${formatMoney(v.impoundFee || 0)}`, 'garage.release', {}, true);
  if (v.state === 'destroyed' && v.claimable) call(`Claim insurance: $${formatMoney(v.deductible)}`, 'garage.claim', {}, true);
  if (v.state === 'garage' || v.state === 'storage' || v.state === 'out') {
    call(`Deliver to the nearest garage: $${formatMoney(garageData.deliveryFee || 0)}`, 'garage.deliver', {}, true);
  }
  if (v.state !== 'destroyed') {
    if (v.insured) call('End insurance', 'garage.insure', { on: false }, true);
    else call(`Insure: $${formatMoney(v.premium)} a week`, 'garage.insure', { on: true }, true);
  }
  return acts;
}

function renderGarageActions(acts, run) {
  const ul = document.getElementById('garage-actions');
  ul.innerHTML = '';
  if (!acts.length) ul.appendChild(el('li', 'static', 'Nothing to do here'));
  acts.forEach((a, i) => {
    const li = el('li', '', garageConfirm === i ? `Press again: ${a.label}` : a.label);
    li.dataset.idx = String(i);
    li.addEventListener('click', () => run(acts, i));
    ul.appendChild(li);
  });
  bindFocusListForView('garage');
}

function openGaragePanel(title, lines, acts) {
  garageConfirm = null;
  garageMsg('');
  document.getElementById('garage-title').textContent = title;
  const box = document.getElementById('garage-info');
  box.innerHTML = '';
  lines.filter(Boolean).forEach(t => box.appendChild(el('p', '', t)));
  document.getElementById('garage-panel').classList.remove('hidden');
  renderGarageActions(acts, runGarageAction);
}

function openGarageCar(v) {
  garageCurrent = { kind: 'car', id: v.id };
  const where = garageWhere(v).text;
  openGaragePanel(v.label, [
    `${v.plate}${v.class ? ` · ${v.class}` : ''} · ${where}`,
    v.fuel !== undefined ? `Fuel ${Math.round(v.fuel)}% · engine ${Math.round(v.health)}` : '',
    v.impoundReason ? `Impounded: ${v.impoundReason}` : '',
    v.insured ? `Insured: $${formatMoney(v.premium)} a week · deductible $${formatMoney(v.deductible)}` : 'Not insured',
    v.missed ? `Missed premiums: ${v.missed}` : '',
  ], garageCarActions(v));
}

function openGarageGarage(g) {
  garageCurrent = { kind: 'garage', id: g.id };
  const acts = [];
  if (g.bays < g.maxBays) {
    acts.push({ label: `Add ${g.upgradeBays} bay${g.upgradeBays > 1 ? 's' : ''}: $${formatMoney(g.upgradePrice)}`,
      method: 'garage.upgrade', args: { garage: g.id }, confirm: true });
  }
  openGaragePanel(g.name, [`${g.used} of ${g.bays} bays used · up to ${g.maxBays}`,
    'Drive in with /garage store; inside, drive a car out or /garage out.'], acts);
}

async function runGarageAction(acts, i) {
  const a = acts[i];
  if (a.confirm && garageConfirm !== i) {
    garageConfirm = i;
    renderGarageActions(acts, runGarageAction);
    const gi = document.querySelector(`#garage-actions li[data-idx="${i}"]`);
    if (gi) focusListRow(gi);
    return;
  }
  garageConfirm = null;
  garageMsg('Working…');
  const res = await rpc(a.method, a.args);
  if (!res.ok) {
    garageMsg(res.error || 'Failed', 'err');
    renderGarageActions(acts, runGarageAction);
    return;
  }
  garageMsg('Done', 'ok');
  refreshGarageCurrent();
}

async function refreshGarageCurrent() {
  const cur = garageCurrent;
  await loadGarage();
  if (!cur || !garageData) return;
  if (cur.kind === 'car') {
    const v = (garageData.vehicles || []).find(x => x.id === cur.id);
    if (v) openGarageCar(v);
  } else {
    const g = (garageData.garages || []).find(x => x.id === cur.id);
    if (g) openGarageGarage(g);
  }
  garageMsg('Done', 'ok');
}

function closeGaragePanel() {
  document.getElementById('garage-panel').classList.add('hidden');
  garageCurrent = null;
  garageConfirm = null;
  bindFocusListForView('garage');
}

registerPhoneFocus('garage', () => garageFocusList());

document.getElementById('garage-back').addEventListener('click', () => closeGaragePanel());
document.getElementById('btn-garage-tab').addEventListener('click', () => {
  garageTab = garageTabs[(garageTabs.indexOf(garageTab) + 1) % garageTabs.length];
  garageMsg('');
  loadGarage();
});
