import assert from "node:assert/strict";
import { panelFrameFilter } from "./panel-frames.mjs";

const filter = panelFrameFilter();
const frame = new Uint8Array([1]).buffer;
const audio = new Uint8Array([2]).buffer;
const uart = data => JSON.stringify({ t: "serial", src: "uart0", data });

assert.equal(filter(frame), frame);
assert.equal(filter(uart("\x1e\n")), null);
assert.equal(filter(frame), null);
assert.equal(filter(audio), audio);
assert.equal(filter(uart("@B00000001\n")), uart("@B00000001\n"));
assert.equal(filter(uart("\x1f\n@E\n")), uart("@E\n"));
assert.equal(filter(frame), frame);

filter(uart("\x1e"));
assert.equal(filter(frame), null);
const board = JSON.stringify({ t: "board", name: "mosaico" });
assert.equal(filter(board), board);
assert.equal(filter(frame), null);
assert.equal(panelFrameFilter()(frame), frame);

console.log("Panel frames stay hidden during a refresh, with serial and audio intact.");
