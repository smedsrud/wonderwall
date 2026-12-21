// Hello applet: what WonderWall gives an applet, used in a few lines.
//
// - Options from the catalog come as the page's query (key=value): here
//   name=<who to greet>. WonderWall adds cell=<number> and textSize=<px>.
// - Each cell has its own browser profile, so localStorage survives a
//   restart of the cell: here, how many times it has started.
// - The window fills the cell: follow resize.
'use strict';

const query = new URLSearchParams(location.search);
const name = query.get('name') || 'world';
const cell = query.get('cell');

document.getElementById('greeting').textContent = 'Hello, ' + name + '!';
document.getElementById('cell').textContent = cell ? 'Cell ' + cell : 'Not in WonderWall (opened directly)';

// localStorage: remembered between starts of this cell.
const starts = Number(localStorage.getItem('starts') || 0) + 1;
localStorage.setItem('starts', String(starts));
document.getElementById('starts').textContent = 'Started ' + starts + (starts === 1 ? ' time' : ' times');

function showSize() {
  const textSize = query.get('textSize') ||
    getComputedStyle(document.documentElement).getPropertyValue('--ww-body').trim() || '?';
  document.getElementById('details').textContent =
    innerWidth + ' × ' + innerHeight + ' px · text ' + textSize;
}

function tick() {
  document.getElementById('time').textContent = new Date().toLocaleTimeString('en-GB');
}

showSize();
tick();
addEventListener('resize', showSize);
setInterval(tick, 1000);
