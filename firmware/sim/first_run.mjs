import assert from "node:assert/strict";
import { spawn } from "node:child_process";
import { once } from "node:events";
import { writeFileSync } from "node:fs";
import { panelFrameFilter } from "./panel-frames.mjs";

const [rom] = process.argv.slice(2);
if (!rom) throw new Error("Usage from firmware/: node sim/first_run.mjs /path/to/esp32s31_rev0_rom.elf");

const build = "build/sim";
const port = 8774;
const splashPhases = [0.20, 0.95, 1.85, 2.52, 3.02];
const emu = spawn("esp32sim-s31", [
  "--board", "mosaico", "--boot", "rom", "--rom", rom,
  "--bootloader", `${build}/bootloader/bootloader.bin`,
  "--ptable", `${build}/partition_table/partition-table.bin`,
  "--app", `${build}/aerocub.bin`, "--console", "uart0", "--no-dump",
  "--script", "sim/first-run.txt", "--web", String(port), "--web-dir", build,
  "--max-seconds", "23", "--tft-png", `${build}/first-run-screen.png`,
], { stdio: ["ignore", "pipe", "pipe"], timeout: 240_000 });
const exited = once(emu, "close");
let serial = "";
let diagnostics = "";
let socket;
let reset = false;
let captureAt = Infinity;
const splashAt = [Infinity, Infinity];
const splashStarted = [false, false];
let panelSerial = "";
let latestFrame;
const captures = [];
const splashFrames = [[], []];
const filter = panelFrameFilter();

function changedPixels(before, after, left, top, width, height) {
  let changed = 0;
  for (let y = top; y < top + height; y++) {
    for (let x = left; x < left + width; x++) {
      const byte = 2 * (y * 480 + x);
      if (before.readUInt16LE(byte) !== after.readUInt16LE(byte)) changed++;
    }
  }
  return changed;
}

function pixel(frame, x, y) {
  return frame.readUInt16LE(2 * (y * 480 + x));
}

function brightGlintPixels(frame) {
  let count = 0;
  for (let y = 142; y < 176; y++) {
    for (let x = 218; x < 258; x++) {
      const rgb = pixel(frame, x, y);
      if ((rgb >> 11) >= 27 && ((rgb >> 5) & 63) >= 57 && (rgb & 31) >= 27) count++;
    }
  }
  return count;
}

function wordmarkPixels(frame) {
  let count = 0;
  for (let y = 294; y < 324; y++) {
    for (let x = 162; x < 312; x++) {
      if (pixel(frame, x, y) === 0x124b) count++;
    }
  }
  return count;
}

function tagBounds(frame) {
  const x = [], y = [];
  // Nova's white text on the first Glasshouse walk, away from other labels.
  for (let row = 128; row < 255; row++) {
    for (let column = 166; column < 315; column++) {
      if (frame.readUInt16LE(2 * (row * 480 + column)) === 0xf7ff) {
        x.push(column);
        y.push(row);
      }
    }
  }
  assert.ok(x.length >= 25, "the walking tag contains visible text");
  const left = Math.min(...x), top = Math.min(...y);
  assert.ok(Math.max(...x) - left < 42 && Math.max(...y) - top < 16, "tag text fits on one line");
  return { left, top };
}

emu.stdout.setEncoding("utf8");
emu.stdout.on("data", chunk => { serial += chunk; });
emu.stderr.setEncoding("utf8");
emu.stderr.on("data", chunk => {
  diagnostics += chunk;
  if (socket || !diagnostics.includes("board UI:")) return;
  socket = new WebSocket(`ws://127.0.0.1:${port}/ws`);
  socket.binaryType = "arraybuffer";
  socket.addEventListener("message", ({ data }) => {
    data = filter(data);
    if (!data) return;
    if (data instanceof ArrayBuffer) {
      const view = new DataView(data);
      if (view.byteLength === 5 + 480 * 480 * 2 && view.getUint8(0) === 1) latestFrame = Buffer.from(data, 5);
      return;
    }
    const event = JSON.parse(data);
    const boot = Number(reset);
    if (event.t === "serial" && event.src === "uart0" && !splashStarted[boot]) {
      panelSerial += event.data;
      if (panelSerial.includes("aerocub: setup: splash")) {
        splashStarted[boot] = true;
        latestFrame = undefined;
      }
      panelSerial = panelSerial.slice(-80);
    }
    if (event.t !== "stat") return;
    const phase = splashFrames[boot].length;
    if (splashStarted[boot] && phase < splashPhases.length) {
      if (splashAt[boot] === Infinity) splashAt[boot] = event.time;
      if (latestFrame && event.time >= splashAt[boot] + splashPhases[phase]) {
        splashFrames[boot].push(latestFrame);
      }
    }
    if (!reset && event.time >= 10 && serial.includes("roam: exploring")) {
      socket.send(JSON.stringify({ t: "reset" }));
      reset = true;
      panelSerial = "";
    }
    if (reset && captureAt === Infinity && serial.match(/aerocub: roam: exploring/g)?.length === 2) {
      captureAt = event.time + 0.22;
    }
    if (latestFrame && event.time >= captureAt && captures.length < 2) {
      captures.push(latestFrame);
      captureAt += 0.55;
    }
  });
});

