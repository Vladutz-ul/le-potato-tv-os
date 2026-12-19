// Single source of truth for app tiles; icons live in icons/<id>.svg
const APPS = [
    { id: 'browser', name: 'Browser', color: '#4f7cff', url: 'https://www.google.com' },
    { id: 'youtube', name: 'YouTube', color: '#ff0033', url: 'https://www.youtube.com' },
    { id: 'hbomax', name: 'HBO Max', color: '#5b2ee0', url: 'https://play.hbomax.com' },
    { id: 'skyshowtime', name: 'SkyShowtime', color: '#e2156b', url: 'https://www.skyshowtime.com' },
    { id: 'stremio', name: 'Stremio', color: '#7b5bf5', url: 'https://web.stremio.com' },
    { id: 'disney', name: 'Disney+', color: '#1139c9', url: 'https://www.disneyplus.com' },
    { id: 'prime', name: 'Prime Video', color: '#00a8e1', url: 'https://www.primevideo.com' },
];
const COLS = 4;
const $ = (id) => document.getElementById(id);
const api = (url, body) => fetch(url, body ? { method: 'POST', body: new URLSearchParams(body) } : undefined)
    .then((r) => { if (!r.ok) throw new Error(r.status); return r.json(); });
const LOCK = '<svg class="lock" viewBox="0 0 24 24" fill="currentColor"><path d="M6 10V8a6 6 0 0 1 12 0v2h1v11H5V10zm2 0h8V8a4 4 0 0 0-8 0z"/></svg>';

// ---- Settings ----
const S = Object.assign({ h24: true, f: false, ambient: true, reduce: false },
    (() => { try { return JSON.parse(localStorage.tvSettings); } catch (e) { return {}; } })());
function applySettings() {
    document.querySelectorAll('[data-k]').forEach((b) => b.setAttribute('aria-checked', S[b.dataset.k]));
    document.body.classList.toggle('reduce', S.reduce);
    document.body.classList.toggle('flat', !S.ambient);
    try { localStorage.tvSettings = JSON.stringify(S); } catch (e) { /* storage blocked */ }
    showTemp(); tick();
}

// ---- Tiles ----
const grid = $('grid');
APPS.forEach((a, i) => {
    const t = document.createElement('div');
    t.className = 'app';
    t.style.setProperty('--c', a.color);
    const img = document.createElement('img');
    img.src = 'icons/' + a.id + '.svg';
    img.alt = '';
    const n = document.createElement('span');
    n.textContent = a.name;
    t.append(img, n);
    t.addEventListener('mouseenter', () => { if (zone === 'top') { zone = 'grid'; document.activeElement.blur(); } setActive(i); });
    t.addEventListener('click', () => { setActive(i); launch(); });
    grid.append(t);
});
const tiles = grid.children;
let cur = 0;
function setActive(i) {
    tiles[cur].classList.remove('active');
    cur = i;
    tiles[cur].classList.add('active');
    document.body.style.setProperty('--accent', APPS[cur].color);
}
function launch() { window.location.href = APPS[cur].url; }

// ---- Zones & panels ----
let zone = 'grid', open = null, opener = null;
const wifiBtn = $('wifi-btn'), gearBtn = $('gear-btn');
const panels = { wifi: $('wifi-panel'), settings: $('settings-panel') };

function focusables() {
    return [...panels[open].querySelectorAll('button, input')].filter((e) => e.offsetParent !== null);
}
function openPanel(name, btn) {
    if (open) panels[open].classList.remove('open');
    open = name; opener = btn; zone = 'panel';
    panels[name].classList.add('open');
    if (name === 'wifi') { refreshStatus(); scan(); } else loadSystem();
    focusables()[0].focus();
}
function closePanel(refocus) {
    if (!open) return;
    panels[open].classList.remove('open');
    open = null;
    if (refocus) { zone = 'top'; opener.focus(); } else { zone = 'grid'; document.activeElement.blur(); }
}
wifiBtn.addEventListener('click', () => openPanel('wifi', wifiBtn));
gearBtn.addEventListener('click', () => openPanel('settings', gearBtn));
document.addEventListener('click', (e) => { if (open && !e.target.closest('.panel, .hbtn')) closePanel(false); });

