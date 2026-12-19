'use strict';
const $ = (id) => document.getElementById(id),
    all = (q) => Array.from(document.querySelectorAll(q));
const send = (cmd, extra = {}) => window.chrome.webview.postMessage({ cmd, ...extra });
const text = (id, t) => {
    if ($(id).textContent !== String(t)) $(id).textContent = t;
};
const option = (parent, label, value) => parent.add(new Option(label, value));
const colors = () =>
    ['--mint', '--blue', '--gold', '--line', '--sub', '--dot', '--panel'].map((k) =>
        getComputedStyle(document.documentElement).getPropertyValue(k).trim(),
    );
let state,
    p,
    previous,
    frame = {},
    page = 'Tracking',
    activeName,
    toastTimer,
    serviceNames = [],
    hidChild,
    devices = [],
    chosen = '',
    history = [],
    sequence = -1;
const axes = ['Yaw', 'Pitch', 'Roll'];
const defaults = {
    axisSource: [1, 0, 2],
    axisSign: [-1, 1, -1],
    smoothing: 0.18,
    udpPort: 4242,
    track: true,
    json: true,
    osc: 0,
    gain: 1,
    dead: 0,
    correction: true,
    yawDrift: 0,
    driftStrength: 100,
    app: '',
};
const preferences = {
    minimize: 'Start minimized',
    login: 'Launch at login',
    closeTray: 'Keep running in the tray on close',
    privacy: 'Hide device names and omit them from JSON',
    cues: 'Play sounds for center, pause and connection loss',
};
function toast(message) {
    text('toast', message);
    $('toast').hidden = false;
    clearTimeout(toastTimer);
    toastTimer = setTimeout(() => ($('toast').hidden = true), 4000);
}
function ask(question, detail, input = null) {
    text('question', question);
    text('detail', detail);
    $('answer').hidden = input === null;
    $('answer').value = input || '';
    $('ask').showModal();
    if (input !== null) $('answer').select();
    return new Promise((resolve) => {
        $('cancel').onclick = () => $('ask').close('cancel');
        $('ask').returnValue = 'cancel';
        $('ask').onclose = () =>
            resolve(
                $('ask').returnValue === 'ok'
                    ? input === null
                        ? true
                        : $('answer').value.trim()
                    : false,
            );
    });
}
const icons = {
    logo: 'M3 15v-3a9 9 0 0 1 18 0v3 M3 13h4v7H5a2 2 0 0 1-2-2z M21 13h-4v7h2a2 2 0 0 0 2-2z M10 12v4m4-6v8',
    home: 'M3 10 12 3l9 7v10a1 1 0 0 1-1 1h-5v-7H9v7H4a1 1 0 0 1-1-1Z',
    sound: 'M3 17v-5a9 9 0 1 1 18 0v5M3 13h4v8H5a2 2 0 0 1-2-2zM21 13h-4v8h2a2 2 0 0 0 2-2z',
    target: 'M21 12a9 9 0 1 1-18 0 9 9 0 1 1 18 0M16 12a4 4 0 1 1-8 0 4 4 0 1 1 8 0',
    center: 'M20 12a8 8 0 1 1-16 0 8 8 0 1 1 16 0M12 2v5m0 10v5M2 12h5m10 0h5M12 12h.01',
    profiles: 'm2 7 10-5 10 5-10 5zM2 12l10 5 10-5M2 17l10 5 10-5',
    outputs: 'M3 8v13h13v-5M9 15 21 3m-9 0h9v9',
    setup: 'M8 8a3.9 3.9 0 0 1 4-3h4a5 5 0 1 1 0 10h-2M16 16a4 4 0 0 1-4 3H8a5 5 0 1 1 0-10h2m-2 3h8',
    graph: 'M2 12h5l3-9 4 18 3-9h5',
    settings:
        'M4 5h6m4 0h6M4 12h12m4 0h1M4 19h3m4 0h9M14 5a2 2 0 1 1-4 0 2 2 0 1 1 4 0M20 12a2 2 0 1 1-4 0 2 2 0 1 1 4 0M11 19a2 2 0 1 1-4 0 2 2 0 1 1 4 0',
    compact: 'M3 4h18v16H3zM12 12h9v8h-9z',
    tray: 'M4 4h16a1 1 0 0 1 1 1v14a1 1 0 0 1-1 1H4a1 1 0 0 1-1-1V5a1 1 0 0 1 1-1ZM3 14h18M13 18l2-2 2 2',
    shield: 'M12 2c2 2 6 3 9 3v6c0 5-3 9-9 11-6-2-9-6-9-11V5c3 0 7-1 9-3zM8 12l3 3 5-6',
    refresh: 'M21 4v6h-6M3 20v-6h6M20 10a8 8 0 0 0-14-4L4 8m0 6a8 8 0 0 0 14 4l2-2',
};
const navItems = [
    ['Tracking', 'Home', 'home'],
    ['Sound', 'Headphones', 'sound'],
    ['Calibration', 'Calibration', 'target'],
    ['Profiles', 'Profiles', 'profiles'],
    ['Outputs', 'Outputs', 'outputs'],
    ['Setup', 'Connection', 'setup'],
    ['Session', 'Diagnostics', 'graph'],
    ['Settings', 'Settings', 'settings'],
];
const nav = document.querySelector('nav');
for (const [id, label, icon] of navItems) {
    if (id === 'Setup') nav.append(document.createElement('hr'));
    const b = document.createElement('button');
    b.dataset.go = id;
    b.dataset.icon = icon;
    b.textContent = label;
    nav.append(b);
}
for (const node of all('[data-icon]')) {
    const ns = 'http://www.w3.org/2000/svg';
    const svg = document.createElementNS(ns, 'svg'),
        path = document.createElementNS(ns, 'path');
    svg.setAttribute('viewBox', '0 0 24 24');
    svg.setAttribute('aria-hidden', 'true');
    path.setAttribute('d', icons[node.dataset.icon]);
    path.setAttribute('fill', 'none');
    path.setAttribute('stroke', 'currentColor');
    path.setAttribute('stroke-width', '1.8');
    path.setAttribute('stroke-linecap', 'round');
    path.setAttribute('stroke-linejoin', 'round');
    svg.append(path);
    node.prepend(svg);
}
function go(id) {
    if (page === 'Sound' && id !== 'Sound') window.closeSound?.();
    page = id;
    all('main section').forEach((s) => (s.hidden = s.id !== id));
    all('nav button').forEach((b) =>
        b.setAttribute('aria-current', b.dataset.go === id ? 'page' : 'false'),
    );
    window.scrollTo(0, 0);
    if (page === 'Outputs') curve();
    if (page === 'Sound') window.openSound?.();
    if (page === 'Session') chart();
    if (page === 'Tracking' && frame.angles) headView.update(frame, true);
}
document.addEventListener('click', (e) => {
    const b = e.target.closest('button');
    if (!b) return;
    if (b.dataset.go) go(b.dataset.go);
    if (b.dataset.cmd === 'repair') {
        for (const button of all('[data-cmd="repair"]')) button.disabled = true;
        text('hint', 'Checking your headset…');
    }
    if (b.dataset.cmd) send(b.dataset.cmd);
});
for (const [id, label] of Object.entries(preferences)) {
    const box = document.createElement('input'),
        wrap = document.createElement('label');
    box.id = id;
    box.type = 'checkbox';
    wrap.append(box, label);
    $('preferences').append(wrap);
}
for (const [i, a] of [...'XYZ'].entries()) {
    const box = document.createElement('input'),
        wrap = document.createElement('label');
    box.id = 'sign' + i;
    box.type = 'checkbox';
    wrap.append(box, 'Invert ' + a);
    $('signs').append(wrap);
    const line = document.createElement('label'),
        meter = document.createElement('progress'),
        value = document.createElement('span');
    meter.max = 35;
    meter.value = 0;
    line.append(axes[i], meter, value);
    $('bars').append(line);
}
for (const a of ['XYZ', 'XZY', 'YXZ', 'YZX', 'ZXY', 'ZYX']) option($('order'), a, a);
option($('key'), 'Off', 0);
for (const c of 'ABCDEFGIJKLMNOQRSTUVWXYZ') option($('key'), c, c.charCodeAt(0));
for (const id of ['padCenter', 'padPause']) {
    for (const [label, value] of Object.entries({
        Off: 0,
        A: 4096,
        B: 8192,
        X: 16384,
        Y: 32768,
        LB: 256,
        RB: 512,
        Back: 32,
        Start: 16,
        'Left stick': 64,
        'Right stick': 128,
    }))
        option($(id), label, value);
}
function populate() {
    const el = $('sensor');
    el.replaceChildren();
    option(el, devices.length > 1 ? 'Choose a headset' : 'Automatic', '');
    devices.forEach((d, i) =>
        option(el, state.privacy ? 'Sensor ' + (i + 1) : d.name || 'Verified tracker', d.id),
    );
    if (state.device && !devices.some((d) => d.id === state.device))
        option(el, 'Saved tracker unavailable', state.device);
    el.value = state.device || '';
    if (serviceNames.length)
        text(
            'services',
            state.privacy
                ? serviceNames.length + ' verified service(s)'
                : serviceNames.join(' · ') + ' advertises head tracking.',
        );
}
function ports() {
    all('.port').forEach((el) => (el.textContent = p.udpPort));
    text('jsonPort', p.udpPort + 1);
}
function populateSettings(data) {
    state = data.settings;
    activeName = data.active;
    state.profiles = state.profiles.map((item) => ({ ...defaults, ...item }));
    p = state.profiles.find((a) => a.name === state.current);
    document.documentElement.dataset.theme = state.theme || 'light';
    for (const id of ['profile', 'pick']) {
        const el = $(id);
        el.replaceChildren();
        for (const item of state.profiles) option(el, item.name, item.name);
        el.value = state.current;
    }
    for (const id of ['track', 'json', 'correction']) $(id).checked = p[id];
    for (const id of ['udpPort', 'osc', 'gain', 'dead', 'app']) $(id).value = p[id];
    for (const id of [...Object.keys(preferences), 'automatic', 'hold']) $(id).checked = !!state[id];
    for (const id of ['key', 'padCenter', 'padPause', 'theme'])
        $(id).value = state[id] ?? { key: 67, theme: 'light' }[id] ?? 0;
    text('driftProfile', p.name);
    setDriftFields(p.yawDrift, p.driftStrength);
    $('order').value = p.axisSource.map((i) => 'XYZ'[i]).join('');
    for (let i = 0; i < 3; i++) $('sign' + i).checked = p.axisSign[i] < 0;
    $('smooth').value = Math.round(p.smoothing * 100);
    text('val', $('smooth').value + '%');
    $('undo').disabled = !previous;
    text(
        'diff',
        'Changed from defaults · ' +
            (Object.keys(defaults)
                .filter((k) => JSON.stringify(p[k]) !== JSON.stringify(defaults[k]))
                .join(', ') || 'none'),
    );
    text('warning', data.warning || '');
    if (data.warning) toast(data.warning);
    text('version', 'Sony Head Tracker ' + data.version + ' · Windows');
    text('bindings', 'Active profile · ' + data.active);
    if (data.active !== state.current) toast('Using ' + data.active + ' for this application');
    if (data.repair >= 0) {
        $('repairComparison').hidden = false;
        text('before', data.beforeRepair || 'Not recorded');
        text(
            'repair',
            data.repair === 0
                ? 'Windows repair finished. Check for live motion.'
                : data.repair === 5
                  ? 'Repair cancelled.'
                  : 'Repair could not restore the sensor. Open Diagnostics to review the report.',
        );
        go('Setup');
    }
    populate();
    ports();
    if (page === 'Outputs') curve();
}
function change(fn) {
    previous = structuredClone(state);
    fn();
    send('save', { data: state });
}
$('undo').onclick = () => {
    if (previous) {
        state = previous;
        previous = null;
        send('save', { data: state });
    }
};
$('sensor').onchange = async (e) => {
    const device = e.target.value;
    if (
        await ask(
            'Switch motion sensor?',
            'The tracking reference will reset. Your choice stays on this PC.',
        )
    )
        change(() => (state.device = device));
    else populate();
};
$('pick').onchange = $('profile').onchange = async (e) => {
    const a = state.profiles.find((item) => item.name === e.target.value);
    if (!frame.live || (await ask('Use ' + a.name + '?', describe(a))))
        change(() => (state.current = a.name));
    else e.target.value = state.current;
};
function describe(a) {
    return (
        'Axis order ' +
        a.axisSource.map((i) => 'XYZ'[i]).join('') +
        ' · response ' +
        Math.round(a.smoothing * 100) +
        '% · UDP ' +
        a.udpPort +
        ' · OSC ' +
        (a.osc || 'off') +
        ' · gain ' +
        a.gain +
        '×'
    );
}
for (const id of ['dup', 'rename'])
    $(id).onclick = async () => {
        const name = await ask(
            id === 'dup' ? 'Duplicate profile' : 'Rename profile',
            'Choose a unique name.',
            p.name + (id === 'dup' ? ' copy' : ''),
        );
        if (!name) return;
        if (state.profiles.some((a) => a.name.toLowerCase() === name.toLowerCase()))
            return toast('That name is already taken');
        change(() => {
            if (id === 'dup') state.profiles.push({ ...structuredClone(p), name, app: '' });
            else p.name = name;
            state.current = name;
        });
    };
