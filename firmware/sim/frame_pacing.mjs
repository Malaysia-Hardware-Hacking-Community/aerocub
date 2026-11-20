import assert from "node:assert/strict";
import { execFileSync, spawn } from "node:child_process";
import { once } from "node:events";
import { writeFileSync } from "node:fs";
import { panelFrameFilter } from "./panel-frames.mjs";

const [rom, build = "build/sim"] = process.argv.slice(2);
if (!rom) throw new Error("Usage from firmware/: node sim/frame_pacing.mjs ROM [build directory]");

const port = 8776;
const profile = execFileSync("python3", ["sim/saved_profile.py", build, "Meadow"], { encoding: "utf8" }).trim();
const script = `${build}/frame-input.txt`;
writeFileSync(script, `0 waituart0 6 aerocub: ready:
0.25 touch 346 366 1
0.42 touch 346 366 0
3.10 touch 91 59 1
3.22 touch 91 59 0
3.40 touch 240 121 1
3.52 touch 240 121 0
`);

const windows = [
  { name: "Splash", marker: "setup: splash", start: 0.50, end: 2.75, minimumFps: 16 },
  { name: "Walking", marker: "roam: guided", start: 0.12, end: 1.80, minimumFps: 24 },
  { name: "Ball outbound", marker: "ready: enclosure", start: 3.58, end: 4.02, minimumFps: 24 },
  { name: "Ball chase", marker: "roam: play", start: 0.05, end: 0.73, minimumFps: 24 },
].map(window => ({ ...window, at: null, frames: [] }));
const filter = panelFrameFilter();
let socket, lastFrame, receivedAt;
let diagnostics = "", serial = "", serialTail = "";
const emu = spawn("esp32sim-s31", [
  "--board", "mosaico", "--boot", "rom", "--rom", rom,
  "--bootloader", `${build}/bootloader/bootloader.bin`,
  "--ptable", `${build}/partition_table/partition-table.bin`,
  "--app", `${build}/aerocub.bin`, "--flash-at", profile,
  "--script", script, "--web", String(port), "--web-dir", build,
  "--max-seconds", "13", "--console", "uart0", "--no-dump",
], { stdio: ["ignore", "pipe", "pipe"], timeout: 180_000 });

emu.stdout.setEncoding("utf8").on("data", chunk => { serial += chunk; });
emu.stderr.setEncoding("utf8").on("data", chunk => {
  diagnostics += chunk;
  if (socket || !diagnostics.includes("board UI:")) return;
  socket = new WebSocket(`ws://127.0.0.1:${port}/ws`);
  socket.binaryType = "arraybuffer";
  socket.onmessage = ({ data }) => {
    const packet = filter(data);
    if (!packet) return;
    if (packet instanceof ArrayBuffer) {
      const next = Buffer.from(packet);
      if (next.length === 5 + 480 * 480 * 2 && next[0] === 1 && !lastFrame?.equals(next)) {
        lastFrame = next;
        receivedAt = performance.now();
      }
      return;
    }
    const event = JSON.parse(packet);
    if (event.t === "serial" && event.src === "uart0") {
      serialTail += event.data;
      for (const window of windows) {
        if (window.at === null && serialTail.includes(window.marker)) window.at = -1;
      }
      serialTail = serialTail.slice(-100);
    }
    if (event.t !== "stat") return;
    for (const window of windows) {
      if (window.at === -1) window.at = event.time;
      if (window.at === null || receivedAt === undefined) continue;
      const age = event.time - window.at;
      if (age >= window.start && age < window.end) {
        window.frames.push({ virtual: Math.round(event.time * 1000), wall: receivedAt });
      }
    }
    receivedAt = undefined;
  };
});

try {
  const [code] = await once(emu, "close");
  assert.equal(code, 0);
  assert.match(serial, /play: ball ready/, "the rally completes");
  for (const { name, frames, minimumFps } of windows) {
    assert.ok(frames.length >= 3, `${name} has changing, completed frames`);
    const measure = clock => {
      const gaps = frames.slice(1).map((frame, i) => frame[clock] - frames[i][clock]).sort((a, b) => a - b);
      const fps = 1000 * gaps.length / (frames.at(-1)[clock] - frames[0][clock]);
      return { fps, gap: Math.round(gaps[Math.ceil(gaps.length * 0.95) - 1]) };
    };
    const virtual = measure("virtual"), wall = measure("wall");
    const describe = ({ fps, gap }) => `${fps.toFixed(1)} fps, p95 gap ${gap} ms`;
    console.log(`${name} (${frames.length} complete frames): emulator ${describe(virtual)}; wall ${describe(wall)}`);
    assert.ok(virtual.fps >= minimumFps && virtual.gap <= 100, `${name} frame delivery budget exceeded`);
  }
} finally {
  socket?.close();
  writeFileSync(`${build}/frame-pacing.log`, serial + diagnostics);
}