window.addEventListener('keydown', (e) => {
    const k = e.key;
    if (zone === 'panel') {
        const el = e.target, typing = el.tagName === 'INPUT';
        if (k === 'Escape' || (k === 'Backspace' && !(typing && el.value))) { e.preventDefault(); closePanel(true); }
        else if (k === 'ArrowUp' || k === 'ArrowDown') {
            e.preventDefault();
            const f = focusables(), i = f.indexOf(el) + (k === 'ArrowDown' ? 1 : -1);
            if (f[i]) f[i].focus();
        } else if (k === 'Enter' && typing) { e.preventDefault(); connectFrom(el.closest('.net')); }
    } else if (zone === 'top') {
        if (k === 'ArrowLeft') wifiBtn.focus();
        else if (k === 'ArrowRight') gearBtn.focus();
        else if (k === 'ArrowDown') { zone = 'grid'; document.activeElement.blur(); }
    } else {
        const row = Math.floor(cur / COLS), last = APPS.length - 1;
        if (k === 'ArrowRight' && cur % COLS < COLS - 1 && cur < last) setActive(cur + 1);
        else if (k === 'ArrowLeft' && cur % COLS > 0) setActive(cur - 1);
        else if (k === 'ArrowDown' && row < Math.floor(last / COLS)) setActive(Math.min(cur + COLS, last));
        else if (k === 'ArrowUp') {
            if (row > 0) setActive(cur - COLS); else { zone = 'top'; gearBtn.focus(); }
        } else if (k === 'Enter') launch();
        else return;
        e.preventDefault();
    }
});

// ---- Clock & temperature ----
let clockText = '', lastTemp = null;
function tick() {
    const s = new Date().toLocaleTimeString('en-GB', { hour: '2-digit', minute: '2-digit', hour12: !S.h24 });
    if (s !== clockText) { clockText = s; $('clock').textContent = s; }
}
const fmtTemp = () => lastTemp === null ? '--' : S.f ? (lastTemp * 9 / 5 + 32).toFixed(1) + '°F' : lastTemp + '°C';
function showTemp() { $('board-temp').textContent = fmtTemp(); }
function updateTemp() {
    api('/api/temp').then((d) => { lastTemp = d.temp; showTemp(); }).catch(() => {});
}