$('remove').onclick = async () => {
    if (state.profiles.length === 1) return toast('Keep at least one profile');
    if (await ask('Delete ' + p.name + '?', 'You can undo this until the next edit.'))
        change(() => {
            state.profiles = state.profiles.filter((a) => a !== p);
            state.current = state.profiles[0].name;
        });
};
$('reset').onclick = async () => {
    if (await ask('Reset this profile?', describe(defaults)))
        change(() => Object.assign(p, structuredClone(defaults)));
};
$('smooth').oninput = () => text('val', $('smooth').value + '%');
$('smooth').onchange = () => change(() => (p.smoothing = Number($('smooth').value) / 100));
$('unity').onclick = () =>
    change(() => {
        p.gain = 1;
        p.dead = 0;
    });
$('order').onchange = () =>
    change(() => (p.axisSource = [...$('order').value].map((c) => 'XYZ'.indexOf(c))));
for (let i = 0; i < 3; i++)
    $('sign' + i).onchange = (e) => change(() => (p.axisSign[i] = e.target.checked ? -1 : 1));
for (const id of [...Object.keys(preferences), 'hold', 'automatic', 'track', 'json', 'correction'])
    $(id).onchange = (e) => {
        if (id === 'closeTray' && e.target.checked)
            toast('Closing hides the window. Right-click the tray icon to quit.');
        change(
            () => ((['track', 'json', 'correction'].includes(id) ? p : state)[id] = e.target.checked),
        );
    };
