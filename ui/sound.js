// Share the native control session with the tray.
(function () {
    const root = $('soundControls'),
        devices = $('audioDevice');
    let current, timer, lastList, lastControls;
    function sendAudio(action, extra = {}) {
        send('sound', { action, version: current?.version ?? -1, ...extra });
    }
    function element(parent, tag, label = '', style = '') {
        const el = document.createElement(tag);
        if (style) el.className = style;
        if (label) el.textContent = label;
        parent.append(el);
        return el;
    }
    function button(parent, name, fn, style = '') {
        const b = element(parent, 'button', name, style);
        b.onclick = fn;
        return b;
    }
    function card(parent, title) {
        const el = element(parent, 'article');
        element(el, 'h2', title);
        return el;
    }
    function slider(parent, name, value, min, max) {
        const row = element(parent, 'label', name, 'eqControl');
        const input = element(row, 'input');
        input.type = 'range';
        input.min = min;
        input.max = max;
        input.value = value;
        const out = element(row, 'output');
        input.oninput = () => (out.value = input.value);
        input.oninput();
        return input;
    }
    function draw(s) {
        root.replaceChildren();
        if (!s.connected) return;
        const columns = element(root, 'div', '', 'columns');
        const left = element(columns, 'div'),
            right = element(columns, 'div');
        function toggle(parent, key, name, on = key + ' 1', off = key + ' 0') {
            if (s[key] === undefined) return;
            const label = element(parent, 'label');
            const check = element(label, 'input');
            check.type = 'checkbox';
            check.checked = s[key];
            label.append(name);
            check.onchange = async () => {
                const enabled = check.checked,
                    version = current.version;
                check.checked = s[key];
                if (
                    key === 'multipoint' &&
                    !(await ask(
                        'Change the two-device setting?',
                        'Audio may stop briefly and your headset may reconnect.',
                    ))
                )
                    return;
                sendAudio(enabled ? on : off, { version });
            };
        }
        function picker(parent, key, label, options) {
            if (s[key] === undefined) return;
            const select = element(element(parent, 'label', label, 'stack'), 'select');
            options.forEach((v, i) => option(select, v.name ?? v, v.id ?? i));
            select.value = s[key];
            if (select.selectedIndex === -1) {
                option(select, 'Current setting', s[key]);
                select.value = s[key];
            }
            select.onchange = () => {
                sendAudio(key + ' ' + select.value);
                select.value = s[key];
            };
        }
        if (s.noise) {
            const box = card(left, 'Noise control');
            const row = element(box, 'div', '', 'actions');
            const ambient = (level = s.ambient, voice = s.voice) =>
                sendAudio('ambient ' + (level || 1) + ' ' + (voice ? 1 : 0));
            for (const [key, label] of [
                ['nc', 'Cancel noise'],
                ['ambient', 'Ambient'],
                ['off', 'Off'],
            ]) {
                const b = button(row, label, () => (key === 'ambient' ? ambient() : sendAudio(key)));
                b.setAttribute('aria-pressed', s.noise === key);
            }
            if (s.noise === 'ambient') {
                if (s.ambient !== undefined) {
                    const level = slider(box, 'Level', s.ambient, 1, s.ambientMax);
                    level.onchange = () => ambient(level.value);
                }
                toggle(
                    box,
                    'voice',
                    'Focus on voices',
                    'ambient ' + (s.ambient || 1) + ' 1',
                    'ambient ' + (s.ambient || 1) + ' 0',
                );
            }
        }
        if (s.presets) {
            const eq = card(right, 'Equalizer');
            picker(eq, 'preset', 'Preset', s.presets);
            if (s.bands) {
                const levels = [];
                if (s.bass !== undefined) levels.push(slider(eq, 'Clear Bass', s.bass, -10, 10));
                s.bands.forEach((v, i) => {
                    const hz = s.frequencies[i];
                    levels.push(
                        slider(eq, hz >= 1000 ? hz / 1000 + ' kHz' : hz + ' Hz', v, s.min, s.max),
                    );
                });
                const actions = element(eq, 'div', '', 'actions');
                button(
                    actions,
                    'Apply EQ',
                    async () => {
                        const version = current.version,
                            values = levels.map((v) => v.value).join(' ');
                        if (
                            await ask(
                                'Save this equalizer?',
                                'This writes the displayed levels to your headphones.',
                            )
                        )
                            sendAudio('eq ' + values, { version });
                    },
                    'primary',
                );
                if (s.undo) button(actions, 'Undo EQ', () => sendAudio('undo'));
            }
        }
        if (['speak', 'dsee', 'adaptive', 'power', 'vpt', 'position'].some((key) => key in s)) {
            const box = card(left, 'Listening');
            toggle(box, 'speak', 'Speak-to-Chat');
            toggle(box, 'dsee', 'DSEE audio enhancement');
            toggle(box, 'adaptive', 'Adaptive volume');
            picker(box, 'power', 'Auto power off', s.powerOptions);
            picker(box, 'vpt', 'Surround sound', s.vptOptions);
            picker(box, 'position', 'Sound position', s.positionOptions);
        }
        if (s.sources || 'multipoint' in s || 'pin' in s) {
            const box = card(right, 'Playback devices');
            toggle(
                box,
                'multipoint',
                'Connect to two devices',
                'multipoint 1 confirm',
                'multipoint 0 confirm',
            );
            toggle(box, 'pin', 'Lock playback source');
            s.sources?.forEach((source, i) => {
                element(
                    box,
                    'p',
                    source.name +
                        (source.playing ? ' · Playing' : source.connected ? ' · Connected' : ''),
                );
                if (!s.canSwitch || source.playing) return;
                const row = element(box, 'div', '', 'actions');
                button(row, 'Switch', () => sendAudio('switch ' + (i + 1)));
                if ('pin' in s) button(row, 'Switch and lock', () => sendAudio('fix ' + (i + 1)));
            });
            if (s.sources) button(box, 'Refresh devices', () => sendAudio('sources'), 'link');
        }
        const prefs = card(left, 'When connected');
        toggle(prefs, 'auto', 'Reconnect controls automatically', 'autoOn', 'autoOff');
        if ('speak' in s)
            toggle(
                prefs,
                'speechOff',
                'Turn off Speak-to-Chat on connect',
                'speechOff',
                'speechDefault',
            );
        if (s.firmware) element(prefs, 'p', 'Firmware ' + s.firmware);
    }
    function update(s) {
        current = s;
        text('audioName', s.connected ? s.name || 'Headphones' : 'Connect headphone controls');
        const list = JSON.stringify(s.devices);
        if (list !== lastList) {
            lastList = list;
            devices.replaceChildren();
            s.devices.forEach((d, i) =>
                option(devices, d.name + (d.connected ? ' · Connected' : ''), i),
            );
            const preferred = s.devices.findIndex((d) => d.connected && d.sony);
            if (preferred >= 0) devices.value = preferred;
            else if (s.devices.some((d) => d.sony)) devices.value = s.devices.findIndex((d) => d.sony);
        }
        devices.hidden = s.connected || !s.devices.length;
        $('audioConnect').hidden = devices.hidden;
        $('audioDisconnect').hidden = !s.connected;
        $('audioReload').disabled = $('audioConnect').disabled = devices.disabled = s.busy;
        root.inert = s.busy;
        const hint = s.devices.length
            ? 'Choose your paired headset. Tracking works separately.'
            : 'Pair your headphones in Windows, then refresh.';
        text(
            'audioStatus',
            [
                s.connected ? s.summary.replace(s.name + ' | ', '') : '',
                s.busy ? 'Working…' : s.message || (!s.connected ? hint : ''),
            ]
                .filter(Boolean)
                .join(' · '),
        );
        // Background status checks must not interrupt adjustments in progress.
        const { version, busy, message, summary, devices: unused, ...controls } = s;
        const key = JSON.stringify(controls);
        if (lastControls !== key) {
            draw(s);
            lastControls = key;
        }
    }
    window.chrome.webview.addEventListener('message', ({ data }) => {
        if (page === 'Sound' && data.sound) update(data.sound);
    });
    $('audioConnect').onclick = () => sendAudio('connect', { index: Number(devices.value) });
    $('audioDisconnect').onclick = () => sendAudio('disconnect');
    $('audioReload').onclick = () => sendAudio(current?.connected ? 'refresh' : 'devices');
    window.closeSound = () => clearInterval(timer);
    window.openSound = () => {
        window.closeSound();
        root.inert = true;
        $('audioConnect').disabled = true;
        sendAudio('devices');
        timer = setInterval(() => {
            if (!document.hidden) sendAudio('status');
        }, 750);
    };
})();
