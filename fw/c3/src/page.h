// The settings page: static HTML + JS, talks to /api/* (main.cpp). No framework, no external files.
static const char PAGE[] = R"HTML(<!doctype html><meta charset=utf-8><meta name=viewport content="width=device-width">
<title>AmbiHack</title>
<style>
body{font-family:sans-serif;max-width:52em;margin:1em auto;padding:0 1em}fieldset{margin:1em 0}
input[type=number]{width:4.5em}label{margin-right:.8em;white-space:nowrap}td,th{padding:2px 4px}
canvas{width:100%;background:#222;cursor:crosshair}#msg{color:#a00}small{color:#555}
</style>
<h1>AmbiHack</h1>
<p><small id=st>loading...</small></p>
<canvas id=cv width=640 height=390></canvas>
<p><small>Live picture from the box with the strip drawn around it. Click a pixel to light it on the strip.
Numbers mark where each section starts.</small></p>

<fieldset><legend>Strip sections, in chain order from the data input</legend>
<table><thead><tr><th>#<th>Pixels<th>Side<th>From %<th>To %<th>Colour order<th></thead><tbody id=secs></tbody></table>
<button onclick=addSec()>Add section</button>
<p><small>Left and right: 0 % = top, 100 % = bottom. Top and bottom: 0 % = left, 100 % = right.
From &gt; to runs backwards. "dark" = a piece that stays off (behind the stand, overhang).
Pixels = driver ICs (the box strip has 3 LEDs per IC).</small></p>
<label>Depth <input type=number id=depth min=0 max=7></label><small>cells in from the screen edge to sample</small>
</fieldset>

<fieldset><legend>Output</legend>
<label><input type=checkbox id=on> on</label>
<label>Brightness <input type=number id=bright min=0 max=255></label>
<label>Smoothing <input type=number id=smooth min=1 max=20></label>
<label>Dark after no signal (ms) <input type=number id=timeout_ms min=100 max=60000></label>
</fieldset>

<fieldset><legend>LED type (one timing for the whole chain)</legend>
<select id=type onchange=setType()></select>
<label>T0H <input type=number id=t0h min=50 max=3000></label><label>T0L <input type=number id=t0l min=50 max=3000></label>
<label>T1H <input type=number id=t1h min=50 max=3000></label><label>T1L <input type=number id=t1l min=50 max=3000></label> ns
</fieldset>

<p><button onclick=post(1)>Save</button> <small>Changes apply at once; Save keeps them after a restart.</small> <span id=msg></span></p>

<fieldset><legend>Test patterns (stop after 15 s)</legend>
<input type=color id=col value="#ff0000"> <button onclick="test('fill',col.value.slice(1))">Fill</button>
<button onclick="test('chase')">Running dot</button>
<button onclick="test('ends')">Section ends</button> <small>(first pixel green, last red)</small>
<button onclick="test('off')">Stop</button>
</fieldset>

<fieldset><legend>Backup</legend>
<button onclick=exp()>Export settings</button> <label>Import <input type=file accept=.json onchange=imp(this)></label>
</fieldset>

<form method=post action=/wifi><fieldset><legend>Wi-Fi (device restarts)</legend>
<label>SSID <input name=ssid></label><label>Password <input name=pass type=password></label><button>Connect</button>
<br><small id=wifi></small></fieldset></form>

<form method=post action=/api/pw><fieldset><legend>Password for this page and the setup Wi-Fi</legend>
<input name=pw type=password placeholder="8-63 characters, empty = off"> <button>Set</button>
<small id=pwst></small></fieldset></form>

<form method=post action=/update enctype=multipart/form-data><fieldset><legend>Firmware update (.bin)</legend>
<input type=file name=fw accept=.bin><button>Upload</button></fieldset></form>

<script>
const SIDES = ['left', 'top', 'right', 'bottom', 'dark'], ORDERS = ['RGB', 'RBG', 'GRB', 'GBR', 'BRG', 'BGR'];
const TYPES = [['WS2811 (box strip)', [308, 923, 923, 308]], ['WS2812B', [400, 850, 800, 450]], ['Custom']];
const F = ['depth', 'bright', 'smooth', 'timeout_ms', 't0h', 't0l', 't1h', 't1l'], T = F.slice(4);
const $ = id => document.getElementById(id);
const cv = $('cv'), g = cv.getContext('2d'), M = 34, W = cv.width - 2 * M, H = cv.height - 2 * M;
let c, pts = [], timer;

const opts = (a, v) => a.map((t, i) => `<option value=${i}${i == v ? ' selected' : ''}>${t}</option>`).join('');
const num = (i, k, v, max) => `<input type=number min=0 max=${max} value=${v} data-i=${i} data-k=${k}>`;
function rows() {
	$('secs').innerHTML = c.sec.map((s, i) => `<tr><td>${i + 1}<td>${num(i, 0, s[0], 300)}
		<td><select data-i=${i} data-k=1>${opts(SIDES, s[1])}</select><td>${num(i, 2, s[2], 100)}<td>${num(i, 3, s[3], 100)}
		<td><select data-i=${i} data-k=4>${opts(ORDERS, s[4])}</select>
		<td><button onclick=mv(${i},-1)>&uarr;</button><button onclick=mv(${i},1)>&darr;</button><button onclick=del(${i})>&times;</button>`).join('');
}
function render() {
	F.forEach(f => $(f).value = c[f]);
	$('on').checked = c.on;
	const t = TYPES.findIndex(x => x[1] && x[1].every((v, i) => v == c[T[i]]));
	$('type').innerHTML = opts(TYPES.map(x => x[0]), t < 0 ? 2 : t);
	$('wifi').textContent = 'Now: ' + c.wifi;
	$('pwst').textContent = c.pw ? 'A password is set.' : 'No password: anyone in range can change settings.';
	rows(); geo();
}
function changed() { geo(); clearTimeout(timer); timer = setTimeout(() => post(0), 300); }
$('secs').addEventListener('input', e => { const d = e.target.dataset; c.sec[d.i][d.k] = +e.target.value; changed(); });
F.forEach(f => $(f).addEventListener('input', e => { c[f] = +e.target.value; changed(); }));
$('on').onchange = e => { c.on = e.target.checked ? 1 : 0; changed(); };
function setType() { const p = TYPES[$('type').value][1]; if (p) { T.forEach((f, i) => c[f] = p[i]); render(); changed(); } }
function mv(i, d) { const j = i + d; if (j < 0 || j >= c.sec.length) return; [c.sec[i], c.sec[j]] = [c.sec[j], c.sec[i]]; rows(); changed(); }
function del(i) { c.sec.splice(i, 1); rows(); changed(); }
function addSec() { const l = c.sec[c.sec.length - 1]; c.sec.push([10, 1, 0, 100, l ? l[4] : 4]); rows(); changed(); }

function settings() { const s = { on: c.on, sec: c.sec }; F.forEach(f => s[f] = c[f]); return s; }
async function post(save) {
	const b = new URLSearchParams(); const s = settings();
	F.forEach(f => b.append(f, s[f])); b.append('on', s.on); b.append('sec', s.sec.map(x => x.join(',')).join(';'));
	if (save) b.append('save', 1);
	const r = await fetch('/api/cfg', { method: 'POST', body: b });
	$('msg').textContent = r.ok ? (save ? 'Saved.' : '') : await r.text();
}
function test(mode, arg) { fetch('/api/test', { method: 'POST', body: new URLSearchParams({ mode, arg: arg ?? '' }) }); }
function exp() {
	const a = document.createElement('a');
	a.href = URL.createObjectURL(new Blob([JSON.stringify(settings(), null, 1)], { type: 'application/json' }));
	a.download = 'ambihack.json'; a.click();
}
async function imp(el) { Object.assign(c, JSON.parse(await el.files[0].text())); render(); await post(1); }

// pixel positions around the picture, in chain order (dark sections are not drawn)
function geo() {
	pts = []; let k = 0;
	c.sec.forEach((s, si) => {
		for (let i = 0; i < s[0]; i++, k++) {
			if (s[1] > 3) continue;
			const p = (s[2] + (s[3] - s[2]) * (i + .5) / s[0]) / 100;
			const [x, y] = [[M - 16, M + p * H], [M + p * W, M - 16], [M + W + 16, M + p * H], [M + p * W, M + H + 16]][s[1]];
			pts.push({ x, y, k, first: i == 0, si });
		}
	});
}
function draw(b) {
	g.clearRect(0, 0, cv.width, cv.height);
	const cw = W / 16, ch = H / 16;
	for (let r = 0; r < 16; r++) for (let q = 0; q < 16; q++) {
		const o = (r * 16 + q) * 3;
		g.fillStyle = `rgb(${b[o]},${b[o + 1]},${b[o + 2]})`; g.fillRect(M + q * cw, M + r * ch, cw + .5, ch + .5);
	}
	const d = Math.max(2, Math.min(7, 500 / Math.max(1, pts.length)));
	g.font = '12px sans-serif';
	pts.forEach(p => {
		const o = 768 + p.k * 3;
		g.fillStyle = `rgb(${b[o] | 0},${b[o + 1] | 0},${b[o + 2] | 0})`;
		g.beginPath(); g.arc(p.x, p.y, d, 0, 7); g.fill(); g.strokeStyle = '#777'; g.stroke();
		if (p.first) { g.fillStyle = '#ff0'; g.fillText(p.si + 1, p.x + 5, p.y - 5); }
	});
}
async function live() {
	if (c && !document.hidden) try {
		const r = await fetch('/api/live');
		$('st').textContent = r.headers.get('X-Status');
		draw(new Uint8Array(await r.arrayBuffer()));
	} catch (e) { $('st').textContent = 'no connection'; }
	setTimeout(live, 300);
}
cv.onclick = e => {
	const r = cv.getBoundingClientRect(), x = (e.clientX - r.left) * cv.width / r.width, y = (e.clientY - r.top) * cv.height / r.height;
	let best, bd = 900;  // within 30 px
	pts.forEach(p => { const dd = (p.x - x) ** 2 + (p.y - y) ** 2; if (dd < bd) { bd = dd; best = p; } });
	if (best) test('pixel', best.k);
};
fetch('/api/cfg').then(r => r.json()).then(j => { c = j; render(); live(); });
</script>
)HTML";
