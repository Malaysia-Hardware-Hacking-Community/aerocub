import { execFileSync, spawn } from "node:child_process";
import { once } from "node:events";
import { createWriteStream, existsSync } from "node:fs";
import { finished } from "node:stream/promises";
import { panelFrameFilter } from "./panel-frames.mjs";

const [rom, build = "build/sim"] = process.argv.slice(2);
if (!rom) throw new Error("Usage from firmware/: node sim/latency.mjs ROM [build directory]");

const port = 8772;
const sampleCount = 24;
const samples = [];
const wallSamples = [];
const filter = panelFrameFilter();
let phase = "press";
const log = createWriteStream(`${build}/latency.log`);
const profile = execFileSync("python3", ["sim/saved_profile.py", build, "Meadow"], { encoding: "utf8" }).trim();
const elf = `${build}/aerocub.elf`;
const emu = spawn("esp32sim-s31", [
  "--board", "mosaico", "--boot", "rom", "--rom", rom,
  "--bootloader", `${build}/bootloader/bootloader.bin`,
  "--ptable", `${build}/partition_table/partition-table.bin`,
  "--app", `${build}/aerocub.bin`,
  ...(build === "build/sim" || existsSync(elf) ? ["--elf", elf] : []),
  "--flash-at", profile,
  "--web", String(port), "--web-dir", build,
  "--max-seconds", "13", "--profile-blocks", "--console", "uart0", "--no-dump",
], { stdio: ["ignore", "pipe", "pipe"], timeout: 180_000 });
const exited = once(emu, "close");
emu.stdout.pipe(log, { end: false });
emu.stderr.pipe(log, { end: false });
let ready = false;
let serialTail = "";
emu.stdout.on("data", chunk => {
  if (ready) return;
  const serial = serialTail + chunk.toString();
  ready = serial.includes("aerocub: ready: enclosure touch enabled");
  serialTail = serial.slice(-80);
});
let socket;

try {
  await Promise.race([
    new Promise((resolve, reject) => {
      let nextTap;
      let releasedAt = 0;
      let releasedWall = 0;
      let frameSeen;
      let expectedOpen = true;
      emu.stderr.setEncoding("utf8");
      let startup = "";
      const connect = (chunk) => {
        startup += chunk;
        if (!startup.includes("board UI:")) return;
        emu.stderr.off("data", connect);
        socket = new WebSocket(`ws://127.0.0.1:${port}/ws`);
        socket.binaryType = "arraybuffer";
        socket.addEventListener("error", () => reject(new Error("Emulator WebSocket failed")));
        socket.addEventListener("close", () => {
          reject(new Error(`Emulator WebSocket closed after ${samples.length} touch samples`));
        });
        socket.addEventListener("message", ({ data: packet }) => {
          const data = filter(packet);
          if (!data) return;
          if (data instanceof ArrayBuffer) {
            const frame = new DataView(data);
            if (phase !== "frame" || frame.byteLength < 5 + 480 * 480 * 2 || frame.getUint8(0) !== 1
                || frame.getUint16(1, true) !== 480 || frame.getUint16(3, true) !== 480) return;
            // The open Care overlay darkens these three points on the Meadow sky.
            const open = [100, 232, 370].filter((x) => {
              const rgb565 = frame.getUint16(5 + (154 * 480 + x) * 2, true);
              return (rgb565 >> 11) < 12 && ((rgb565 >> 5) & 63) < 41 && (rgb565 & 31) >= 10;
            }).length >= 2;
            if (open === expectedOpen && frameSeen === undefined) frameSeen = performance.now();
            return;
          }
          const event = JSON.parse(data);
          if (event.t !== "stat" || !ready) return;
          const now = Math.round(event.time * 1000);
          nextTap ??= now + 200;
          if (now < nextTap) return;
          if (phase === "press" || phase === "release") {
            const down = phase === "press";
            socket.send(JSON.stringify({ t: "touch", x: 91, y: 59, down: Number(down) }));
            phase = down ? "release" : "frame";
            if (down) nextTap = now + 145;
            else {
              releasedAt = now;
              releasedWall = performance.now();
            }
          } else if (frameSeen !== undefined) {
            samples.push(now - releasedAt);
            wallSamples.push(Math.round(frameSeen - releasedWall));
            expectedOpen = !expectedOpen;
            frameSeen = undefined;
            nextTap = now + 96;
            phase = "press";
            if (samples.length === sampleCount) resolve();
          }
        });
      };
      emu.stderr.on("data", connect);
    }),
    exited.then(([code]) => {
      throw new Error(`Emulator stopped after ${samples.length} touch samples, phase ${phase} (exit ${code})`);
    }),
  ]);
  socket.close();
  const [code, signal] = await exited;
  if (code !== 0) throw new Error(`Emulator exited with ${signal ?? code}`);

  samples.sort((a, b) => a - b);
  const p95 = samples[Math.ceil(sampleCount * 0.95) - 1];
  console.log(`Care touch release to changed frame (emulated ms) ${samples.join(", ")}`);
  console.log(`Care p95 ${p95} ms (budget 60 ms)`);
  wallSamples.sort((a, b) => a - b);
  console.log(`Care local WebSocket p95 ${wallSamples[Math.ceil(sampleCount * 0.95) - 1]} ms (wall clock)`);
  if (p95 > 60) throw new Error("Touch-to-display latency budget exceeded");
} finally {
  socket?.close();
  if (emu.exitCode === null && emu.signalCode === null) emu.kill();
  await exited.catch(() => {});
  log.end();
  await finished(log);
}