for (const id of ['theme', 'padCenter', 'padPause', 'key'])
    $(id).onchange = (e) => {
        if (
            id.startsWith('pad') &&
            Number(e.target.value) &&
            Number(e.target.value) === state[id === 'padCenter' ? 'padPause' : 'padCenter']
        ) {
            e.target.value = state[id] || 0;
            return toast('Choose different controller buttons');
        }
        change(() => (state[id] = id === 'theme' ? e.target.value : Number(e.target.value)));
    };
for (const id of ['udpPort', 'osc', 'gain', 'dead'])
    $(id).onchange = (e) => {
        const val = e.target.valueAsNumber,
            a = { ...p, [id]: val };
        if (
            !Number.isFinite(val) ||
            !e.target.validity.valid ||
            [a.udpPort, a.udpPort + 1].includes(a.osc)
        ) {
            e.target.value = p[id];
            return toast('Enter a valid value. OSC needs its own port.');
        }
        change(() => (p[id] = val));
    };
$('app').onchange = (e) => {
    const val = e.target.value.trim();
    if (val && state.profiles.some((a) => a !== p && a.app.toLowerCase() === val.toLowerCase())) {
        e.target.value = p.app;
        return toast('This app already has a profile');
    }
    change(() => (p.app = val));
};
$('copy').onclick = () => send('copy', { text: $('report').value });
const models = [
    ['WH-1000XM5', 'Windows · 2.4.1 · Dec 2026 · HID repair for Code 10'],
    ['WF-1000XM5', 'Windows · community'],
    ['WH-1000XM6', 'Windows · community'],
    ['WF-1000XM6', 'Windows and macOS 15.8.2 · community'],
    ['ULT WEAR', 'Windows and macOS · may need audio'],
    ['LinkBuds S', 'Windows 11 25H2 · firmware 4.3.1 · after repair'],
    ['LinkBuds Fit / Open', 'Awaiting verification'],
    ['WH-1000XM4 / XM3', 'No verified head tracking'],
    ['AirPods', 'Unsupported protocol'],
];
function rows(id, items) {
    $(id).replaceChildren(
        ...items.map(([label, value]) => {
            const r = document.createElement('div'),
                s = document.createElement('span');
            r.className = 'row';
            s.textContent = value;
            s.className = 'muted';
            r.append(label, s);
            return r;
        }),
    );
}
$('search').oninput = () =>
    rows(
        'models',
        models.filter((pair) => pair.join(' ').toLowerCase().includes($('search').value.toLowerCase())),
    );
