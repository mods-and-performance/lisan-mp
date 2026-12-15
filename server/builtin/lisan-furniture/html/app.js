const root = document.getElementById('root');
const title = document.getElementById('title');
const amountRow = document.getElementById('amountRow');
const wallet = document.getElementById('wallet');
let kind = 'storage';

window.addEventListener('message', (e) => {
  const d = e.data || {};
  if (d.action === 'open') {
    kind = d.kind;
    title.textContent = kind === 'safe' ? 'Safe' : 'Storage';
    amountRow.classList.toggle('hidden', kind !== 'safe');
    wallet.classList.toggle('hidden', kind !== 'safe');
    document.getElementById('status').textContent = '';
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