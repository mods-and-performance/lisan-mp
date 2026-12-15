// Bayline and companion apps share the phone's list navigation and RPC transport.
let selectedPhoto = null;
let socialPage;
let socialRequest = 0;
const socialList = document.getElementById('social-list');
const socialNames = { calls:'Calls', feed:'Bayline', gallery:'Camera roll', events:'Events', market:'Market', races:'Races' };
const socialTime = at => new Date(at * 1000).toLocaleString();

function socialNotice(n) {
  if (n.kind === 'social') showToast(n.title + ' ? ' + n.body);
  if (n.kind !== 'call') return;
  showToast(n.with + ' ? ' + (n.status || n.state));
  if (socialPage === 'calls' && socialList.closest('.active')) loadSocial('calls');
}

function snapshot(pic) {
  const card = el('div', 'snapshot');
  const arrow = el('div', '', '?');
  arrow.style.transform = 'rotate(' + (-pic.heading) + 'deg)';
  card.style.backgroundPosition = (-pic.x % 28) + 'px ' + (pic.y % 28) + 'px';
  card.append(arrow, el('small', '', '#' + pic.id + ' ? ' + Math.round(pic.x) + ', ' +
    Math.round(pic.y) + ' ? ' + Math.round(pic.heading) + '? ? ' + socialTime(pic.at)));
  return card;
}
function withAttachment(body) {
  return selectedPhoto ? (body + ' [photo:' + selectedPhoto + ']').trim() : body;
}
async function renderAttachment(bubble, body) {
  const match = /\[photo:(\d+)\]$/.exec(body);
  if (!match) return;
  const res = await rpc('gallery.get', {id:Number(match[1])});
  if (res.ok && res.data.id) bubble.append(snapshot(res.data));
}