$('search').oninput();
let stage = -1,
    peaks = [0, 0, 0],
    results = [];
function check(n) {
    stage = n;
    peaks = [0, 0, 0];
    text(
        'instruction',
        [
            'Turn to your left, then face forward.',
            'Nod upward, then face forward.',
            'Tilt toward your right shoulder, then return.',
        ][n] || 'Face forward. Begin to recenter and check each axis.',
    );
    text('assessment', '');
    text('calibrate', stage === -1 ? 'Begin check' : 'Check movement');
}
$('again').onclick = () => check(-1);
$('calibrate').onclick = async () => {
    if (!frame.live) return toast('Start tracking first');
    if (frame.demo) return toast('Use a real headset for calibration');
    if (stage < 0) {
        results = [];
        send('center');
        check(0);
        return;
    }
    const dominant = peaks.map(Math.abs).indexOf(Math.max(...peaks.map(Math.abs)));
    const amount = peaks[dominant];
    if (
        Math.abs(amount) < 10 ||
        peaks.some((a, i) => dominant !== i && Math.abs(a) > Math.abs(amount) * 0.5) ||
        results.some((r) => r.dominant === dominant)
    ) {
        peaks = [0, 0, 0];
        return text(
            'assessment',
            'Unclear or coupled movement. Face forward, then repeat this movement slowly.',
        );
    }
    results.push({ dominant, amount });
    if (stage < 2) {
        check(stage + 1);
        text('assessment', axes[dominant] + ' peak ' + amount.toFixed(1) + '° recorded.');
        return;
    }
    check(-1);
    // Euler yaw, pitch and roll correspond to the mapped Z, Y and X axes.
    const order = results.map((r) => p.axisSource[2 - r.dominant]).reverse();
    const signs = results.map((r) => Math.sign(r.amount) * p.axisSign[2 - r.dominant]).reverse();
    const detail = results
        .map((r, i) => axes[i] + ' measured on ' + axes[r.dominant] + ' (' + r.amount.toFixed(1) + '°)')
        .join(' · ');
    text('assessment', detail);
    const inv = signs.map((s, i) => (s < 0 ? 'XYZ'[i] : '')).join('') || 'none';
    if (
        await ask(
            'Apply the suggested mapping?',
            detail +
                '. Use ' +
                order.map((i) => 'XYZ'[i]).join('') +
                ', invert ' +
                inv +
                '. Left, up and right tilt will be positive. Confirm directions in your receiver.',
        )
    ) {
        change(() => {
            p.axisSource = order;
            p.axisSign = signs;
        });
        send('center');
    }
};
const signed = (value) => (value > 0 ? '+' : '') + value.toFixed(3);
function setDriftFields(rate, strength) {
    $('driftDirection').value = rate < 0 ? '-1' : '1';
    $('driftMagnitude').value = Math.abs(rate).toFixed(3);
    $('driftStrength').value = strength;
    previewDrift();
}
function driftValue() {
    return Number($('driftDirection').value) * Number($('driftMagnitude').value);
}
function previewDrift() {
    const strength = Number($('driftStrength').value);
    const valid = $('driftMagnitude').validity.valid;
    text('driftPercent', strength + '%');
    $('applyDrift').disabled = !valid;
    text(
        'effectiveDrift',
        valid
            ? 'Preview · ' +
                  signed((-driftValue() * strength) / 100) +
                  '°/min   ·   Saved · ' +
                  signed((-p.yawDrift * p.driftStrength) / 100) +
                  '°/min'
            : 'Enter a drift magnitude between 0 and 5° per minute.',
    );
}
for (const id of ['driftDirection', 'driftMagnitude', 'driftStrength']) $(id).oninput = previewDrift;
$('drift').onclick = () => {
    if (frame.driftState === 'running') return send('measure', { seconds: 0 });
    if (!frame.live || frame.demo) return toast('The test requires a live headset');
    send('measure', { seconds: Number($('minutes').value) });
};
$('useRate').onclick = () => {
    if (frame.driftState !== 'measured' || frame.driftWarmup) return;
    setDriftFields(frame.driftRate, 100);
    toast('Review the direction and strength, then apply to your profile.');
};
$('applyDrift').onclick = () => {
    if (!$('driftMagnitude').reportValidity()) return;
    change(() => {
        p.yawDrift = driftValue();
        p.driftStrength = Number($('driftStrength').value);
    });
    toast('Profile updated. Recenter when facing forward.');
};
$('clearDrift').onclick = () =>
    change(() => {
        p.yawDrift = 0;
        p.driftStrength = 100;
    });
