const panel = document.querySelector('main'), lists = document.querySelector('#lists');
const statusLine = document.querySelector('footer');
const post = (name, data = {}) => fetch('https://' + GetParentResourceName() + '/' + name,
  {method:'POST', headers:{'Content-Type':'application/json'}, body:JSON.stringify(data)});
let pending, seq = 0, column = 0, index = 0;
function request(action, car, item) {
  if (pending) return;
  const id = Date.now() + '-' + ++seq;
  pending = id;
  statusLine.textContent = 'Updating…';
  post('request', {id, action, car, item});
  setTimeout(() => {
    if (pending === id) {
      pending = null;
      lists.replaceChildren();
      statusLine.textContent = 'No reply. Reopen inventory to refresh.';
    }
  }, 6000);
}
function select(col, row) {
  const choices = lists.children[col]?.querySelectorAll('button');
  if (!choices?.length) return false;
  column = col;
  index = Math.max(0, Math.min(row, choices.length - 1));
  choices[index].focus();
  return true;
}
function render({car, items}, error) {
  lists.replaceChildren();
  for (const trunk of car ? [false,true] : [false]) {
    const section = document.createElement('section');
    lists.append(section);
    const title = document.createElement('h2');
    title.textContent = trunk ? 'Trunk · #' + car : 'Backpack';
    section.append(title);
    for (const row of Object.values(items || {})) {
      if (!!row.trunk !== trunk) continue;
      for (let i = 0; i < (row.stack ? 1 : row.count); i++) {
        const button = document.createElement('button');
        button.textContent = row.label;
        if (row.stack) {
          const count = document.createElement('strong');
          count.textContent = '×' + row.count;
          button.append(count);
        }
        const position = section.childElementCount - 1;
        button.onfocus = () => {column = Number(trunk); index = position;};
        button.onclick = () => car && request(trunk ? 'withdraw' : 'deposit', car, row.name);
        section.append(button);
      }
    }
    if (section.childElementCount === 1) section.append('Empty');
  }
  select(column,index) || select(0,0) || select(1,0);
  statusLine.textContent = error || (car ? 'Arrow keys to browse · Enter to move one' : 'Stand behind your unlocked car and reopen to access the trunk.');
}
let toastTimer;
window.onmessage = ({data}) => {
  if (data.action === 'notice') {
    const toast = document.querySelector('aside');
    toast.textContent = data.message;
    toast.hidden = false;
    clearTimeout(toastTimer);
    toastTimer = setTimeout(() => { toast.hidden = true; }, 3000);
  }
  if (data.action === 'visibility') {
    panel.hidden = !data.open;
    pending = null;
    lists.replaceChildren();
    if (data.open) request('open');
  } else if (data.action === 'view' && pending === data.id) {
    pending = null;
    render(data.view, data.error);
  }
};
document.querySelector('#close').onclick = () => post('close');
window.onkeydown = e => {
  if (panel.hidden) return;
  if (e.key === 'Escape') post('close');
  if (!e.key.startsWith('Arrow')) return;
  e.preventDefault();
  if (e.key === 'ArrowLeft' || e.key === 'ArrowRight') select(Number(e.key === 'ArrowRight'),index);
  else select(column,index + (e.key === 'ArrowUp' ? -1 : 1));
};
