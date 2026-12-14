// Runs the dashboard on your computer with made-up data, so you can look around without a board.
//   node tools/preview-dashboard.mjs        then open http://localhost:8123
import {createServer} from 'node:http';
import {readFileSync} from 'node:fs';

const ui = readFileSync(new URL('../firmware/pocket_guard/ui.h', import.meta.url), 'utf8');
const page = ui.match(/DASH_PAGE\[\] PROGMEM = R"HTML\(([\s\S]*?)\)HTML";/)[1];
const port = Number(process.env.PORT) || 8123;

// Two minutes of movement readings: a still room with two walks through it. 100 is the alert line.
const bump = (i, at, height, width) => height * Math.exp(-(((i - at) / width) ** 2));
const hist = Array.from({length: 120}, (_, i) =>
  Math.round(42 + 11 * Math.sin(i / 3.1) + 7 * Math.sin(i * 1.7) + bump(i, 62, 170, 5) + bump(i, 104, 100, 3.5)));

const state = {
  motion: 'quiet', left: 0, hist, last: 'Clear movement, lasted 8 s at 7:06 pm',
  people: [{n: "Mom's phone", s: 1}, {n: "Dad's phone", s: 2}],
  today: [6, 1, 1], away: false, safe: false, ip: '192.168.0.50', missions: 3,
  sneak: {s: 0, left: 0, caught: false},
};

const device = (i, name, last, extra) => ({
  i, name, named: false, person: false, trusted: true, shared: false,
  ip: `192.168.0.${last}`, mac: `02:00:00:00:00:${String(last).padStart(2, '0')}`, ago: 5, ...extra,
});
const event = (k, at, x) => ({k, at, day: '14 Dec', x});

const data = {
  devices: [
    device(1, 'Your router (.1)', 1),
    device(2, "Mom's phone", 12, {named: true, person: true}),
    device(3, 'My laptop', 15, {named: true}),
    device(4, "Dad's phone", 18, {named: true, person: true, ago: 2760}),
    device(5, 'Phone or laptop (.23)', 23, {trusted: false}),
  ],
  events: [
    event(4, '7:06 pm', 'Clear movement, lasted 8 s'),
    event(2, '6:58 pm', "Mom's phone came home"),
    event(6, '6:41 pm', "My laptop tried to sign in to the fake router as 'admin' (password of 8 characters)"),
    event(5, '6:40 pm', 'My laptop opened your fake router page'),
    event(3, '6:20 pm', "Dad's phone left home"),
    event(1, '5:12 pm', 'New device on your Wi-Fi: Phone or laptop (.23). Is it yours?'),
    event(0, '9:02 am', 'Room learned. Watching for movement.'),
  ],
};

createServer((req, res) => {
  const send = (type, body) => res.writeHead(200, {'Content-Type': `${type}; charset=utf-8`}).end(body);
  if (req.url === '/') return send('text/html', page);
  if (req.url === '/state') return send('application/json', JSON.stringify(state));
  if (req.url === '/data') return send('application/json', JSON.stringify(data));
  if (req.url === '/cmd') return send('text/plain', 'This is a preview with made-up data, so buttons do nothing.');
  res.writeHead(404).end();
}).listen(port, '127.0.0.1', () => console.log(`Dashboard preview: http://localhost:${port}`));
