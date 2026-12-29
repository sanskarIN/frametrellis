// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 Sanskar and FrameTrellis contributors

import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
import {test} from 'node:test';
import {createContext, Script} from 'node:vm';

// Execute the control's real gesture methods with explicit pointer/transport stubs.
// This tests stored values, not QML event delivery or MLT rendering.
const source = readFileSync(new URL('../src/ui/qml/controls/TransformOverlay.qml', import.meta.url), 'utf8');
const first = source.indexOf('    function bounded(');
const last = source.indexOf('    onTokenChanged:', first);
assert.ok(first >= 0 && last > first, 'Could not locate transform gesture methods');
const methods = new Script(source.slice(first, last), {filename: 'TransformOverlay.qml'});
const area = {mapToItem(_item, x, y) { return {x, y}; }};
const width = 160;
const height = 90;
const centre = {x: width / 2, y: height / 2};
function pointer(degrees, radius = 32) {
    const radians = degrees * Math.PI / 180;
    return {x: centre.x + Math.cos(radians) * radius, y: centre.y + Math.sin(radians) * radius};
}
function fixture(rotation = 0) {
    let endCount = 0;
    const edits = [];
    const state = createContext({
        width, height, overlay: {}, mode: '', token: 'clip:10', editToken: '',
        previousRotationAngle: 0, dragRotation: 0, hasRotationAngle: false,
        automation: {x: 0, y: 0, scale: 1, rotation, canEdit: true},
        app: {timeline: {
            endEdit() { endCount++; },
            setTransformAtPlayhead(x, y, scale, angle) { edits.push({x, y, scale, angle}); return true; }
        }}
    });
    methods.runInContext(state);
    return {
        state, edits, endCount: () => endCount,
        begin: (position, kind = 'rotate') => state.beginDrag(kind, area, position),
        update: position => state.updateDrag(area, position),
        finish: () => state.finishDrag()
    };
}
function near(actual, expected) {
    assert.ok(Math.abs(actual - expected) < 1e-9, `expected ${expected}, got ${actual}`);
}

for (const sign of [1, -1]) {
    test(`rotation unwraps a full ${sign > 0 ? 'clockwise' : 'counterclockwise'} turn`, () => {
        const f = fixture();
        f.begin(pointer(0));
        const expected = [100, 170, 190, 260, 320, 360, 420].map(angle => sign * angle);
        for (const angle of expected) f.update(pointer(angle));
        assert.equal(f.edits.length, expected.length);
        expected.forEach((angle, i) => near(f.edits[i].angle, angle));
        // The unwrapped end value determines the signed midpoint of a linear segment.
        near(f.edits.at(-1).angle / 2, sign * 210);
        f.finish();
        assert.equal(f.endCount(), 2); // close previous edit context, then the single drag
    });

    test(`rotation saturates at ${sign * 3600} and reverses immediately`, () => {
        const f = fixture(sign * 3590);
        f.begin(pointer(0));
        f.update(pointer(sign * 30));
        f.update(pointer(sign * 50)); // held at limit, no redundant edit
        f.update(pointer(sign * 40));
        assert.equal(f.edits.length, 2);
        near(f.edits[0].angle, sign * 3600);
        near(f.edits[1].angle, sign * 3590);
    });
}

test('centre and invalid samples reanchor without a spurious keyframe or angle', () => {
    const f = fixture();
    f.begin(centre);
    f.update(pointer(80)); // establish an anchor
    f.update(pointer(100));
    f.update(pointer(100, 0.2)); // pointer is too close to the centre
    f.update(pointer(-100)); // reanchor, not a long guessed turn
    f.update(pointer(-80));
    f.update({x: NaN, y: centre.y});
    f.update(pointer(160)); // reanchor again
    f.update({x: Infinity, y: centre.y});
    f.update(pointer(-160));
    f.update(pointer(-150));
    assert.equal(f.edits.length, 3);
    [20, 40, 50].forEach((angle, i) => near(f.edits[i].angle, angle));
});

test('stale drag token and paused/out-of-scope editing finish without further commits', () => {
    for (const stop of [f => { f.state.token = 'clip:11'; }, f => { f.state.automation.canEdit = false; }]) {
        const f = fixture();
        f.begin(pointer(0));
        f.update(pointer(30));
        stop(f);
        f.update(pointer(80));
        f.finish();
        assert.equal(f.edits.length, 1);
        assert.equal(f.state.mode, '');
        assert.equal(f.endCount(), 2);
    }
});

test('move and uniform scale retain canvas-relative semantics', () => {
    const move = fixture(20);
    move.begin(pointer(0), 'move');
    move.update(pointer(0, 48));
    near(move.edits[0].x, 16 / width);
    near(move.edits[0].angle, 20);
    const scale = fixture(20);
    scale.begin(pointer(0), 'scale');
    scale.update(pointer(0, 64));
    near(scale.edits[0].scale, 2);
    near(scale.edits[0].angle, 20);
});
