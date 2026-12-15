const root = document.getElementById('root');
const title = document.getElementById('title');
const amountRow = document.getElementById('amountRow');
const wallet = document.getElementById('wallet');
const mainForm = document.getElementById('mainForm');
const wardrobePanel = document.getElementById('wardrobePanel');
const safeMeta = document.getElementById('safeMeta');
let kind = 'storage';

function show(panel) {
  mainForm.classList.toggle('hidden', panel !== 'main');
  wardrobePanel.classList.toggle('hidden', panel !== 'wardrobe');
}

window.addEventListener('message', (e) => {
  const d = e.data || {};
  if (d.action === 'open') {
    kind = d.kind;
    show(kind === 'wardrobe' ? 'wardrobe' : 'main');
    title.textContent = ({
      safe: 'Safe',
      wardrobe: 'Wardrobe',
      media: 'TV / Radio',
    })[kind] || 'Storage';
    amountRow.classList.toggle('hidden', kind !== 'safe');
    wallet.classList.toggle('hidden', kind !== 'safe');
    document.getElementById('status').textContent = '';
    if (kind === 'safe' && d.safe) {
      safeMeta.textContent = `Clean $${d.safe.clean || 0} · Dirty $${d.safe.dirty || 0}`;
    } else {
      safeMeta.textContent = '';
    }
    if (kind === 'wardrobe' && d.wardrobe && d.wardrobe.slots) {
      const list = document.getElementById('slotList');
      list.innerHTML = '';
      d.wardrobe.slots.forEach((s) => {
        const row = document.createElement('div');
        row.className = 'slot';
        row.innerHTML = `<label>Slot ${s.pos}</label>
          <input data-pos="${s.pos}" data-field="item" type="number" value="${s.item}" />
          <input data-pos="${s.pos}" data-field="variant" type="number" value="${s.variant}" />`;
        list.appendChild(row);
      });
    }
    root.classList.remove('hidden');
  } else if (d.action === 'status') {
    document.getElementById('status').textContent = d.status || '';
  } else if (d.action === 'notice') {
    document.getElementById('status').textContent = d.message || '';
  }
});

document.getElementById('close').onclick = () => fetch(`https://${GetParentResourceName()}/close`, { method: 'POST', body: '{}' });
document.querySelectorAll('button[data-action]').forEach((btn) => {
  btn.onclick = () => {
    const payload = {
      action: btn.dataset.action,
      item: document.getElementById('item').value.trim(),
      wallet: wallet.value,
      amount: document.getElementById('amount').value,
    };
    fetch(`https://${GetParentResourceName()}/act`, { method: 'POST', body: JSON.stringify(payload) });
  };
});
document.getElementById('applySlot').onclick = () => {
  const item = document.getElementById('editItem').value;
  const variant = document.getElementById('editVariant').value;
  const pos = document.getElementById('editPos').value;
  fetch(`https://${GetParentResourceName()}/act`, {
    method: 'POST',
    body: JSON.stringify({ pos, item, variant }),
  });
};