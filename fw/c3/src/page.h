// The settings page: static HTML + JS, talks to /api/* (main.cpp). No framework, no external files
// (the setup Wi-Fi has no internet, so system fonts only).
static const char PAGE[] = R"HTML(<!doctype html><html lang=en><meta charset=utf-8>
<meta name=viewport content="width=device-width,initial-scale=1"><meta name=color-scheme content=dark>
<title>AmbiHack</title>
<style>
:root{--wall:#25282e;--raise:#2e323a;--field:#1c1f24;--line:#424852;--text:#eceae6;--muted:#9ca2ac;
--accent:#8fb6ff;--on-accent:#15171b;color:var(--text);background:var(--wall);
font:15px/1.45 system-ui,-apple-system,"Segoe UI",Roboto,sans-serif}
*{box-sizing:border-box}body{margin:0}
main{max-width:1120px;margin:0 auto;padding:18px 16px 110px;display:grid;grid-template-columns:minmax(0,1fr);gap:28px}
@media(min-width:920px){main{grid-template-columns:minmax(0,1.3fr) minmax(0,1fr);align-items:start}#stage{position:sticky;top:18px}}
header{display:flex;align-items:center;justify-content:space-between;gap:12px;margin-bottom:14px}
h1{font-size:1.7rem;font-weight:800;letter-spacing:-.025em;margin:0}
#st{display:flex;align-items:center;gap:8px;color:var(--muted);font-size:.875rem;font-variant-numeric:tabular-nums}
#dot{width:9px;height:9px;border-radius:50%;background:#5c626c}
#dot.live{background:#62d987;box-shadow:0 0 10px #62d98799}
canvas{display:block;width:100%;border-radius:16px;cursor:crosshair;touch-action:manipulation}
.hint{color:var(--muted);font-size:.85rem;margin:10px 2px 0}
.row{display:flex;flex-wrap:wrap;align-items:center;gap:8px}
.tests{margin-top:14px}
h2{font-size:1.1rem;font-weight:750;letter-spacing:-.01em;margin:0 0 4px}
.sub{color:var(--muted);font-size:.85rem;margin:0 0 14px;max-width:62ch}
.group+.group{margin-top:34px}
button{font:inherit;font-weight:550;color:var(--text);background:var(--raise);border:1px solid var(--line);
border-radius:999px;padding:7px 15px;cursor:pointer}
button:hover{border-color:var(--muted)}
button.primary{background:var(--accent);color:var(--on-accent);border-color:transparent;font-weight:700}
button.icon{padding:5px 10px;line-height:1}
:focus-visible{outline:2px solid var(--accent);outline-offset:2px}
input,select{font:inherit;color:var(--text);background:var(--field);border:1px solid var(--line);border-radius:9px;padding:7px 9px;min-width:0;width:100%}
input[type=number]{font-variant-numeric:tabular-nums}
input[type=color]{width:42px;height:36px;padding:3px;border-radius:999px}
input[type=range]{padding:0;border:0;background:none;accent-color:var(--accent)}
input[type=file]{border-style:dashed}
label{display:grid;gap:4px;font-size:.8rem;color:var(--muted)}
.sec{padding:12px 0;border-bottom:1px solid var(--line)}
.sec:first-child{border-top:1px solid var(--line)}
.sec .head{display:flex;align-items:center;gap:10px;margin-bottom:8px}
.sec .num{font-weight:800;font-size:1.15rem;min-width:1.4em;color:var(--accent)}
.sec .head select{width:auto;flex:1;max-width:12em}
.sec .acts{margin-left:auto;display:flex;gap:4px}
.fields{display:grid;grid-template-columns:repeat(5,minmax(0,1fr));gap:8px}
.slider{display:grid;grid-template-columns:1fr auto;gap:2px 12px;align-items:center;margin-bottom:12px;font-size:.9rem}
.slider output{font-variant-numeric:tabular-nums;color:var(--muted)}
.slider input{grid-column:1/-1}
.switch{display:flex;align-items:center;gap:10px;font-size:.95rem;color:var(--text);margin-bottom:16px;cursor:pointer}
.switch input{appearance:none;width:44px;height:26px;border-radius:999px;background:var(--line);position:relative;margin:0;padding:0;border:0;cursor:pointer;flex:none}
.switch input::after{content:"";position:absolute;top:3px;left:3px;width:20px;height:20px;border-radius:50%;background:var(--text);transition:transform .15s}
.switch input:checked{background:var(--accent)}
.switch input:checked::after{transform:translateX(18px);background:var(--on-accent)}
.pair{display:grid;grid-template-columns:repeat(2,minmax(0,1fr));gap:10px}
.timing{display:grid;grid-template-columns:repeat(4,minmax(0,1fr));gap:8px;margin-top:10px}
details{border-top:1px solid var(--line);padding:12px 0}
details:last-of-type{border-bottom:1px solid var(--line)}
summary{cursor:pointer;font-weight:650}
details form,details>div{margin-top:12px;display:grid;gap:10px}
.note{color:var(--muted);font-size:.85rem;margin:0}
#bar{position:fixed;left:50%;bottom:18px;transform:translate(-50%,140%);display:flex;align-items:center;gap:14px;
background:var(--raise);border:1px solid var(--line);border-radius:999px;padding:8px 8px 8px 20px;
box-shadow:0 10px 30px #0008;transition:transform .2s;white-space:nowrap;max-width:calc(100% - 24px)}
#bar.show{transform:translate(-50%,0)}
#bar span{font-size:.9rem;overflow:hidden;text-overflow:ellipsis}
#bar.err span{color:#ff9b8f}
@media(max-width:520px){.fields,.timing{grid-template-columns:repeat(2,minmax(0,1fr))}}
@media(prefers-reduced-motion:reduce){*{transition:none!important}}
</style>
<main>
<div id=stage>
	<header><h1>AmbiHack</h1><div id=st><span id=dot></span><span id=stt>Connecting</span></div></header>
	<canvas id=cv width=820 height=520 aria-label="Live preview of the picture and the strip"></canvas>
	<p class=hint>Tap a light to make that pixel blink on the strip. Numbers show where each section starts.</p>
	<div class="row tests">
		<input type=color id=col value="#ff3b30" aria-label="Fill colour">
		<button onclick="test('fill',col.value.slice(1))">Fill</button>
		<button onclick="test('chase')">Running dot</button>
		<button onclick="test('ends')">Show section ends</button>
		<button onclick="test('off')">Stop test</button>
	</div>
	<p class=hint>Section ends: the first pixel lights green, the last red. Tests stop by themselves after 15 s.</p>
</div>

<div>
	<div class=group>
		<h2>Strip</h2>
		<p class=sub>List the pieces of the strip in the order the data runs, starting at the box. Left and right count
		from the top (0 %) down; top and bottom from the left (0 %) across. Use "Off" for a piece that should stay dark,
		like behind the stand. Brightness evens out strips that differ: above 100 % lifts dark and medium colours,
		full white cannot get brighter.</p>
		<div id=secs></div>
		<div class="row" style="margin-top:12px"><button onclick=addSec()>Add section</button></div>
	</div>

	<div class=group>
		<h2>Picture</h2>
		<label class=switch><input type=checkbox id=on> Light follows the picture</label>
		<label class=switch><input type=checkbox id=bars> Skip black bars (films in 21:9, 4:3 shows)</label>
		<div class=slider><span>Brightness</span><output id=o_bright></output><input type=range id=bright min=0 max=255></div>
		<div class=slider><span>Smoothing</span><output id=o_smooth></output><input type=range id=smooth min=1 max=20></div>
		<div class=slider><span>Gamma (1.0 = off; higher keeps dark scenes dark)</span><output id=o_gamma></output><input type=range id=gamma min=10 max=30></div>
		<p class=hint>White balance: run <em>Fill</em> in white next to a white picture on the TV and lower the colour that is too strong.</p>
		<div class=slider><span>Red</span><output id=o_gr></output><input type=range id=gr min=0 max=100></div>
		<div class=slider><span>Green</span><output id=o_gg></output><input type=range id=gg min=0 max=100></div>
		<div class=slider><span>Blue</span><output id=o_gb></output><input type=range id=gb min=0 max=100></div>
		<div class=pair>
			<label>Sample depth (cells in from the edge)<input type=number id=depth min=0 max=7></label>
			<label>Turn dark after no signal (ms)<input type=number id=timeout_ms min=100 max=60000 step=100></label>
		</div>
	</div>

	<div class=group>
		<h2>LED type</h2>
		<p class=sub>One data line, so every strip in the chain uses the same timing.</p>
		<select id=type onchange=setType() aria-label="LED type"></select>
		<div class=timing>
			<label>T0H ns<input type=number id=t0h min=50 max=3000></label><label>T0L ns<input type=number id=t0l min=50 max=3000></label>
			<label>T1H ns<input type=number id=t1h min=50 max=3000></label><label>T1L ns<input type=number id=t1l min=50 max=3000></label>
		</div>
	</div>

	<div class=group>
		<h2>Device</h2>
		<details><summary>Wi-Fi</summary>
			<form method=post action=/wifi>
				<p class=note id=wifi></p>
				<label>Network name<input name=ssid autocomplete=off></label>
				<label>Password<input name=pass type=password></label>
				<div class=row><button class=primary>Connect and restart</button></div>
			</form><div>
				<label class=switch><input type=checkbox id=wsleep> Power saving (less heat, slower page)</label>
				<label>Transmit power<select id=txp><option value=0>Automatic<option value=78>19.5 dBm (full)<option value=68>17 dBm<option value=60>15 dBm<option value=52>13 dBm<option value=44>11 dBm<option value=34>8.5 dBm</select></label>
				<p class=note>Lower can be better: some small boards are not heard at full power. If the page stops answering after a
				change, restart the box; only saved values stay.</p>
			</div></details>
		<details><summary>Home Assistant</summary>
			<form onsubmit="mqtt(this);return false">
				<p class=note id=mqst></p>
				<div class=pair><label>MQTT broker address<input name=host id=mq_host placeholder="homeassistant.local" autocomplete=off></label>
				<label>Port<input name=port id=mq_port type=number min=1 max=65535></label></div>
				<div class=pair><label>User<input name=user id=mq_user autocomplete=off></label>
				<label>Password<input name=pass type=password placeholder="unchanged if empty" autocomplete=new-password></label></div>
				<div class=row><button class=primary>Save and connect</button></div>
			</form></details>
		<details><summary>Password</summary>
			<form method=post action=/api/pw>
				<p class=note id=pwst></p>
				<label>New password (8 to 63 characters, empty removes it)<input name=pw type=password autocomplete=new-password></label>
				<div class=row><button>Set password</button></div>
			</form></details>
		<details><summary>Backup</summary><div>
			<p class=note>Save the settings as a file, or load them back, for example after moving to another TV.</p>
			<div class=row><button onclick=exp()>Export settings</button></div>
			<label>Import settings<input type=file accept=.json onchange=imp(this)></label>
		</div></details>
		<details><summary>Firmware update</summary>
			<form method=post action=/update enctype=multipart/form-data>
				<label>Firmware file (.bin)<input type=file name=fw accept=.bin></label>
				<div class=row><button>Upload and restart</button></div>
			</form></details>
	</div>
</div>
</main>
<div id=bar role=status><span id=msg>Changes are live but not saved yet.</span><button class=primary onclick=post(1)>Save</button></div>

<script>
const SIDES = ['Left', 'Top', 'Right', 'Bottom', 'Off'], ORDERS = ['RGB', 'RBG', 'GRB', 'GBR', 'BRG', 'BGR'];
const TYPES = [['WS2811, box strip', [308, 923, 923, 308]], ['WS2812B', [400, 850, 800, 450]], ['Custom timing']];
const B = ['on', 'bars', 'wsleep'], T = ['t0h', 't0l', 't1h', 't1l'], F = ['depth', 'bright', 'smooth', 'gamma', 'gr', 'gg', 'gb', 'timeout_ms', 'txp'].concat(T);
const $ = id => document.getElementById(id);
const cv = $('cv'), g = cv.getContext('2d'), M = 70, W = cv.width - 2 * M, H = cv.height - 2 * M;
let c, pts = [], timer, last;

const opts = (a, v) => a.map((t, i) => `<option value=${i}${i == v ? ' selected' : ''}>${t}</option>`).join('');
const fld = (i, k, v, max, name) => `<label>${name}<input type=number min=0 max=${max} value=${v} data-i=${i} data-k=${k}></label>`;
function rows() {
	$('secs').innerHTML = c.sec.map((s, i) => `<div class=sec><div class=head><span class=num>${i + 1}</span>
		<select data-i=${i} data-k=1 aria-label="Side of section ${i + 1}">${opts(SIDES, s[1])}</select>
		<span class=acts><button class=icon onclick=mv(${i},-1) aria-label="Move up">&uarr;</button><button class=icon onclick=mv(${i},1) aria-label="Move down">&darr;</button><button class=icon onclick=del(${i}) aria-label="Remove section">&times;</button></span></div>
		<div class=fields>${fld(i, 0, s[0], 300, 'Pixels')}${fld(i, 2, s[2], 100, 'From %')}${fld(i, 3, s[3], 100, 'To %')}
		<label>Colour order<select data-i=${i} data-k=4>${opts(ORDERS, s[4])}</select></label>${fld(i, 5, s[5] ?? 100, 200, 'Brightness %')}</div></div>`).join('');
}
function outs() {
	$('o_bright').textContent = Math.round(c.bright / 2.55) + ' %'; $('o_smooth').textContent = c.smooth;
	$('o_gamma').textContent = (c.gamma / 10).toFixed(1); ['gr', 'gg', 'gb'].forEach(k => $('o_' + k).textContent = c[k] + ' %');
}
function render() {
	F.forEach(f => $(f).value = c[f]);
	B.forEach(k => $(k).checked = c[k]); outs();
	const t = TYPES.findIndex(x => x[1] && x[1].every((v, i) => v == c[T[i]]));
	$('type').innerHTML = opts(TYPES.map(x => x[0]), t < 0 ? 2 : t);
	$('wifi').textContent = 'Now: ' + c.wifi + (c.sta ? `, signal ${c.rssi} dBm, sending at ${c.txnow / 4} dBm` : '');
	$('pwst').textContent = c.pw ? 'A password is set. Log in as user ambihack.' : 'No password yet: anyone in range of the setup Wi-Fi can change settings.';
	rows(); geo(); hass();
}
function hass() {
	$('mq_host').value = c.mq_host; $('mq_port').value = c.mq_port; $('mq_user').value = c.mq_user;
	$('mqst').textContent = !c.sta ? 'Connect the box to your home Wi-Fi first.'
		: c.mq_ok ? 'Connected. The box shows up in Home Assistant as the device AmbiHack.'
		: c.mq_host ? `Not connected to ${c.mq_host}:${c.mq_port}. Check the address and the login.`
		: 'Enter your MQTT broker (for example the Mosquitto add-on) and the box shows up in Home Assistant by itself.';
}
async function mqtt(f) {
	try {
		const r = await fetch('/api/mqtt', { method: 'POST', body: new URLSearchParams(new FormData(f)) });
		bar(await r.text(), !r.ok); f.pass.value = '';
		setTimeout(async () => {
			const j = await (await fetch('/api/cfg')).json();
			['sta', 'mq_ok', 'mq_host', 'mq_port', 'mq_user'].forEach(k => c[k] = j[k]); hass(); $('bar').className = '';
		}, 3000);
	} catch (e) { bar('No connection to the box. Check the Wi-Fi.', 1); }
}
function bar(text, err) { $('msg').textContent = text; $('bar').className = 'show' + (err ? ' err' : ''); }
function changed() { geo(); outs(); clearTimeout(timer); timer = setTimeout(() => post(0), 250); }
$('secs').addEventListener('input', e => { const d = e.target.dataset; if (d.i) { c.sec[d.i][d.k] = +e.target.value; changed(); } });
F.forEach(f => $(f).addEventListener('input', e => { c[f] = +e.target.value; changed(); }));
B.forEach(k => $(k).onchange = e => { c[k] = e.target.checked ? 1 : 0; changed(); });
function setType() { const p = TYPES[$('type').value][1]; if (p) { T.forEach((f, i) => c[f] = p[i]); render(); changed(); } }
function mv(i, d) { const j = i + d; if (j < 0 || j >= c.sec.length) return; [c.sec[i], c.sec[j]] = [c.sec[j], c.sec[i]]; rows(); changed(); }
function del(i) { c.sec.splice(i, 1); rows(); changed(); }
function addSec() { const l = c.sec[c.sec.length - 1]; c.sec.push([10, 3, 0, 100, l ? l[4] : 4, 100]); rows(); changed(); }

function settings() { const s = { sec: c.sec }; B.concat(F).forEach(f => s[f] = c[f]); return s; }
async function post(save) {
	const b = new URLSearchParams(), s = settings();
	B.concat(F).forEach(f => s[f] != null && b.append(f, s[f])); b.append('sec', s.sec.map(x => x.join(',')).join(';'));
	if (save) b.append('save', 1);
	try {
		const r = await fetch('/api/cfg', { method: 'POST', body: b });
		if (!r.ok) return bar(await r.text(), 1);
		if (save) { bar('Saved.'); setTimeout(() => $('bar').className = '', 1500); } else bar('Changes are live but not saved yet.');
	} catch (e) { bar('No connection to the box. Check the Wi-Fi.', 1); }
}
function test(mode, arg) { fetch('/api/test', { method: 'POST', body: new URLSearchParams({ mode, arg: arg ?? '' }) }); }
function exp() {
	const a = document.createElement('a');
	a.href = URL.createObjectURL(new Blob([JSON.stringify(settings(), null, 1)], { type: 'application/json' }));
	a.download = 'ambihack.json'; a.click();
}
async function imp(el) { Object.assign(c, JSON.parse(await el.files[0].text())); render(); await post(1); }

// light positions around the TV, in chain order ("Off" sections are not drawn)
function geo() {
	pts = []; let k = 0;
	c.sec.forEach((s, si) => {
		for (let i = 0; i < s[0]; i++, k++) {
			if (s[1] > 3) continue;
			const p = (s[2] + (s[3] - s[2]) * (i + .5) / s[0]) / 100;
			const e = [[M, M + p * H, -1, 0], [M + p * W, M, 0, -1], [M + W, M + p * H, 1, 0], [M + p * W, M + H, 0, 1]][s[1]];
			pts.push({ x: e[0], y: e[1], ox: e[2], oy: e[3], k, first: i == 0, si });
		}
	});
}
function draw(b) {
	g.globalCompositeOperation = 'source-over';
	g.fillStyle = '#25282e'; g.fillRect(0, 0, cv.width, cv.height);
	g.globalCompositeOperation = 'lighter';  // the strip's light on the wall
	let sum = [0, 0, 0], lit = 0;
	pts.forEach(p => {
		const o = 768 + p.k * 3, r = b[o] | 0, gg = b[o + 1] | 0, bb = b[o + 2] | 0;
		if (r + gg + bb < 8) return;
		sum[0] += r; sum[1] += gg; sum[2] += bb; lit++;
		const x = p.x + p.ox * 26, y = p.y + p.oy * 26, R = 64, gr = g.createRadialGradient(x, y, 0, x, y, R);
		gr.addColorStop(0, `rgba(${r},${gg},${bb},.5)`); gr.addColorStop(1, `rgba(${r},${gg},${bb},0)`);
		g.fillStyle = gr; g.fillRect(x - R, y - R, 2 * R, 2 * R);
	});
	g.globalCompositeOperation = 'source-over';
	g.fillStyle = '#0c0d0f'; g.beginPath(); g.roundRect(M - 6, M - 6, W + 12, H + 12, 8); g.fill();
	const cw = W / 16, ch = H / 16; let any = 0;
	for (let r = 0; r < 16; r++) for (let q = 0; q < 16; q++) {
		const o = (r * 16 + q) * 3; any += b[o] + b[o + 1] + b[o + 2];
		g.fillStyle = `rgb(${b[o]},${b[o + 1]},${b[o + 2]})`; g.fillRect(M + q * cw, M + r * ch, cw + .6, ch + .6);
	}
	g.textAlign = 'center'; g.textBaseline = 'middle';
	if (!any) { g.fillStyle = '#6b717b'; g.font = '600 22px system-ui,sans-serif'; g.fillText('No picture from the box yet', cv.width / 2, cv.height / 2); }
	const d = Math.max(2.5, Math.min(6, 420 / Math.max(1, pts.length)));
	g.font = '800 20px system-ui,sans-serif';
	pts.forEach(p => {
		const o = 768 + p.k * 3;
		g.fillStyle = `rgb(${b[o] | 0},${b[o + 1] | 0},${b[o + 2] | 0})`;
		g.beginPath(); g.arc(p.x, p.y, d, 0, 7); g.fill(); g.strokeStyle = '#ffffff55'; g.lineWidth = 1; g.stroke();
		if (p.first) {  // section number badge just outside the edge
			const x = p.x + p.ox * 40, y = p.y + p.oy * 40;
			g.fillStyle = '#eceae6'; g.beginPath(); g.arc(x, y, 15, 0, 7); g.fill();
			g.fillStyle = '#15171b'; g.fillText(p.si + 1, x, y + 1);
		}
	});
	// the page takes the colour of the light
	if (lit) {
		const m = Math.max(...sum) / lit;
		if (m > 40) {
			const s = sum.map(v => Math.round(v / lit * 255 / m)), lum = .3 * s[0] + .59 * s[1] + .11 * s[2];
			document.documentElement.style.setProperty('--accent', `rgb(${s})`);
			document.documentElement.style.setProperty('--on-accent', lum > 140 ? '#15171b' : '#fff');
		}
	}
}
async function live() {
	if (c && !document.hidden) try {
		const r = await fetch('/api/live'), s = r.headers.get('X-Status') || '', n = +(s.match(/frames ok (\d+)/) || [0, 0])[1], now = Date.now();
		const fps = last ? (n - last.n) * 1000 / (now - last.t) : 0; last = { n, t: now };
		const on = /last frame \d+ ms/.test(s) && fps > 0.5;
		$('dot').className = on ? 'live' : ''; $('stt').textContent = on ? `Receiving, ${fps.toFixed(0)} frames/s` : 'No picture from the box';
		$('st').title = s;
		draw(new Uint8Array(await r.arrayBuffer()));
	} catch (e) { $('dot').className = ''; $('stt').textContent = 'No connection'; }
	setTimeout(live, 300);
}
cv.onclick = e => {
	const r = cv.getBoundingClientRect(), x = (e.clientX - r.left) * cv.width / r.width, y = (e.clientY - r.top) * cv.height / r.height;
	let best, bd = 1600;  // within 40 px
	pts.forEach(p => { const dd = (p.x + p.ox * 10 - x) ** 2 + (p.y + p.oy * 10 - y) ** 2; if (dd < bd) { bd = dd; best = p; } });
	if (best) test('pixel', best.k);
};
fetch('/api/cfg').then(r => r.json()).then(j => { c = j; render(); live(); });
</script>
)HTML";
