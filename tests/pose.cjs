// Run with node tests/pose.cjs. The viewer has no network or runtime dependencies.
const fs = require('node:fs');
const assert = require('node:assert/strict');
const vm = require('node:vm');
const path = require('node:path');
const read = (file) => fs.readFileSync(path.join(__dirname, '..', 'ui', file), 'utf8');
const { modelFor, rotation, describe } = vm.runInNewContext(read('pose.js') + '\nheadView');
const assets = vm.runInNewContext(read('pose-data.js') + '\nposeData');

for (const [name, id] of Object.entries({
    'WH-1000XM5': 'xm5',
    'WH-1000XM6': 'xm6',
    'WF-1000XM5': 'wf5',
    'LE_WF-1000XM6': 'wf6',
    'ULT WEAR': 'ult',
    'WH-ULT900N': 'ult',
    'LinkBuds S': 'links',
    'wf-ls900n': 'links',
})) {
    assert.equal(modelFor(name), id);
    assert.ok(assets[id]);
}
assert.equal(Object.keys(assets).length, 6);
for (const encoded of Object.values(assets)) {
    const data = Buffer.from(encoded, 'base64');
    const count = data.readUInt32LE(0);
    const end = 4 + 10 * count;
    assert.ok(count > 0 && count < 65536 && end < data.length);
    assert.equal((data.length - end) % 6, 0);
    for (let i = end; i < data.length; i += 2) assert.ok(data.readUInt16LE(i) < count);
}
const close = (a, b) => assert.ok(Math.abs(a - b) < 1e-6);
function forward(angles, above, expected) {
    const m = rotation(angles, above);
    expected.forEach((v, i) => close(m[6 + i], v));
}
forward([0, 0, 0], false, [0, 0, 1]);
forward([0, 0, 0], true, [0, 1, 0]);
forward([90, 0, 0], true, [-1, 0, 0]);
forward([-90, 0, 30], false, [1, 0, 0]);
forward([180, 0, 0], true, [0, -1, 0]);
forward([0, 90, 0], false, [0, 1, 0]);
close(rotation([0, 0, 90], false)[3], 1);
assert.equal(describe([0, 0, 35]), 'Straight ahead');
assert.equal(describe([33, 9, -4]), '33° left · 9° up');
assert.equal(describe([-90, -30, 0]), '90° right · 30° down');
for (const above of [false, true]) {
    for (let yaw = -180; yaw <= 180; yaw += 9) {
        for (let pitch = -90; pitch <= 90; pitch += 10) {
            const m = rotation([yaw, pitch, 29], above);
            for (let i = 0; i < 9; i += 3) {
                for (let j = 0; j < 9; j += 3)
                    close(m[i] * m[j] + m[i + 1] * m[j + 1] + m[i + 2] * m[j + 2], i === j ? 1 : 0);
            }
        }
    }
}
console.log('PASS: six headset meshes, aliases, heading, pitch, roll and both cameras');
