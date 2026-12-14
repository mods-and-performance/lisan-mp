const menu = document.querySelector('main');
const choices = Array.from(menu.querySelectorAll('button'));
let index = 0;
function focus(i) {
    index = (i + choices.length) % choices.length;
    choices[index].focus();
}
function choose(name) {
    if (menu.hidden) return;
    menu.hidden = true;
    fetch('https://' + GetParentResourceName() + '/choose', {
        method: 'POST', headers: {'Content-Type':'application/json'}, body: JSON.stringify({name})
    }).catch(() => { menu.hidden = false; focus(index); });
}
choices.forEach((button, i) => {
    button.onmouseenter = () => focus(i);
    button.onclick = () => choose(button.value);
});
window.addEventListener('message', ({data}) => {
    if (data.action !== 'emotes') return;
    menu.hidden = !data.open;
    if (data.open) focus(index);
});
window.addEventListener('keydown', e => {
    if (menu.hidden) return;
    switch (e.key) {
        case 'ArrowUp': case 'ArrowLeft': focus(index - 1); break;
        case 'ArrowDown': case 'ArrowRight': focus(index + 1); break;
        case 'Enter': if (!e.repeat) choose(choices[index].value); break;
        case 'Escape': choose(); break;
        default: return;
    }
    e.preventDefault();
});