// ---- Wi-Fi ----
let wifi = { state: '', ssid: '', ip: '' }, nets = [], scanTimer = 0;
const CONNECTING = ['SCANNING', 'ASSOCIATING', 'ASSOCIATED', '4WAY_HANDSHAKE', 'GROUP_HANDSHAKE', 'AUTHENTICATING'];
function refreshStatus() {
    return api('/api/wifi/status').then((d) => { wifi = d; return d; }, () => { wifi = { state: '', ssid: '', ip: '' }; return wifi; })
        .then((d) => {
            const on = d.state === 'COMPLETED';
            const label = on ? (d.ssid || 'Connected') : CONNECTING.includes(d.state) ? 'Connecting…' : 'Offline';
            $('wifi-label').textContent = label;
            $('wifi-icon').classList.toggle('off', !on);
            $('set-wifi-val').textContent = label;
            $('wifi-status').textContent = on ? 'Connected to ' + d.ssid + ' · ' + d.ip : 'Offline';
            return d;
        });
}
const wmsg = (t) => { $('wifi-msg').textContent = t; };
function scan() {
    clearTimeout(scanTimer);
    wmsg('Scanning…');
    api('/api/wifi/scan', {}).then(() => {
        scanTimer = setTimeout(() => api('/api/wifi/networks').then((l) => { nets = l; wmsg(l.length ? '' : 'No networks found'); renderNets(); })
            .catch(() => wmsg('Wi-Fi unavailable')), 3000);
    }).catch(() => wmsg('Wi-Fi unavailable'));
}
function renderNets() {
    const list = $('wifi-list'), frag = document.createDocumentFragment();
    nets.forEach((n) => {
        const d = document.createElement('div');
        d.className = 'net';
        d.dataset.ssid = n.ssid;
        d.dataset.sec = n.secure ? '1' : '';
        const bars = n.signal > -50 ? 4 : n.signal > -60 ? 3 : n.signal > -70 ? 2 : 1;
        d.innerHTML = '<button class="row"><span class="ssid"></span>' + (n.secure ? LOCK : '') +
            '<span class="bars">' + [1, 2, 3, 4].map((i) => '<b' + (i <= bars ? ' class="on"' : '') + '></b>').join('') + '</span></button>' +
            '<div class="pw" hidden><input type="password" autocomplete="off" placeholder="Password">' +
            '<button class="btn" data-a="show">Show</button><button class="btn" data-a="go">Connect</button></div>';
        d.querySelector('.ssid').textContent = n.ssid;
        if (wifi.state === 'COMPLETED' && n.ssid === wifi.ssid) {
            const t = document.createElement('span');
            t.className = 'tag'; t.textContent = 'Connected';
            d.querySelector('.ssid').after(t);
        }
        frag.append(d);
    });
    list.textContent = '';
    list.append(frag);
}
$('wifi-scan').addEventListener('click', scan);
$('wifi-list').addEventListener('click', (e) => {
    const net = e.target.closest('.net'), b = e.target.closest('button');
    if (!b) return;
    const input = net.querySelector('input');
    if (b.dataset.a === 'show') { input.type = input.type === 'password' ? 'text' : 'password'; b.textContent = input.type === 'password' ? 'Show' : 'Hide'; }
    else if (b.dataset.a === 'go') connectFrom(net);
    else if (!net.dataset.sec) connect(net.dataset.ssid, '');
    else {
        const pw = net.querySelector('.pw'), show = pw.hidden;
        document.querySelectorAll('.pw').forEach((p) => { p.hidden = true; });
        pw.hidden = !show;
        if (show) input.focus();
    }
});
function connectFrom(net) { connect(net.dataset.ssid, net.querySelector('input').value); }
function connect(ssid, psk) {
    if (psk && (psk.length < 8 || psk.length > 63)) return wmsg('Password must be 8–63 characters');
    if (!psk && ssid && nets.some((n) => n.ssid === ssid && n.secure)) return wmsg('Password must be 8–63 characters');
    wmsg('Connecting…');
    api('/api/wifi/connect', { ssid, psk }).then((r) => {
        if (!r.ok) return wmsg(r.error || 'Couldn’t connect');
        let tries = 0;
        const poll = setInterval(() => refreshStatus().then((d) => {
            if (d.state === 'COMPLETED' && d.ssid === ssid) { clearInterval(poll); wmsg('Connected to ' + ssid); renderNets(); }
            else if (++tries >= 10) { clearInterval(poll); wmsg('Couldn’t connect — check the password'); }
        }), 2000);
    }).catch(() => wmsg('Wi-Fi unavailable'));
}

// ---- Settings panel ----
document.querySelectorAll('[data-k]').forEach((b) => b.addEventListener('click', () => { S[b.dataset.k] = !S[b.dataset.k]; applySettings(); }));
$('set-wifi').addEventListener('click', () => openPanel('wifi', wifiBtn));
function loadSystem() {
    api('/api/system').then((d) => {
        const up = d.uptime, dd = Math.floor(up / 86400), h = Math.floor(up % 86400 / 3600), m = Math.floor(up % 3600 / 60);
        $('sys-host').textContent = d.hostname;
        $('sys-ip').textContent = d.ip || '—';
        $('sys-up').textContent = dd ? dd + 'd ' + h + 'h' : h + 'h ' + m + 'm';
        $('sys-mem').textContent = (d.memTotalMB - d.memAvailMB) + ' / ' + d.memTotalMB + ' MB used';
        $('sys-load').textContent = d.load;
        $('sys-temp').textContent = fmtTemp();
    }).catch(() => {});
}
$('p-reload').addEventListener('click', () => location.reload());
['p-reboot', 'p-poweroff'].forEach((id) => {
    const b = $(id);
    let t = 0;
    b.addEventListener('click', () => {
        if (!t) {
            b.textContent = 'Press again to confirm';
            b.classList.add('danger');
            t = setTimeout(() => { t = 0; b.textContent = b.dataset.t; b.classList.remove('danger'); }, 4000);
        } else {
            clearTimeout(t); t = 0;
            b.textContent = b.dataset.t; b.classList.remove('danger');
            api('/api/power', { action: b.dataset.a }).then(() => { $('p-msg').textContent = b.dataset.m; })
                .catch(() => { $('p-msg').textContent = 'Failed'; });
        }
    });
});

// ---- Init ----
setActive(0);
applySettings();
updateTemp();
refreshStatus();
setInterval(tick, 1000);
setInterval(updateTemp, 5000);
setInterval(() => { if (document.visibilityState === 'visible') refreshStatus(); }, 20000);
