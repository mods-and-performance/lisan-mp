// vimp nui: run in every resource page before its own scripts (FiveM's NUI environment).
// - GetParentResourceName()
// - fetch / XMLHttpRequest to https://<resource>/<callback> go to the resource's RegisterNUICallback
//   (through the root page and the game), and resolve with what the Lua callback answered
// - nui://<res>/<file> and https://cfx-nui-<res>/<file> load the resource's files
(() => {
  if (window === window.top) return;  // the root page has its own
  const host = location.hostname;
  if (!host.startsWith('nui.')) return;  // a page from elsewhere in a frame: no bridge
  const RES = host.slice(4);
  // Observe actual UI roots, including focusless notices that disappear on a timer.
  // requestAnimationFrame may be suspended while the host window is hidden.
  let lastVisible;
  function reportVisibility() {
    if (!document.body) return;
    const visible = Array.from(document.body.children).some(el => {
      if (el.matches('script,style,link,template')) return false;
      const css = getComputedStyle(el);
      return css.display !== 'none' && css.visibility === 'visible' && css.opacity !== '0';
    });
    if (visible === lastVisible) return;
    lastVisible = visible;
    parent.postMessage({ __vimpVisible: visible }, '*');
  }
  document.addEventListener('DOMContentLoaded', () => {
    new MutationObserver(reportVisibility).observe(document.body, {
      subtree: true, childList: true, attributes: true, attributeFilter: ['hidden', 'class', 'style']
    });
    reportVisibility();
  });
  window.addEventListener('load', reportVisibility);
  document.addEventListener('transitionend', reportVisibility);
  window.GetParentResourceName = () => RES;

  // FiveM's own addresses for a resource's files, made ours.
  const fix = url => {
    if (typeof url !== 'string') return url;
    let m = /^nui:\/\/([^/]+)(\/.*)?$/i.exec(url) || /^https?:\/\/cfx-nui-([^/]+)(\/.*)?$/i.exec(url);
    return m ? 'https://nui.' + m[1].toLowerCase() + (m[2] || '/') : url;
  };
  // https://<res>/<name>: a callback (a host with no dot, as FiveM pages write it).
  const target = url => {
    try {
      const u = new URL(url, location.href);
      if ((u.protocol === 'https:' || u.protocol === 'http:') && u.hostname && !u.hostname.includes('.') && u.hostname !== 'localhost')
        return { res: u.hostname, name: decodeURIComponent(u.pathname.replace(/^\//, '')) };
    } catch (e) {}
    return null;
  };

  const waiting = new Map();
  let next = 1;
  window.addEventListener('message', e => {
    const d = e.data;
    if (e.source !== window.top || !d || typeof d !== 'object' || typeof d.__vimpNuiReply !== 'number') return;
    e.stopImmediatePropagation();  // the page's own listeners never see these
    const w = waiting.get(d.__vimpNuiReply);
    if (w) { waiting.delete(d.__vimpNuiReply); w(d); }
  }, true);
  const call = (t, body) => new Promise(resolve => {
    const id = next++;
    waiting.set(id, resolve);
    window.top.postMessage({ __vimpNuiCall: id, res: t.res, name: t.name, body }, '*');
  });
  const text = b => {
    if (b == null) return Promise.resolve('');
    if (typeof b === 'string') return Promise.resolve(b);
    if (b instanceof URLSearchParams) return Promise.resolve(b.toString());
    if (typeof b.text === 'function') return b.text();
    try { return Promise.resolve(new TextDecoder().decode(b)); } catch (e) { return Promise.resolve(String(b)); }
  };

  const fetch0 = window.fetch.bind(window);
  window.fetch = (input, init) => {
    const url = typeof input === 'string' ? input : input instanceof URL ? input.href : (input && input.url) || String(input);
    const t = target(url);
    if (!t) {
      const f = fix(url);
      return fetch0(f !== url ? f : input, init);
    }
    const body = init && init.body != null ? text(init.body) : input instanceof Request ? input.text() : text(null);
    return body.then(b => call(t, b)).then(r =>
      new Response(r.ok ? r.body : '', { status: r.ok ? 200 : 404, headers: { 'Content-Type': 'application/json' } }));
  };

  const XHR = window.XMLHttpRequest;
  class NuiXHR extends XHR {
    open(method, url, ...rest) {
      this.__t = target(String(url));
      if (!this.__t) return super.open(method, fix(String(url)), ...rest);
      this.__set('readyState', 1);
      this.dispatchEvent(new Event('readystatechange'));
    }
    __set(k, v) { Object.defineProperty(this, k, { value: v, configurable: true }); }
    setRequestHeader(...a) { if (!this.__t) super.setRequestHeader(...a); }
    getResponseHeader(n) { return this.__t ? (String(n).toLowerCase() === 'content-type' ? 'application/json' : null) : super.getResponseHeader(n); }
    getAllResponseHeaders() { return this.__t ? 'content-type: application/json\r\n' : super.getAllResponseHeaders(); }
    send(body) {
      if (!this.__t) return super.send(body);
      text(body).then(b => call(this.__t, b)).then(r => {
        const out = r.ok ? r.body : '';
        this.__set('status', r.ok ? 200 : 404);
        this.__set('statusText', r.ok ? 'OK' : 'Not Found');
        this.__set('responseText', out);
        let resp = out;
        if (this.responseType === 'json') { try { resp = JSON.parse(out); } catch (e) { resp = null; } }
        this.__set('response', resp);
        this.__set('responseURL', 'https://' + this.__t.res + '/' + this.__t.name);
        this.__set('readyState', 4);
        for (const ev of ['readystatechange', 'load', 'loadend']) this.dispatchEvent(new Event(ev));
      });
    }
  }
  window.XMLHttpRequest = NuiXHR;

  // <img src="nui://...">, <link href="https://cfx-nui-...">: put right as the page is built.
  const fixEl = el => {
    for (const a of ['src', 'href']) {
      const v = el.getAttribute && el.getAttribute(a);
      if (v && fix(v) !== v) el.setAttribute(a, fix(v));
    }
  };
  new MutationObserver(list => {
    for (const m of list) {
      if (m.type === 'attributes') fixEl(m.target);
      for (const n of m.addedNodes || []) {
        if (n.nodeType !== 1) continue;
        fixEl(n);
        if (n.querySelectorAll) n.querySelectorAll('[src],[href]').forEach(fixEl);
      }
    }
  }).observe(document, { childList: true, subtree: true, attributes: true, attributeFilter: ['src', 'href'] });
})();
