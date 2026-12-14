// Web pages served by the board. They load nothing from outside, so they also work on the hotspot.
#pragma once

const char DASH_PAGE[] PROGMEM = R"HTML(<!doctype html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<meta name="color-scheme" content="light dark">
<link rel="icon" href="data:,">
<title>Pocket Guard</title>
<style>
:root{--page:#f9f9f9;--card:#fff;--ink:#191919;--ink2:#666;--grid:#e7e7e7;--axis:#c2c2c2;--ring:rgba(11,11,11,.10);
--series:#257de0;--good:#0aac23;--warn:#fbb315;--serious:#f18a59;--critical:#dc3c3d}
@media (prefers-color-scheme:dark){:root{--page:#0b0b0b;--card:#191919;--ink:#efefef;--ink2:#9c9c9c;--grid:#303030;--axis:#474747;--ring:rgba(255,255,255,.10);--series:#338ced}}
*{box-sizing:border-box}
body{margin:0;background:var(--page);color:var(--ink);font:16px/1.45 system-ui,-apple-system,"Segoe UI",sans-serif;padding-bottom:76px}
main{max-width:560px;margin:0 auto;padding:12px}
header{display:flex;justify-content:space-between;align-items:center;margin:4px 2px 12px}
h1{font-size:20px;margin:0}
h2{font-size:14px;margin:0 0 10px;color:var(--ink2);font-weight:600}
.card{background:var(--card);border:1px solid var(--ring);border-radius:14px;padding:14px;margin-bottom:12px}
.muted{color:var(--ink2);font-size:14px}
.row{display:flex;flex-wrap:wrap;gap:8px}
button{font:inherit;color:inherit;background:transparent;border:1px solid var(--axis);border-radius:10px;padding:8px 14px;min-height:44px;cursor:pointer}
button.on{border-color:var(--series);color:var(--series);font-weight:600}
.compact{gap:6px}
.compact button{font-size:14px;padding:6px 10px;min-height:40px}
#status{display:flex;gap:14px;align-items:center;border-left:8px solid var(--axis)}
#icon{font-size:32px;width:44px;text-align:center}
#title{font-size:23px;font-weight:700;line-height:1.2}
#chart{position:relative;touch-action:pan-y}
#chart svg{display:block;width:100%}
#chart text{fill:var(--ink2);font-size:12px}
#tip{position:absolute;top:0;pointer-events:none;background:var(--card);border:1px solid var(--axis);border-radius:8px;padding:2px 8px;font-size:13px;white-space:nowrap;display:none}
.tiles{display:grid;grid-template-columns:repeat(3,1fr);gap:8px;text-align:center;font-size:13px}
.tiles b{display:block;font-size:28px}
.chip{display:inline-flex;gap:8px;align-items:center;border:1px solid var(--ring);border-radius:99px;padding:6px 12px}
.dot{width:10px;height:10px;border-radius:50%;border:2px solid var(--axis)}
.dot.home{background:var(--good);border-color:var(--good)}
.head{display:flex;justify-content:space-between;gap:8px;align-items:baseline}
.badge{display:inline-block;margin:4px 6px 0 0;font-size:12px;border:1px solid var(--axis);border-radius:6px;padding:1px 6px}
.badge.alert{border-color:var(--critical);border-width:2px}
.mac{font-size:12px;color:var(--ink2);margin:4px 0 10px}
details{margin-top:6px}
summary{cursor:pointer;color:var(--series);font-size:14px}
code{background:var(--page);border:1px solid var(--ring);border-radius:6px;padding:1px 6px;font-size:13px;overflow-wrap:anywhere}
ol{padding-left:20px;margin:8px 0}
li{margin-bottom:6px}
a{color:var(--series)}
nav{position:fixed;left:0;right:0;bottom:0;display:flex;background:var(--card);border-top:1px solid var(--ring)}
nav button{flex:1;border:0;border-radius:0;min-height:60px;color:var(--ink2);border-top:3px solid transparent}
nav button.on{color:var(--ink);border-top-color:var(--series)}
#toast{position:fixed;left:12px;right:12px;bottom:76px;margin:0 auto;max-width:536px;background:var(--ink);color:var(--page);border-radius:10px;padding:10px 14px;display:none;white-space:pre-wrap}
</style>
</head>
<body>
<main>
<header><h1>Pocket Guard</h1><span id="live" class="muted">connecting...</span></header>

<section id="home">
  <div class="card" id="status">
    <div id="icon">&#8987;</div>
    <div><div id="title">Connecting</div><div id="sub" class="muted"></div></div>
  </div>
  <div class="card">
    <h2>Movement, last 2 minutes</h2>
    <div id="chart"><div id="tip"></div></div>
    <div class="muted">When the blue line goes above the dashed line, that is movement.</div>
    <details><summary>Show as a list</summary><div id="asList" class="muted"></div></details>
  </div>
  <div class="card"><h2>Who's home</h2><div id="people" class="row"></div></div>
  <div class="card">
    <h2>Today</h2>
    <div class="tiles">
      <div><b id="tm">-</b>movements</div>
      <div><b id="td">-</b>new devices</div>
      <div><b id="th">-</b>fake-door visits</div>
    </div>
  </div>
  <div class="card">
    <h2>Controls</h2>
    <div class="row"><button id="bMotion">Sensor</button><button id="bAway">Away mode</button></div>
    <div class="row" style="margin-top:8px">
      <button data-c="motion calibrate">Relearn the room</button>
      <button data-c="motion less">Less sensitive</button>
      <button data-c="motion more">More sensitive</button>
    </div>
  </div>
</section>

<section id="devices" hidden>
  <div class="card muted">Name each device once. Turn on <b>Family phone</b> for phones that leave the house with a person: that powers "Who's home" and Away mode.</div>
  <div id="list"></div>
</section>

<section id="activity" hidden><div id="events"></div></section>

<section id="learn" hidden>
  <div class="card"><h2>Missions</h2><div id="missions"></div></div>
  <div class="card">
    <h2>What is this? Like you're 5</h2>
    <p>A tiny guard dog lives in a chip. It has no eyes, and it does four jobs.</p>
    <ol>
      <li>It knows who is on your Wi-Fi. If a stranger joins, it barks.</li>
      <li>It feels movement. Wi-Fi fills the room like ripples in a bathtub, and a person walking through makes them wobble.</li>
      <li>It keeps a fake door with nothing behind it. Only a sneaky person would try it.</li>
      <li>It tells you by sending a message to your phone.</li>
    </ol>
  </div>
  <div class="card">
    <h2>What is this? For a computer student</h2>
    <ol>
      <li><b>Start:</b> the ESP32 joins your Wi-Fi, opens its own hotspot and gets the time from the internet.</li>
      <li><b>Device watch:</b> it sends ARP requests to every address on your network, like <code>nmap -sn</code>, and compares the MAC addresses with your trusted list.</li>
      <li><b>Movement:</b> it pings the router 20 times a second and reads CSI, which describes how the signal arrived. It learns a still room, then flags differences.</li>
      <li><b>Honeypot:</b> a fake router login (port 8080) and fake telnet (port 23) record anyone who tries them.</li>
      <li><b>Alerts:</b> this dashboard and Telegram.</li>
    </ol>
    <p class="muted">It cannot read what anyone does online, say who moved or where, or catch someone who copies a trusted MAC address.</p>
  </div>
  <p><a href="/terminal">Advanced: open the terminal</a></p>
</section>
</main>

<nav>
  <button data-t="home" class="on">Home</button>
  <button data-t="devices">Devices</button>
  <button data-t="activity">Activity</button>
  <button data-t="learn">Learn</button>
</nav>
<div id="toast" role="status"></div>

<script>
const $ = id => document.getElementById(id);
let S = null, dataText = '', toastTimer = 0;

// Names, messages and addresses can come from strangers, so they are only ever set as text.
function el(tag, cls, text) {
  const e = document.createElement(tag);
  if (cls) e.className = cls;
  if (text !== undefined) e.textContent = text;
  return e;
}
function button(label, action, cls) {
  const b = el('button', cls, label);
  b.onclick = action;
  return b;
}
function toast(text) {
  $('toast').textContent = text;
  $('toast').style.display = 'block';
  clearTimeout(toastTimer);
  toastTimer = setTimeout(() => $('toast').style.display = 'none', 5000);
}
async function send(c) {
  try {
    const r = await fetch('/cmd', {method: 'POST', headers: {'X-Guard': '1'}, body: new URLSearchParams({c})});
    toast((await r.text()).trim());
  } catch (e) { toast('No answer from the board'); }
  await state();
  await data();
}

const word = v => v <= 0 ? 'no reading' : v < 100 ? 'still' : v < 160 ? 'faint movement' : v < 260 ? 'clear movement' : 'strong movement';

function svg(tag, attrs, text) {
  const e = document.createElementNS('http://www.w3.org/2000/svg', tag);
  for (const k in attrs) e.setAttribute(k, attrs[k]);
  if (text) e.textContent = text;
  return e;
}

let pointed = null;  // graph position under the finger or mouse

function chart() {
  const box = $('chart'), w = box.clientWidth || 320, h = 150, top = 16, bottom = 20, max = 300;
  const n = S.hist.length;
  const x = i => i * (w - 8) / (n - 1) + 4;
  const y = v => top + (h - top - bottom) * (1 - Math.min(v, max) / max);
  const pic = svg('svg', {viewBox: `0 0 ${w} ${h}`, height: h, role: 'img', 'aria-label': 'Movement over the last two minutes'});
  pic.append(svg('line', {x1: 0, x2: w, y1: y(0), y2: y(0), style: 'stroke:var(--axis)'}));
  pic.append(svg('line', {x1: 0, x2: w, y1: y(260), y2: y(260), style: 'stroke:var(--grid)'}));
  pic.append(svg('text', {x: 4, y: y(260) - 4}, 'strong'));
  const line = S.hist.map((v, i) => `${i ? 'L' : 'M'}${x(i).toFixed(1)} ${y(v).toFixed(1)}`).join('');
  pic.append(svg('path', {d: `${line}L${x(n - 1)} ${y(0)}L${x(0)} ${y(0)}Z`, style: 'fill:var(--series);fill-opacity:.12'}));
  pic.append(svg('path', {d: line, style: 'fill:none;stroke:var(--series);stroke-width:2;stroke-linejoin:round'}));
  pic.append(svg('line', {x1: 0, x2: w, y1: y(100), y2: y(100), style: 'stroke:var(--ink2);stroke-dasharray:6 4'}));
  pic.append(svg('text', {x: w - 4, y: y(100) - 4, 'text-anchor': 'end'}, 'alert line'));
  pic.append(svg('circle', {cx: x(n - 1), cy: y(S.hist[n - 1]), r: 4, style: 'fill:var(--series);stroke:var(--card);stroke-width:2'}));
  pic.append(svg('text', {x: 0, y: h - 5}, '2 min ago'));
  pic.append(svg('text', {x: w, y: h - 5, 'text-anchor': 'end'}, 'now'));
  const cross = svg('line', {y1: top, y2: y(0), style: 'stroke:var(--ink2)', visibility: 'hidden'});
  pic.append(cross);

  const tip = $('tip');
  const mark = () => {
    if (pointed === null) {
      tip.style.display = 'none';
      cross.setAttribute('visibility', 'hidden');
      return;
    }
    cross.setAttribute('x1', x(pointed));
    cross.setAttribute('x2', x(pointed));
    cross.setAttribute('visibility', 'visible');
    tip.textContent = `${n - 1 - pointed} s ago: ${word(S.hist[pointed])}`;
    tip.style.display = 'block';
    tip.style.left = Math.max(0, Math.min(w - tip.offsetWidth, x(pointed) - tip.offsetWidth / 2)) + 'px';
  };
  const point = e => {
    const r = pic.getBoundingClientRect();
    pointed = Math.max(0, Math.min(n - 1, Math.round((e.clientX - r.left - 4) / (r.width - 8) * (n - 1))));
    mark();
  };
  pic.onpointermove = point;
  pic.onpointerdown = point;
  pic.onpointerleave = e => {
    if (e.pointerType !== 'mouse') return;
    pointed = null;
    mark();
  };
  box.querySelector('svg')?.remove();
  box.prepend(pic);
  mark();

  $('asList').textContent = '';
  for (let end = n; end > 0; end -= 10) {
    const worst = Math.max(...S.hist.slice(end - 10, end));
    $('asList').append(el('div', '', `${n - end} to ${n - end + 10} s ago: ${word(worst)}`));
  }
}

function home() {
  const looks = {
    off:      ['⏸', 'Movement sensor is off', 'var(--axis)'],
    starting: ['⌛', 'Starting the sensor', 'var(--axis)'],
    learning: ['⌛', 'Learning the room', 'var(--series)'],
    failed:   ['⚠', 'Could not learn the room', 'var(--warn)'],
    quiet:    ['✓', 'All quiet', 'var(--good)'],
    moving:   ['🚶', 'Movement!', 'var(--serious)']
  }[S.motion];
  $('icon').textContent = looks[0];
  $('title').textContent = looks[1];
  $('status').style.borderLeftColor = looks[2];
  $('sub').textContent = S.motion === 'learning' ? `Leave the room still: ${S.left ? S.left + ' s left' : 'almost done'}`
    : S.motion === 'failed' ? 'It tries again by itself. Keep the room still.'
    : S.last || 'No movement since the board started';
  chart();

  $('people').textContent = '';
  if (!S.people.length) $('people').append(el('span', 'muted', 'No family phones yet. Open Devices and turn on "Family phone".'));
  S.people.forEach(p => {
    const chip = el('span', 'chip');
    chip.append(el('span', p.s === 1 ? 'dot home' : 'dot'), el('span', '', `${p.n}: ${['checking', 'home', 'away'][p.s]}`));
    $('people').append(chip);
  });
  $('tm').textContent = S.today[0];
  $('td').textContent = S.today[1];
  $('th').textContent = S.today[2];
  const on = S.motion !== 'off';
  $('bMotion').textContent = on ? 'Sensor: on' : 'Sensor: off';
  $('bMotion').className = on ? 'on' : '';
  $('bMotion').onclick = () => send(on ? 'motion off' : 'motion on');
  $('bAway').textContent = S.away ? 'Movement alerts: only when nobody is home' : 'Movement alerts: always';
  $('bAway').className = S.away ? 'on' : '';
  $('bAway').onclick = () => send(S.away ? 'away off' : 'away on');
}

function devices(list) {
  $('list').textContent = '';
  if (!list.length) $('list').append(el('div', 'card muted', 'Looking for devices. The first check takes about 20 seconds.'));
  list.sort((a, b) => a.trusted - b.trusted || a.ip.localeCompare(b.ip, undefined, {numeric: true})).forEach(d => {
    const card = el('div', 'card'), head = el('div', 'head');
    head.append(el('b', '', d.name), el('span', 'muted', d.ago < 90 ? 'here now' : `seen ${Math.round(d.ago / 60)} min ago`));
    card.append(head);
    if (!d.trusted) card.append(el('span', 'badge alert', '⚠ Not on your list. Is this yours?'));
    if (d.person) card.append(el('span', 'badge', 'Family phone'));
    card.append(el('div', 'mac', `${d.ip} · ${d.mac}${d.shared ? ' · shares its MAC with another address' : ''}`));
    const row = el('div', 'row compact');
    row.append(button(d.named ? 'Rename' : 'Name', () => {
      const name = prompt('Name for this device', d.named ? d.name : '');
      if (name !== null) send(`name ${d.i} ${name}`);
    }));
    row.append(button(d.person ? '✓ Family phone' : 'Family phone', () => send(`person ${d.i} ${d.person ? 'off' : 'on'}`), d.person ? 'on' : ''));
    row.append(d.trusted ? button('Alert again', () => send(`forget ${d.i}`)) : button("It's mine", () => send(`trust ${d.i}`)));
    card.append(row);
    $('list').append(card);
  });
}

const KINDS = [
  ['🛡', 'A note from Pocket Guard itself.'],
  ['📱', 'A device joined your Wi-Fi that is not on your list. If it is not yours, someone may know your Wi-Fi password, so change it. Real term: rogue device detection. An attacker on your Wi-Fi can scan and attack your other devices.'],
  ['🏠', 'A family phone started answering on your Wi-Fi again. Real term: presence detection with ARP.'],
  ['👋', 'A family phone has not answered for 10 minutes. Real term: presence detection with ARP. An attacker on the same Wi-Fi can use this trick to learn when you are out.'],
  ['🚶', 'The Wi-Fi signal changed the way it does when a body moves through it. Real term: CSI (channel state information) sensing. Researchers use it to study activity through walls, which is why radio signals are a privacy topic.'],
  ['🚪', 'Nothing real lives behind the fake door, so a visit means something is looking around your network. Real term: honeypot. Attackers scan for open ports and login pages; a honeypot turns that into an alarm.'],
  ['🔑', 'Someone typed a username and password into your fake login. Real term: credential guessing. Only the password length is recorded. Attackers try defaults such as admin/admin, so change default passwords.']
];

function activity(list) {
  const open = new Set([...document.querySelectorAll('#events details[open]')].map(d => d.dataset.k));
  $('events').textContent = '';
  if (!list.length) $('events').append(el('div', 'card muted', 'Nothing has happened yet.'));
  list.forEach(e => {
    const card = el('div', 'card'), head = el('div', 'head');
    head.append(el('b', '', `${KINDS[e.k][0]} ${e.x}`), el('span', 'muted', `${e.at} ${e.day}`));
    card.append(head);
    if (e.k) {
      const d = el('details');
      d.dataset.k = e.at + e.x;
      d.open = open.has(d.dataset.k);
      d.append(el('summary', '', 'What does this mean?'), el('p', 'muted', KINDS[e.k][1]));
      card.append(d);
    }
    $('events').append(card);
  });
}

function missions() {
  const ip = S.ip || location.hostname;
  const list = [
    ['Knock on the fake door', `Open http://${ip}:8080 and sign in with a made-up name and password.`, 'You are the intruder. Then look in Activity to see what the defender saw.'],
    ['Scan like an attacker', `On Kali, run: nmap -sV -p 23,8080 ${ip}`, 'This finds open ports and asks what runs on them. The honeypot notices.'],
    ['Set off the new-device alarm', 'In Devices, tap "Alert again" on your phone and wait up to a minute.', 'This is what you would see if a stranger joined your Wi-Fi.'],
    ['Sneak past the sensor', 'Tap Start, get in position within 8 seconds, then cross the room during the next 20 seconds without being noticed.', 'Red teams test whether a sensor can be beaten. Slow and smooth is the trick to try.']
  ];
  const k = S.sneak, live = k.s === 1 ? `Get ready: ${k.left} s` : k.s === 2 ? `GO! ${k.left} s left`
    : k.s === 3 ? (k.caught ? 'The sensor noticed you. Try slower.' : 'You got past it!') : '';
  const text = JSON.stringify([S.missions, live, ip]);
  if ($('missions').dataset.v === text) return;
  $('missions').dataset.v = text;
  $('missions').textContent = '';
  list.forEach((m, i) => {
    const box = el('div');
    box.style.marginBottom = '14px';
    box.append(el('b', '', `${S.missions & (1 << i) ? '✅' : '○'} ${m[0]}`), el('div', '', m[1]), el('div', 'muted', m[2]));
    if (i === 3) {
      if (live) box.append(el('p', '', live));
      if (k.s !== 1 && k.s !== 2) box.append(button('Start', () => send('sneak')));
    }
    $('missions').append(box);
  });
}

async function state() {
  try {
    const r = await fetch('/state', {cache: 'no-store'});
    if (!r.ok) throw 0;
    S = await r.json();
    $('live').textContent = S.safe ? 'safe mode' : '● live';
    home();
    missions();
  } catch (e) { $('live').textContent = 'board not reachable'; }
}

async function data() {
  try {
    const r = await fetch('/data', {cache: 'no-store'});
    if (!r.ok) return;
    const text = await r.text();
    // "seen x seconds ago" changes all the time; redraw only when something visible changed.
    const shown = text.replace(/"ago":(\d+)/g, (m, a) => '"ago":' + (a < 90 ? 0 : Math.round(a / 60)));
    if (shown === dataText) return;
    dataText = shown;
    const d = JSON.parse(text);
    devices(d.devices);
    activity(d.events);
  } catch (e) {}
}

document.querySelectorAll('nav button').forEach(b => b.onclick = () => {
  document.querySelectorAll('nav button').forEach(o => o.classList.toggle('on', o === b));
  document.querySelectorAll('section').forEach(s => s.hidden = s.id !== b.dataset.t);
  if (S) chart();
  scrollTo(0, 0);
});
document.querySelectorAll('button[data-c]').forEach(b => b.onclick = () => send(b.dataset.c));

// One request at a time: the board serves one visitor at a time.
let tick = 0;
async function loop() {
  if (!document.hidden) {
    await state();
    if (tick++ % 4 === 0) await data();
  }
  setTimeout(loop, 1200);
}
loop();
</script>
</body>
</html>)HTML";

const char TERM_PAGE[] PROGMEM = R"HTML(<!doctype html>
<meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>Pocket Guard terminal</title>
<style>
body{background:#0b0f0c;color:#3f6;font:14px/1.5 monospace;margin:0;padding:12px}
pre{white-space:pre-wrap;margin:0;font:inherit}
form{display:flex;gap:8px}
input{flex:1;background:transparent;border:0;outline:0;color:inherit;font:inherit}
a{color:inherit}
</style>
<a href="/">back to dashboard</a>
<pre id="out">Pocket Guard. Type help and press enter.
</pre>
<form id="f"><span>$</span><input id="c" autocomplete="off" autocapitalize="off" autofocus></form>
<script>
f.onsubmit = async e => {
  e.preventDefault();
  const cmd = c.value;
  c.value = '';
  out.textContent += '$ ' + (cmd.startsWith('telegram ') && cmd.length > 30 ? 'telegram (token hidden)' : cmd) + '\n';
  try {
    const r = await fetch('/cmd', {method: 'POST', headers: {'X-Guard': '1'},
                                   body: new URLSearchParams({c: cmd})});
    // textContent, never innerHTML: a network name can contain HTML or script.
    out.textContent += await r.text();
  } catch (err) {
    out.textContent += 'no answer from the board\n';
  }
  scrollTo(0, document.body.scrollHeight);
};
</script>)HTML";

const char HONEY_PAGE[] PROGMEM = R"HTML(<!doctype html>
<meta name="viewport" content="width=device-width,initial-scale=1"><title>Device Administration</title>
<body style="font-family:sans-serif;max-width:280px;margin:40px auto">
<h3>Device Administration</h3>
<form method="post" action="/login">
<p><input name="user" placeholder="Username">
<p><input name="pass" type="password" placeholder="Password">
<p><button>Sign in</button>
</form>)HTML";