async function loadSocial(page, filter = {}) {
  const request = ++socialRequest;
  socialPage = page;
  const title = document.getElementById('social-title');
  title.textContent = socialNames[page];
  socialList.replaceChildren();
  const res = await rpc(page + (page === 'calls' ? '.history' : '.list'), filter);
  if (request !== socialRequest || !socialList.closest('.active')) return;
  let index = 0;
  function row(label, run) {
    const li = el('li', run ? '' : 'static', label);
    if (run) {
      li.dataset.idx = index++;
      li.onclick = run;
    }
    socialList.append(li);
    return li;
  }
  const refresh = () => loadSocial(page);
  row('Refresh', refresh);
  if (!res.ok) return showToast(res.error || 'Unavailable');
  const data = res.data;
  const rows = Object.values(data.rows || {});
  const field = label => {
    const input = el('input');
    input.placeholder = label;
    input.setAttribute('aria-label', label);
    const li = row('', () => input.focus());
    li.append(input);
    input.onkeydown = e => {
      if (['Enter','ArrowDown','ArrowUp'].includes(e.key)) {
        e.stopPropagation();
        e.preventDefault();
        input.blur();
        focusIndex = Number(li.dataset.idx) + (e.key === 'ArrowUp' ? -1 : 1);
        refreshListFocus();
      }
    };
    return input;
  };
  let pending = false;
  async function send(op, args = {}) {
    if (pending) return;
    pending = true;
    const result = await rpc(page + '.' + op, args);
    pending = false;
    if (!result.ok) return showToast(result.error || 'Try again');
    if (op === 'post') selectedPhoto = null;
    if (request === socialRequest && socialList.closest('.active')) refresh();
  }
  if (page === 'calls') {
    const c = data.current;
    if (c) {
      row(c.with + ' ? ' + c.state);
      if (c.direction === 'in' && c.state === 'ringing') {
        row('Answer', () => send('answer'));
        row('Decline', () => send('decline'));
      } else row('Hang up', () => send('hangup'));
    } else {
      const to = field('Name or player ID');
      row('Call', () => send('dial', {to:to.value}));
    }
    for (const r of Object.values(data.calls || {})) {
      row(r.direction + ' ? ' + r.name + ' ? ' + r.status + ' ? ' + r.seconds + 's ? ' + socialTime(r.at),
        !c && r.online ? () => send('dial',{peer:r.peer}) : null);
    }
  }
  if (page === 'gallery') {
    row('Take map photo', () => send('snap'));
    row('Clear attachment', () => { selectedPhoto = null; refresh(); });
    for (const pic of rows) {
      row(selectedPhoto === pic.id ? 'Attached' : 'Attach to next post or message', () => {
        selectedPhoto = pic.id;
        showToast('Photo #' + pic.id + ' attached');
        setView('home');
      }).append(snapshot(pic));
    }
  }
  if (page === 'feed') {
    const text = field('Write a post, reply or bio');
    const compose = parent => send('post',{text:text.value,parent,photo:selectedPhoto || undefined});
    row('Publish' + (selectedPhoto ? ' with #' + selectedPhoto : ''), () => compose());
    row('Update my bio', () => send('profile',{text:text.value}));
    for (const r of rows) {
      const li = row('#' + r.id + ' ' + r.name + ' ? ' + socialTime(r.at) + (r.bio ? ' ? ' + r.bio : ''),
        () => loadSocial(page,{author:r.id}));
      li.append(el('p','',(r.parent ? '? #' + r.parent + ' ' : '') + r.body));
      if (r.photo) li.append(snapshot(r.photo));
      row('? ' + r.likes, () => send('like',{id:r.id}));
      if (!r.parent) row('Reply with draft', () => compose(r.id));
      row('Report' + (r.reports ? ' ? ' + r.reports : ''), () => send('report',{id:r.id}));
      if (r.canDelete) row('Delete', () => send('delete',{id:r.id}));
    }
  }
  if (page === 'events') {
    const text = field('Event name and meeting place');
    const minutes = field('Starts in minutes');
    row('Host a party at my current home', () => send('party'));
    row('Schedule', () => send('create',{text:text.value,minutes:minutes.value}));
    for (const r of rows) {
      row(r.title + (r.at ? ' ? ' + socialTime(r.at) + ' ? ' + r.guests + ' going' : ''));
      if (r.id) row(r.going ? 'Withdraw RSVP' : 'RSVP', () => send('rsvp',{id:r.id}));
    }
  }
  if (page === 'market') {
    const text = field('Item name or stored vehicle ID');
    const price = field('Bank price ($)');
    for (const vehicle of [false,true]) row(vehicle ? 'List car' : 'List one item',
      () => send('create',{vehicle,text:text.value,price:price.value}));
    for (const r of rows) {
      row(r.item + ' ? $' + r.price + ' ? ' + r.seller + ' ? fee $' + r.fee + (r.buyer ? ' ? ' + r.buyer : ''));
      const act = op => send('act',{id:r.id,op});
      if (r.buyer) row(r.confirmed ? 'Waiting for other party' : 'Confirm handover', () => act('confirm'));
      if (r.mine || r.buyer) row('Cancel sale', () => act('cancel'));
      else row('Reserve for $' + r.price, () => act('reserve'));
    }
  }
  if (page === 'races') {
    const text = field('Race name');
    const fee = field('Entry fee ($)');
    row('Create course', () => send('create',{text:text.value,fee:fee.value || 0}));
    for (const r of rows) {
      row(r.title + ' ? ' + r.state + ' ? ' + r.points + ' points ? pot $' + r.pot);
      const act = op => send('act',{id:r.id,op});
      if (r.mine && r.state === 'draft') {
        row('Add checkpoint here', () => act('point'));
        row('Publish course', () => act('publish'));
      }
      if (r.state === 'open') {
        if (!r.joined) row('Join for $' + r.fee, () => act('join'));
        if (r.mine) row('Start countdown', () => act('start'));
      }
      for (const result of Object.values(r.results || {})) row(result.name + ' ? ' + result.ms / 1000 + 's');
    }
  }
  bindFocusListForView('social');
}