function measure(f) {
    const running = f.driftState === 'running';
    $('minutes').disabled = running;
    $('driftProgress').hidden = !running;
    $('driftProgress').value = Math.max(0, 1 - f.driftRemaining / Number($('minutes').value));
    $('useRate').hidden = f.driftState !== 'measured' || f.driftWarmup;
    text('drift', running ? 'Cancel test' : 'Start test');
    const summary = signed(f.driftRate) + '°/min · peak ' + f.driftPeak.toFixed(2) + '°';
    const details = {
        running: Math.ceil(f.driftRemaining) + 's left · yaw change ' + signed(f.driftDelta) + '°',
        measured: f.driftWarmup
            ? summary + ' · Started during warm-up. Repeat now that the sensor has had time to settle.'
            : summary + ' · Before manual compensation. Confirm with a longer run before saving.',
        interrupted: 'Signal or reference changed. Recenter, then start a new test.',
        moved: 'Movement detected. Place the headset on a stable surface and try again.',
        unstable: summary + ' · Inconsistent drift. Let the sensor settle, then run a longer test.',
        negligible: summary + ' · Too small to recommend a correction. Try a longer run.',
    };
    text('result', details[f.driftState] || 'No changes are applied during measurement.');
}

// Shared high-DPI canvas for the diagnostic graphs.
function canvas(id) {
    const el = $(id),
        w = el.clientWidth,
        h = el.clientHeight,
        d = window.devicePixelRatio;
    if (!w || !h) return [];
    if (el.width !== Math.round(w * d) || el.height !== Math.round(h * d)) {
        el.width = Math.round(w * d);
        el.height = Math.round(h * d);
    }
    const c = el.getContext('2d');
    c.setTransform(d, 0, 0, d, 0, 0);
    c.clearRect(0, 0, w, h);
    return [c, w, h];
}
function line(c, points, color, width = 1, fill = null) {
    c.beginPath();
    for (const [x, y] of points) c.lineTo(x, y);
    if (fill) {
        c.fillStyle = fill;
        c.fill();
    }
    c.strokeStyle = color;
    c.lineWidth = width;
    c.stroke();
}
function chart() {
    const [c, w, h] = canvas('chart');
    if (!c) return;
    const palette = colors(),
        width = w - 43;
    let range = 30;
    for (const row of history)
        for (const n of row) range = Math.max(range, Math.ceil(Math.abs(n) / 30) * 30);
    const y = (n) => h / 2 - (n * (h - 18)) / (range * 2);
    c.setLineDash([]);
    c.font = '11px Segoe UI';
    c.textAlign = 'left';
    c.fillStyle = palette[4];
    for (const n of [-range, 0, range]) {
        c.fillText(n + '°', 0, y(n) + 4);
        line(
            c,
            [
                [40, y(n)],
                [w, y(n)],
            ],
            n === 0 ? palette[5] : palette[3],
        );
    }
    for (let i = 0; i <= 12; i++)
        line(
            c,
            [
                [40 + (width * i) / 12, 9],
                [40 + (width * i) / 12, h - 9],
            ],
            palette[3],
            0.6,
        );
    if (!history.length) {
        c.fillStyle = palette[4];
        c.textAlign = 'center';
        c.fillText('Waiting for samples', w / 2, h / 2 - 10);
    }
    for (let i = 0; i < ($('compare').checked ? 4 : 3); i++) {
        c.setLineDash([[], [8, 3], [2, 3], [4, 4]][i]);
        line(
            c,
            history.map((row, j) => [w - 2 - ((history.length - 1 - j) * width) / 299, y(row[i])]),
            palette[i === 3 ? 4 : i],
            i === 0 ? 2 : 1.5,
        );
    }
}
function curve() {
    const [c, w, h] = canvas('curve');
    if (!c || !p) return;
    const [mint, , , grid, muted] = colors();
    const max = 30 * Math.max(1, p.gain);
    line(
        c,
        [
            [0, h / 2],
            [w, h / 2],
        ],
        grid,
    );
    line(
        c,
        [
            [w / 2, 0],
            [w / 2, h],
        ],
        grid,
    );
    line(
        c,
        [
            [0, h / 2 + (30 / max) * 42],
            [w, h / 2 - (30 / max) * 42],
        ],
        muted,
    );
    line(
        c,
        [-30, -p.dead, p.dead, 30].map((x) => [
            w / 2 + (x * w) / 60,
            h / 2 - ((Math.sign(x) * Math.max(0, Math.abs(x) - p.dead) * p.gain) / max) * 42,
        ]),
        mint,
        2,
    );
}
let lastPaint = 0,
    lastHealth = 0;
