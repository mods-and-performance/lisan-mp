const RES = GetParentResourceName();
const post = (name, data) => fetch(`https://${RES}/${name}`, { method: 'POST', body: JSON.stringify(data) });

// jQuery's $.post goes through XMLHttpRequest: the bridge answers those too.
function xhrPost(name, data) {
  return new Promise(resolve => {
    const x = new XMLHttpRequest();
    x.open('POST', `https://${RES}/${name}`);
    x.setRequestHeader('Content-Type', 'application/json');
    x.onload = () => resolve(x.responseText);
    x.send(JSON.stringify(data));
  });
}

window.addEventListener('message', async e => {
  const d = e.data;
  if (d.action !== 'show') return;
  document.getElementById('text').textContent = d.text;
  document.getElementById('box').classList.remove('hidden');
  const shown = await xhrPost('shown', { text: d.text });
  const missing = await post('no-such-callback', {});
  await post('report', { what: `missing:${missing.status} shown:${shown}` });
});

document.getElementById('btn').addEventListener('click', () => post('clicked', {}));

post('ready', { from: 'page', res: RES }).then(r => r.json()).then(j => console.log('ready answered', j));
