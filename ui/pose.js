// Head orientation in display coordinates. The axis check defines positive
// yaw as left, positive pitch as up and positive roll as right ear down.
const headView = (function () {
    const rad = Math.PI / 180;
    function modelFor(name = '') {
        const key = name.toUpperCase().replace(/[^A-Z0-9]/g, '');
        if (/LINKBUDS|WFLS900N/.test(key)) return 'links';
        if (/WF1000XM6/.test(key)) return 'wf6';
        if (/WF/.test(key)) return 'wf5';
        if (/ULTWEAR|WHULT900N/.test(key)) return 'ult';
        if (/WH1000XM6/.test(key)) return 'xm6';
        return 'xm5';
    }
    function rotation(angles, above) {
        const [yaw, pitch, roll] = angles.map((v) => v * rad);
        const y = Math.cos(yaw),
            s = Math.sin(yaw);
        const p = Math.cos(pitch),
            t = Math.sin(pitch);
        const r = Math.cos(roll),
            q = Math.sin(roll);
        // Column-major basis. Roll is around the direction vector, so it
        // cannot turn the pointer when the user only tilts an ear down.
        const right = [y, 0, s],
            up = [s * t, p, -y * t],
            forward = [-s * p, t, y * p];
        const orient = ([x, y, z]) => (above ? [x, z, y] : [x, y, z]);
        return [
            ...orient(right.map((v, i) => r * v - q * up[i])),
            ...orient(up.map((v, i) => r * v + q * right[i])),
            ...orient(forward),
        ];
    }
    function describe([yaw, pitch]) {
        const parts = [];
        function angle(value, positive, negative) {
            if (Math.abs(value) >= 0.5)
                parts.push(Math.round(Math.abs(value)) + '° ' + (value > 0 ? positive : negative));
        }
        angle(yaw, 'left', 'right');
        angle(pitch, 'up', 'down');
        if (!parts.length) parts.push('Straight ahead');
        return parts.join(' · ');
    }
    if (typeof document === 'undefined') return { rotation, modelFor, describe };
    const get = (id) => document.getElementById(id);
    const canvas = get('pose'),
        overlay = get('sight'),
        heading = get('heading');
    const ctx = overlay.getContext('2d');
    const reduced = matchMedia('(prefers-reduced-motion: reduce)');
    let above = false,
        last,
        draw,
        lastKey = '',
        lastStatic = '';
    function gpuRenderer() {
        const gl = canvas.getContext('webgl', {
            alpha: true,
            antialias: true,
            depth: true,
            powerPreference: 'low-power',
        });
        if (!gl) return null;
        const program = gl.createProgram();
        function shader(type, src) {
            const item = gl.createShader(type);
            gl.shaderSource(item, src);
            gl.compileShader(item);
            if (!gl.getShaderParameter(item, gl.COMPILE_STATUS)) throw Error(gl.getShaderInfoLog(item));
            gl.attachShader(program, item);
            gl.deleteShader(item);
        }
        shader(
            gl.VERTEX_SHADER,
            [
                'attribute vec3 point, normal;',
                'attribute float material;',
                'uniform mat3 orientation;',
                'uniform vec4 viewport;',
                'varying vec3 N, V;',
                'varying float surface;',
                'void main() {',
                '    vec3 pos = point / 4096.0;',
                '    V = orientation * pos;',
                '    N = orientation * normal;',
                '    surface = material;',
                '    gl_Position = vec4(V.xy * viewport.xy + viewport.zw, -V.z * 0.18, 1.0);',
                '}',
            ].join('\n'),
        );
        shader(
            gl.FRAGMENT_SHADER,
            [
                'precision mediump float;',
                'varying vec3 N,V;',
                'varying float surface;',
                'void main(){',
                ' vec3 n=normalize(N);',
                ' vec3 view=normalize(vec3(-V.xy,22.-V.z));',
                ' vec3 ref=reflect(-view,n);',
                ' float fresnel=pow(1.0-clamp(dot(n,view),0.,1.),3.0);',
                ' float key=dot(n,normalize(vec3(-.56,.84,.65)));',
                ' float light=0.62+0.38*key+.22*n.y;',
                ' float softbox=smoothstep(.18,.96,ref.y)*smoothstep(-.85,.2,-ref.x);',
                ' float strip=exp(-38.*pow(abs(dot(ref,normalize(vec3(1.,.42,.1)))+.58),2.0));',
                ' float kicker=pow(max(0.,dot(ref,normalize(vec3(.88,.38,-.51)))),9.);',
                ' vec3 tint=vec3(.7,.78,1.);',
                ' vec3 base=surface<1.5?vec3(.107,.115,.154):surface<2.5?vec3(.177,.193,.245):',
                '       surface<3.5?vec3(.24,.26,.32):surface<4.5?vec3(.92,.73,.48):',
                '       surface<5.5?vec3(.041,.043,.066):surface<6.5?vec3(.3,.84,.95):vec3(.064,.07,.097);',
                ' float fabric=surface<1.5||surface>6.5?1.:0.;',
                ' float spec=surface>3.5&&surface<4.5?1.6:mix(.84,.49,fabric);',
                ' vec3 color=base*(light+.14)+spec*(.18*softbox+.08*strip+.37*kicker*tint+.28*fresnel*tint);',
                ' if(surface>6.5) color=base*(.86+.12*sin(gl_FragCoord.x*2.2)*sin(gl_FragCoord.y*2.2));',
                ' color+=(fract(52.982*fract(dot(gl_FragCoord.xy,vec2(.06711,.00584))))-.5)*(.012+.018*fabric);',
                ' gl_FragColor=vec4(color,1.);',
                '}',
            ].join('\n'),
        );
        gl.linkProgram(program);
        if (!gl.getProgramParameter(program, gl.LINK_STATUS)) throw Error(gl.getProgramInfoLog(program));
        gl.useProgram(program);
        gl.enable(gl.DEPTH_TEST);
        const orientation = gl.getUniformLocation(program, 'orientation'),
            viewport = gl.getUniformLocation(program, 'viewport');
        const attr = ['point', 'normal', 'material'].map((name) => gl.getAttribLocation(program, name));
        attr.forEach((a) => gl.enableVertexAttribArray(a));
        const cache = new Map();
        function buffer(target, bytes) {
            const b = gl.createBuffer();
            gl.bindBuffer(target, b);
            gl.bufferData(target, bytes, gl.STATIC_DRAW);
            return b;
        }
        function mesh(key) {
            if (cache.has(key)) return cache.get(key);
            const bytes = Uint8Array.from(atob(poseData[key]), (v) => v.charCodeAt(0));
            const end = 4 + 10 * new DataView(bytes.buffer).getUint32(0, true);
            const part = {
                v: buffer(gl.ARRAY_BUFFER, bytes.subarray(4, end)),
                i: buffer(gl.ELEMENT_ARRAY_BUFFER, bytes.subarray(end)),
                count: (bytes.length - end) / 2,
            };
            cache.set(key, part);
            return part;
        }
        return (model, matrix, scale, x, y, w, h) => {
            gl.viewport(0, 0, canvas.width, canvas.height);
            gl.clear(gl.COLOR_BUFFER_BIT | gl.DEPTH_BUFFER_BIT);
            gl.uniformMatrix3fv(orientation, false, matrix);
            gl.uniform4f(viewport, (2 * scale) / w, (2 * scale) / h, (x * 2) / w - 1, 1 - (y * 2) / h);
            const part = mesh(model);
            gl.bindBuffer(gl.ARRAY_BUFFER, part.v);
            gl.vertexAttribPointer(attr[0], 3, gl.SHORT, false, 10, 0);
            gl.vertexAttribPointer(attr[1], 3, gl.BYTE, true, 10, 6);
            gl.vertexAttribPointer(attr[2], 1, gl.UNSIGNED_BYTE, false, 10, 9);
            gl.bindBuffer(gl.ELEMENT_ARRAY_BUFFER, part.i);
            gl.drawElements(gl.TRIANGLES, part.count, gl.UNSIGNED_SHORT, 0);
        };
    }
    function circle(x, y, r, stroke, fill) {
        ctx.beginPath();
        ctx.arc(x, y, r, 0, 2 * Math.PI);
        if (fill) {
            ctx.fillStyle = fill;
            ctx.fill();
        }
        if (stroke) {
            ctx.strokeStyle = stroke;
            ctx.stroke();
        }
    }
    function segment(x, y, x1, y1, color, width = 1) {
        ctx.lineWidth = width;
        ctx.strokeStyle = color;
        ctx.beginPath();
        ctx.moveTo(x, y);
        ctx.lineTo(x1, y1);
        ctx.stroke();
    }
    function guides(angles, x, y, r, top) {
        const style = getComputedStyle(document.documentElement);
        const color = (key) => style.getPropertyValue('--' + key).trim();
        const ink = color('mint'),
            line = color('hero-line'),
            muted = color('sub'),
            bg = color('panel');
        const yaw = angles[0] * rad;
        ctx.save();
        ctx.translate(x, y);
        ctx.lineWidth = 1;
        ctx.lineCap = 'round';
        ctx.textAlign = 'center';
        ctx.textBaseline = 'middle';
        ctx.font = '600 11px Segoe UI';
        ctx.fillStyle = muted;
        if (!top) circle(0, 0, r + 3, line, bg);
        else circle(0, 0, r, line);
        for (let i = 0; i < 36; i++) {
            const a = (i * Math.PI) / 18,
                inset = i % 9 ? 3 : 6;
            segment(
                r * Math.sin(a),
                -r * Math.cos(a),
                (r - inset) * Math.sin(a),
                -(r - inset) * Math.cos(a),
                i % 9 ? line : muted,
            );
        }
        if (!top && r > 30) {
            ctx.fillStyle = muted;
            ctx.fillText('L', -r - 12, 0);
            ctx.fillText('R', r + 12, 0);
        }
        ctx.rotate(-yaw);
        const reach = top ? r + 4 : r * 0.85;
        ctx.fillStyle = ink;
        ctx.globalAlpha = top ? 0.18 : 0.12;
        ctx.beginPath();
        ctx.moveTo(0, 0);
        ctx.arc(0, 0, r - 1, -Math.PI / 2 - 0.45, -Math.PI / 2 + 0.45);
        ctx.closePath();
        ctx.fill();
        ctx.globalAlpha = 1;
        ctx.beginPath();
        const size = top ? Math.min(16, r * 0.19) : r * 0.27;
        ctx.moveTo(0, -reach);
        ctx.lineTo(-size, -reach + size * 2.32);
        ctx.lineTo(0, -reach + size * 1.93);
        ctx.lineTo(size, -reach + size * 2.32);
        ctx.closePath();
        ctx.strokeStyle = bg;
        ctx.lineWidth = 2;
        ctx.stroke();
        ctx.fill();
        if (top) {
            segment(0, -reach + size * 1.6, 0, -r * 0.12, bg, 5);
            segment(0, -reach + size * 1.6, 0, -r * 0.12, ink, 2.8);
        } else {
            segment(0, 0, 0, r * 0.64, line, 2.5);
            segment(0, 0, 0, -reach * 0.6, ink, 2.5);
            circle(0, 0, 4, bg, ink);
        }
        ctx.restore();
    }
    function update(f, force = false) {
        last = f;
        const model = modelFor(f.name);
        const active = f.live,
            noMotion = reduced.matches;
        const viewer = get('viewer');
        if (viewer.hidden === active) {
            viewer.hidden = !active;
            viewer.closest('.hero').classList.toggle('idle', !active);
        }
        if (!active) {
            lastKey = lastStatic = '';
            return;
        }
        const viewAngles = f.angles;
        const key = [model, above, noMotion, ...viewAngles].join('|');
        if (!force && lastKey === key) return;
        lastKey = key;
        const label = describe(viewAngles);
        if (heading.textContent !== label) heading.textContent = label;
        const w = overlay.clientWidth,
            h = overlay.clientHeight;
        if (!w || !h) {
            lastKey = '';
            return;
        }
        const d = Math.min(2, window.devicePixelRatio);
        for (const el of [overlay, canvas]) {
            if (el.width !== Math.round(w * d)) el.width = Math.round(w * d);
            if (el.height !== Math.round(h * d)) el.height = Math.round(h * d);
        }
        ctx.setTransform(d, 0, 0, d, 0, 0);
        ctx.clearRect(0, 0, w, h);
        const top = above;
        const buds = model.startsWith('wf') || model === 'links';
        const topInset = 40;
        const r = Math.min((h - topInset) * 0.48, w * 0.415);
        const room = w >= 238;
        const x = !top && room ? w * 0.34 : w * 0.5,
            y = (h + topInset) / 2;
        const lens = room ? Math.min(w * 0.132, 69) : Math.min(23, w * 0.11);
        const still = noMotion;
        const cacheKey = [model, still, top, w, h].join('|');
        if (force || !still || cacheKey !== lastStatic) {
            try {
                if (draw === undefined) draw = gpuRenderer();
                const matrix = rotation(noMotion ? [0, 0, 0] : viewAngles, top);
                const scale = top
                    ? (r * 0.76) / (buds ? 0.74 : 2.36)
                    : Math.min(r / (buds ? 0.55 : 2.35), (w * 0.3) / (buds ? 0.75 : 2.48));
                const mid = buds ? 0 : 1.0;
                if (draw)
                    draw(
                        model,
                        matrix,
                        scale,
                        x - mid * matrix[3] * scale,
                        y + mid * matrix[4] * scale,
                        w,
                        h,
                    );
            } catch (err) {
                console.warn('3D view unavailable', err);
                draw = null;
            }
            lastStatic = cacheKey;
        }
        canvas.hidden = !draw;
        if (!draw || top) guides(viewAngles, w / 2, y, Math.max(18, r - 6), true);
        else guides(viewAngles, room ? w * 0.814 : w - lens - 10, room ? y : h - lens - 8, lens, false);
    }
    function repaint() {
        if (last && overlay.clientWidth) update(last, true);
    }
    for (const id of ['mirror', 'above'])
        get(id).onclick = () => {
            above = id === 'above';
            get('mirror').setAttribute('aria-pressed', !above);
            get('above').setAttribute('aria-pressed', above);
            repaint();
        };
    get('enlarge').onclick = () => {
        const expanded = get('viewer').closest('.hero').classList.toggle('zoom');
        get('enlarge').setAttribute('aria-expanded', expanded);
        get('enlarge').title = expanded ? 'Shrink preview' : 'Enlarge preview';
        get('enlarge').setAttribute('aria-label', get('enlarge').title);
        repaint();
    };
    canvas.addEventListener('webglcontextlost', (event) => {
        event.preventDefault();
        draw = null;
        repaint();
    });
    canvas.addEventListener('webglcontextrestored', () => {
        draw = undefined;
        repaint();
    });
    new ResizeObserver(repaint).observe(get('viewField'));
    reduced.addEventListener('change', repaint);
    new MutationObserver(repaint).observe(document.documentElement, {
        attributes: true,
        attributeFilter: ['data-theme'],
    });
    return { update };
})();