function render(f) {
    if (!state) return;
    const changed = f.seq !== sequence,
        angles = f.angles;
    if (f.demo !== frame.demo || f.backend !== frame.backend || f.resets !== frame.resets) history = [];
    frame = f;
    sequence = f.seq;
    if (changed && f.live) {
        history.push([...angles, f.raw[0]]);
        if (history.length > 300) history.shift();
        if (stage >= 0 && page === 'Calibration')
            angles.forEach((n, i) => {
                if (Math.abs(n) > Math.abs(peaks[i])) peaks[i] = n;
            });
    }
    if (page === 'Calibration') measure(f);
    if (performance.now() - lastPaint < (page === 'Tracking' ? 28 : 65)) return;
    lastPaint = performance.now();
    document.querySelector('header').hidden = document.querySelector('main').hidden = f.compact;
    $('mini').hidden = !f.compact;
    const title = f.paused ? 'Paused' : f.state;
    const values = angles.map((n) => (f.live ? n.toFixed(1) + '°' : '—'));
    text('miniPause', f.paused ? 'Resume' : 'Pause');
    text('miniState', title + ' · ' + (f.age >= 0 ? Math.round(f.age) + ' ms' : 'no signal'));
    text('angles', values.join('    '));
    if (f.compact) return;
    if (!$('repairComparison').hidden)
        text(
            'after',
            f.demo
                ? 'Demo'
                : f.live
                  ? 'Receiving motion'
                  : f.backend
                    ? 'Sensor silent'
                    : 'No motion sensor',
        );
    const busy = f.repairBusy;
    const canRepair = !f.demo && !f.backend && !devices.length;
    const deviceTitle =
        f.name ||
        (f.serviceFound
            ? 'Sony headphones'
            : f.backend
              ? 'Head tracker'
              : devices.length
                ? 'Select a sensor'
                : 'Connect your headset');
    const needsSelection = !f.backend && devices.length > 0;
    text(
        'status',
        busy
            ? 'Repairing tracker'
            : f.serviceFound
              ? 'Bluetooth connected · Motion unavailable'
              : needsSelection
                ? 'Sensor found'
                : title,
    );
    $('status').classList.toggle('good', f.live && !f.paused);
    $('status').classList.toggle('warn', !f.live && f.serviceFound);
    text('device', f.demo ? 'Simulated motion' : deviceTitle);
    text(
        'phones',
        f.headphones && !f.headphones.startsWith('Headphones:')
            ? f.headphones
            : 'Noise control, battery and EQ',
    );
    text('source', f.backend || 'No motion sensor');
    const profile = state.profiles.find((a) => a.name === activeName) || p;
    const routes = [profile.track && 'OpenTrack', profile.json && 'JSON', profile.osc && 'OSC'].filter(
        Boolean,
    );
    text('routes', routes.join(' · ') || 'All outputs off');
    $('recovery').hidden = f.live || f.demo;
    $('liveActions').hidden = !f.live && !f.demo;
    for (const b of all('[data-cmd="repair"]')) {
        b.hidden = !canRepair;
        b.disabled = busy;
    }
    for (const b of all('[data-cmd="refresh"],[data-cmd="wake"],[data-cmd="probe"],#demo'))
        b.disabled = busy;
    $('retry').title = f.checking ? 'Checking for a sensor…' : 'Refresh motion sensor';
    text('pause', f.paused ? 'Resume' : 'Pause');
    $('resume').hidden = !f.paused;
    text('delay', f.countdown ? 'Cancel ' + f.countdown : '3s timer');
    text('demo', f.demo ? 'Exit demo' : 'Try demo');
    $('send').hidden = !f.demo;
    text('send', f.send ? 'Stop demo output' : 'Send demo');
    $('guide').hidden = f.demo || f.paused;
    $('guide').dataset.go = f.live ? 'Calibration' : 'Setup';
    text('guide', f.live ? 'Calibrate' : needsSelection ? 'Choose a sensor' : 'Connection help');
    const message = f.failedStart
        ? 'Windows couldn’t start the motion sensor (Code 10).'
        : hidChild === false
          ? 'Windows hasn’t loaded the motion sensor.'
          : 'Audio is connected. Motion tracking still needs Windows access.';
    text(
        'hint',
        f.demo
            ? f.send
                ? 'Sending simulated motion to your enabled outputs.'
                : 'Preview only. No motion is being sent.'
            : f.live
              ? f.paused
                  ? 'Sending is paused. Your headset is still tracking.'
                  : 'Face forward and recenter to set your neutral position.'
              : f.repairNote ||
                (f.backend
                    ? 'Play audio on your headset or try a silent wake in Connection.'
                    : needsSelection
                      ? 'Select your tracker on the Connection page.'
                      : f.serviceFound
                        ? message + ' Allow the Windows prompt to restore tracking.'
                        : f.checking
                          ? 'Checking for a connected headset…'
                          : 'Connect via Bluetooth. If audio works, select Repair Tracker and allow the Windows prompt.'),
    );
    text(
        'step',
        f.demo || busy
            ? ''
            : f.live
              ? Math.round(f.hz) + ' Hz'
              : f.checking
                ? 'Checking…'
                : 'Retry in ' + f.retry + 's',
    );
    text(
        'sensorState',
        f.backend
            ? (f.live ? 'Receiving motion via ' : 'Waiting for motion from ') + f.backend
            : f.serviceFound
              ? message
              : needsSelection
                ? 'Check the selected sensor.'
                : 'No motion sensor found.',
    );
    if (f.repairNote) text('repair', f.repairNote);
    if (f.live && !f.demo && !$('repairComparison').hidden)
        text('repair', 'Motion tracking is working.');
    if (page === 'Tracking') {
        all('.meters strong').forEach((el, i) => (el.textContent = values[i]));
        headView.update(f);
        all('.track i').forEach((bar, i) => {
            const a = f.live ? Math.max(-50, Math.min(50, (angles[i] / 90) * (i === 0 ? -50 : 50))) : 0;
            bar.style.left = 50 + Math.min(0, a) + '%';
            bar.style.width = Math.abs(a) + '%';
        });
    }
    if (page === 'Session' && lastPaint - lastHealth > 250) {
        chart();
        text(
            'stats',
            f.hz.toFixed(1) +
                ' Hz     ·     ' +
                (f.age < 0 ? 'No packets' : Math.round(f.age) + ' ms since last packet') +
                '     ·     ' +
                f.gaps +
                ' gaps     ·     ' +
                f.resets +
                ' reference resets',
        );
    }
    if (page === 'Calibration')
        all('#bars label').forEach((l, i) => {
            l.querySelector('progress').value = Math.abs(angles[i]);
            l.lastChild.textContent = values[i];
        });
    if (page === 'Session' && lastPaint - lastHealth > 250) {
        lastHealth = lastPaint;
        text('trace', f.recording ? 'Stop recording' : 'Record');
        text('size', f.trace + ' samples in memory');
        text('packet', f.packet || 'No raw HID packet');
        rows('health', [
            ['Duration', Math.floor(f.duration / 60) + 'm ' + Math.floor(f.duration % 60) + 's'],
            ['Packets per second', f.hz.toFixed(1)],
            ['Receive latency', f.latency < 0 ? 'Unavailable' : f.latency.toFixed(1) + ' ms'],
            ['Gaps over 500 ms', f.gaps],
            ['Reference resets', f.resets],
            ['Recenters', f.centers],
            ['Sent / errors', f.sent + ' / ' + f.errors],
        ]);
    }
}
window.chrome.webview.addEventListener('message', async ({ data: o }) => {
    if (o.settings) populateSettings(o);
    if (o.openSound) go('Sound');
    if (o.choices) {
        devices = o.choices;
        chosen = o.selected;
        populate();
    }
    if (o.advertised) {
        serviceNames = o.advertised;
        hidChild = o.hidChild;
        populate();
        if (!serviceNames.length)
            text('services', 'No advertised tracking service found. Check firmware and pairing.');
    }
    if (o.repairStatus) {
        $('repairComparison').hidden = false;
        text('before', frame.failedStart ? 'Code 10' : 'Unavailable');
        text('repair', o.repairStatus);
    }
    if (o.notice) toast(o.notice);
    if (o.report) $('report').value = o.report;
    if (o.import) {
        const candidate = { ...defaults, ...o.import };
        if (await ask('Replace current tuning?', describe(candidate)))
            change(() => {
                for (const k of Object.keys(defaults)) if (k !== 'app') p[k] = candidate[k];
            });
    }
    if (o.angles) render(o);
});
window.addEventListener('resize', () => {
    if (frame.angles) {
        if (page === 'Tracking') headView.update(frame, true);
        if (page === 'Session') chart();
        if (page === 'Outputs') curve();
    }
});
go('Tracking');
send('ready');
