// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 Sanskar and FrameTrellis contributors
import assert from "node:assert/strict";
import { readFileSync } from "node:fs";
import { test } from "node:test";

const source = readFileSync(new URL("../src/ui/qml/controls/AutomationEnvelope.qml", import.meta.url), "utf8");
const match = source.match(/onPaint:\s*\{([\s\S]*?)\n    \}\s*\n    onPointsChanged:/);
assert.ok(match, "expected executable Canvas paint body");
const paint = new Function("surface", "width", "height", "getContext", match[1]);

function execute(options) {
    const calls = [];
    const ctx = {};
    for (const cmd of ["reset", "beginPath", "moveTo", "lineTo", "closePath", "fill", "stroke", "fillRect"]) {
        ctx[cmd] = (...args) => calls.push([cmd, ...args]);
    }
    paint({ points: [], pixelsPerFrame: 1, x: 0, lineColor: "#fff",
        markersOnly: true, highlighted: false, minimum: 0, maximum: 1,
        valueField: "value", diamonds: false, ...options }, 100, 40, () => ctx);
    return calls;
}

test("transform triangles follow local frame positions and visible scroll bounds", () => {
    const calls = execute({ points: [0, 8, 15, Number.NaN, 20, 80], pixelsPerFrame: 4, x: 24 });
    assert.deepEqual(calls.filter(([cmd]) => cmd === "moveTo"), [
        ["moveTo", 5, 21], ["moveTo", 33, 21], ["moveTo", 53, 21],
    ]);
    assert.equal(calls.filter(([cmd]) => cmd === "fill").length, 3);
    assert.equal(calls.some(([cmd]) => cmd === "fillRect"), false);
});

test("zoomed-out transform marks coalesce per pixel and focused marks remain visible", () => {
    const calls = execute({ points: [0, 1, 2, 4, 8], pixelsPerFrame: 0.25, highlighted: true });
    assert.deepEqual(calls.filter(([cmd]) => cmd === "moveTo"), [
        ["moveTo", -4, 21], ["moveTo", -3, 21], ["moveTo", -2, 21],
    ]);
});

test("existing opacity envelope still draws a line and its authored square only", () => {
    const calls = execute({ markersOnly: false, points: [
        { frame: 0, value: 1, keyframe: false },
        { frame: 10, value: 0.5, keyframe: true },
        { frame: 20, value: 0, keyframe: false },
    ] });
    assert.equal(calls.filter(([cmd]) => cmd === "stroke").length, 1);
    assert.deepEqual(calls.find(([cmd]) => cmd === "fillRect"), ["fillRect", 7, 24.5, 6, 6]);
});
