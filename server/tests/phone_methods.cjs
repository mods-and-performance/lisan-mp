// Run offline from builtin_pages. Expand the dynamic social router and action descriptors.
const fs = require('node:fs');
const path = require('node:path');
const assert = require('node:assert/strict');
const root = path.resolve(__dirname, '../builtin');
const read = file => fs.readFileSync(path.join(root, file), 'utf8');
const html = read('lisan-phone/html/index.html');
const scripts = fs.readdirSync(path.join(root, 'lisan-phone/html'))
  .filter(f => f.endsWith('.js')).map(f => read('lisan-phone/html/' + f)).join('\n');
// Classic scripts share a global scope in the phone page.
new (require('node:vm').Script)(scripts);
assert.equal([...html.matchAll(/data-app="/g)].length, 13);
const client = read('lisan-phone/client/main.lua');
const handlers = new Set();
for (const resource of ['phone', 'property', 'business', 'garages', 'social']) {
  const dir = 'lisan-' + resource + '/server';
  for (const file of fs.readdirSync(path.join(root, dir)).filter(f => f.endsWith('.lua'))) {
    const source = read(dir + '/' + file);
    for (const [, name] of source.matchAll(/(?:method\s*==\s*|S\.method\()'([\w.]+)'/g)) handlers.add(name);
    const loop = source.match(/ipairs\(\{([^}]+)\}\) do\s+S\.method\('feed\.'\.\.op/);
    if (loop) for (const [, op] of loop[1].matchAll(/'(\w+)'/g)) handlers.add('feed.' + op);
  }
}
for (const [, callback] of scripts.matchAll(/\bpost\('([^']+)'/g))
  assert(client.includes("RegisterNUICallback('" + callback + "'"), callback);
for (const [, id] of scripts.matchAll(/getElementById\('([^']+)'\)/g))
  assert(html.includes('id="' + id + '"'), 'Missing phone element ' + id);
const methods = new Set();
for (const [, method] of scripts.matchAll(/'([a-z]+(?:\.[a-z]+)+)'/g)) methods.add(method);
for (const [, method] of scripts.matchAll(/\brpc\('([^']+)'/g)) methods.add(method);
const social = read('lisan-phone/html/social.js');
for (const [, page] of html.matchAll(/data-social="(\w+)"/g)) {
  methods.add(page + (page === 'calls' ? '.history' : '.list'));
  const block = social.split("if (page === '" + page + "') {")[1];
  assert(block, page);
  for (const [, op] of block.split('\n  }')[0].matchAll(/\bsend\('(\w+)'/g)) methods.add(page + '.' + op);
}
const tour = fs.readFileSync(path.join(__dirname, '../src/phone_e2e_tests.rs'), 'utf8');
for (const name of methods) {
  assert(handlers.has(name), 'No server handler for ' + name);
  assert(tour.includes("'" + name + "'"), 'No phone RPC test for ' + name);
}
for (const [, op] of social.matchAll(/\bact\('(\w+)'/g))
  assert(tour.includes("'" + op + "'"), 'Untested market or race action ' + op);
for (const [, action] of scripts.matchAll(/\badd\([^\n]+?, '(\w+)'[,)]/g))
  assert(tour.includes("'" + action + "'") || tour.includes(JSON.stringify(action)), 'Untested service action ' + action);
console.log(methods.size + ' phone methods checked');
