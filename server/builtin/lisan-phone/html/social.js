// Bayline and companion apps share the phone's list navigation and RPC transport.
let selectedPhoto = null;
let socialPage;
let socialRequest = 0;
const socialList = document.getElementById('social-list');
const socialNames = { calls:'Calls', feed:'Bayline', gallery:'Camera roll', events:'Events', market:'Market', races:'Races' };
const socialTime = at => new Date(at * 1000).toLocaleString();

function socialNotice(n) {
  if (n.kind === 'social') showToast(n.title + ' \u00b7 ' + n.body);
  if (n.kind !== 'call') return;
  showToast(n.with + ' \u00b7 ' + (n.status || n.state));
  if (socialPage === 'calls' && socialList.closest('.active')) loadSocial('calls');
}

function snapshot(pic) {
  const card = el('div', 'snapshot');
  const arrow = el('div', '', '\u25b2');
  arrow.style.transform = 'rotate(' + (-pic.heading) + 'deg)';
  card.style.backgroundPosition = (-pic.x % 28) + 'px ' + (pic.y % 28) + 'px';
  card.append(arrow, el('small', '', '#' + pic.id + ' \u00b7 ' + Math.round(pic.x) + ', ' +
    Math.round(pic.y) + ' \u00b7 ' + Math.round(pic.heading) + '\u00b0 \u00b7 ' + socialTime(pic.at)));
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
  if (!res.ok) {
    row(res.error || 'Unavailable');
    return bindFocusListForView('social');
  }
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
        const sibling = li.parentElement.children[Number(li.dataset.idx) + (e.key === 'ArrowUp' ? -1 : 1)];
        if (sibling && sibling.dataset.idx !== undefined) focusListRow(sibling);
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
      row(c.with + ' \u00b7 ' + c.state);
      if (c.direction === 'in' && c.state === 'ringing') {
        row('Answer', () => send('answer'));
        row('Decline', () => send('decline'));
      } else row('Hang up', () => send('hangup'));
    } else {
      const to = field('Name or player ID');
      row('Call', () => send('dial', {to:to.value}));
    }
    for (const r of Object.values(data.calls || {})) {
      row(r.direction + ' \u00b7 ' + r.name + ' \u00b7 ' + r.status + ' \u00b7 ' + r.seconds + 's \u00b7 ' + socialTime(r.at),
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
      const li = row('#' + r.id + ' ' + r.name + ' \u00b7 ' + socialTime(r.at) + (r.bio ? ' \u00b7 ' + r.bio : ''),
        () => loadSocial(page,{author:r.id}));
      li.append(el('p','',(r.parent ? '\u21b3 #' + r.parent + ' ' : '') + r.body));
      if (r.photo) li.append(snapshot(r.photo));
      row('\u2665 ' + r.likes, () => send('like',{id:r.id}));
      if (!r.parent) row('Reply with draft', () => compose(r.id));
      row('Report' + (r.reports ? ' \u00b7 ' + r.reports : ''), () => send('report',{id:r.id}));
      if (r.canDelete) row('Delete', () => send('delete',{id:r.id}));
    }
  }
  if (page === 'events') {
    const text = field('Event name and meeting place');
    const minutes = field('Starts in minutes');
    row('Host a party at my current home', () => send('party'));
    row('Schedule', () => send('create',{text:text.value,minutes:minutes.value}));
    for (const r of rows) {
      row(r.title + (r.at ? ' \u00b7 ' + socialTime(r.at) + ' \u00b7 ' + r.guests + ' going' : ''));
      if (r.id && r.at * 1000 > Date.now()) row(r.going ? 'Withdraw RSVP' : 'RSVP', () => send('rsvp',{id:r.id}));
    }
  }
  if (page === 'market') {
    const text = field('Item name or stored vehicle ID');
    const price = field('Bank price ($)');
    for (const vehicle of [false,true]) row(vehicle ? 'List car' : 'List one item',
      () => send('create',{vehicle,text:text.value,price:price.value}));
    for (const r of rows) {
      row(r.item + ' \u00b7 $' + r.price + ' \u00b7 ' + r.seller + ' \u00b7 fee $' + r.fee + (r.buyer ? ' \u00b7 ' + r.buyer : ''));
      const act = op => send('act',{id:r.id,op});
      if (r.buyer) row(r.confirmed ? 'Waiting for other party' : 'Confirm handover', r.confirmed ? null : () => act('confirm'));
      if (r.mine || r.buyer) row('Cancel sale', () => act('cancel'));
      else row(r.price === 0 ? 'Claim free postcard' : 'Reserve for $' + r.price, () => act('reserve'));
    }
  }
  if (page === 'races') {
    const text = field('Race name');
    const fee = field('Entry fee ($)');
    row('Create course', () => send('create',{text:text.value,fee:fee.value || 0}));
    for (const r of rows) {
      row(r.title + ' \u00b7 ' + r.state + ' \u00b7 ' + r.points + ' points \u00b7 pot $' + r.pot);
      const act = op => send('act',{id:r.id,op});
      if (r.mine && r.state === 'draft') {
        row('Add checkpoint here', () => act('point'));
        row('Publish course', () => act('publish'));
      }
      if (r.state === 'open') {
        if (!r.joined) row('Join for $' + r.fee, () => act('join'));
        if (r.mine) row('Start countdown', () => act('start'));
      }
      for (const result of Object.values(r.results || {})) row(result.name + ' \u00b7 ' + result.ms / 1000 + 's');
    }
  }
  if (page === 'calls' ? !Object.keys(data.calls || {}).length : !rows.length) {
    row({
      calls: 'No recent calls. Dial an online player.',
      feed: 'No posts yet. Write the first one.',
      gallery: 'No photos yet. Take a map photo here.',
      events: 'No upcoming events. Schedule one above.',
      market: 'No listings yet. List an item or a stored car.',
      races: 'No courses yet. Create one and add two checkpoints at least 20 m apart.'
    }[page]);
  }
  bindFocusListForView('social');
}