try {
  const [code] = await exited;
  assert.equal(code, 0);
  const output = serial + diagnostics;
  const count = pattern => (serial.match(pattern) ?? []).length;
  assert.equal(count(/aerocub: setup: splash/g), 2, "both boots must show the splash");
  const durations = Array.from(serial.matchAll(/setup: intro complete after (\d+) ms/g), match => Number(match[1]));
  assert.equal(durations.length, 2, "the introduction completes on both boots");
  assert.ok(durations.every(ms => ms >= 3200 && ms < 3450), `full 3.2-second intro on both boots: ${durations}`);
  for (const frames of splashFrames) {
    assert.equal(frames.length, splashPhases.length, "complete frames from opening to settled logo on both boots");
    const [opening, rise, reveal, glint, settled] = frames;
    assert.equal(pixel(opening, 320, 40), 0x051f, "Meadow sky");
    assert.equal(pixel(opening, 50, 100), 0x8d80, "Meadow foliage");
    assert.equal(pixel(opening, 70, 420), 0x1675, "Meadow pond");
    assert.ok(changedPixels(opening, rise, 42, 272, 230, 178) > 900, "bubbles rise from the pond");
    assert.ok(changedPixels(rise, settled, 170, 120, 140, 146) > 1500, "the hero bubble settles higher in the scene");
    assert.ok(changedPixels(opening, reveal, 117, 278, 246, 64) > 3500, "the glass wordmark appears during the intro");
    assert.ok(wordmarkPixels(opening) === 0 && wordmarkPixels(settled) > 25, "the Aerocub lettering settles into view");
    assert.ok(brightGlintPixels(glint) - brightGlintPixels(settled) > 30, "the glint sweeps across the bubble");
    // The blue horizon bends up into the glass, while the center still shows green grass.
    assert.ok((pixel(opening, 230, 144) & 31) - (pixel(settled, 230, 144) & 31) > 6, "the bubble bends the horizon");
    assert.ok(((pixel(settled, 240, 189) >> 5) & 63) > 44 && (pixel(settled, 240, 189) & 31) < 18,
      "green grass remains visible through the bubble's center");
  }
  assert.equal(count(/aerocub: setup: create pet/g), 1, "only the blank boot enters creation");
  assert.equal(count(/aerocub: setup: profile saved/g), 1, "the user saved the profile once");
  assert.equal(count(/aerocub: profile: Nova kind=2 metal=14 body=1/g), 2, "same hybrid pet on both boots");
  assert.equal(count(/aerocub: enclosure: Glasshouse/g), 2, "same selected home on both boots");
  assert.equal(count(/aerocub: ready: enclosure touch enabled/g), 2);
  assert.equal(diagnostics.match(/chip reset at t=/g)?.length, 1, "the simulator must actually reboot");
  assert.doesNotMatch(output, /Draw bitmap failed|Guru Meditation Error|stack overflow|CORRUPT HEAP/i);
  assert.equal(captures.length, 2, "two complete frames while the restored pet walks");
  for (const [i, frame] of captures.entries()) writeFileSync(`${build}/first-run-walk-${i}.rgb565`, frame);
  const [before, after] = captures.map(tagBounds);
  assert.ok(after.left > before.left && after.top < before.top - 12, "the tag follows the walk uphill");
  console.log("Full 3.2-second intro on both boots, touch setup, flash restore, and tracking name tag passed.");
} finally {
  socket?.close();
  writeFileSync(`${build}/first-run.log`, serial + diagnostics);
}
