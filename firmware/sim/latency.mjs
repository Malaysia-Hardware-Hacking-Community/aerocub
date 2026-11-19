import { spawn } from "node:child_process";
import { once } from "node:events";
import { createWriteStream } from "node:fs";
import { finished } from "node:stream/promises";

const [rom] = process.argv.slice(2);
if (!rom) throw new Error("Usage from firmware/: node sim/latency.mjs /path/to/esp32s31_rev0_rom.elf");

const build = "build/sim";
const port = 8772;
const sampleCount = 24;
const samples = [];
let phase = "press";
const log = createWriteStream(`${build}/latency.log`);
const emu = spawn("esp32sim-s31", [
  "--board", "mosaico", "--boot", "rom", "--rom", rom,
  "--bootloader", `${build}/bootloader/bootloader.bin`,
  "--ptable", `${build}/partition_table/partition-table.bin`,
  "--app", `${build}/aerocub.bin`, "--elf", `${build}/aerocub.elf`,
  "--web", String(port), "--web-dir", build,
  "--max-seconds", "13", "--profile-blocks", "--console", "uart0", "--no-dump",
], { stdio: ["ignore", "pipe", "pipe"], timeout: 180_000 });
const exited = once(emu, "close");
emu.stdout.pipe(log, { end: false });
emu.stderr.pipe(log, { end: false });
let socket;

try {
  await Promise.race([
    new Promise((resolve, reject) => {
      let nextTap = 2320;
      let releasedAt = 0;
      let frameSeen = false;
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
        socket.addEventListener("message", ({ data }) => {
          if (data instanceof ArrayBuffer) {
            const frame = new DataView(data);
            if (phase !== "frame" || frame.byteLength < 5 + 480 * 480 * 2 || frame.getUint8(0) !== 1
                || frame.getUint16(1, true) !== 480 || frame.getUint16(3, true) !== 480) return;
            // The open Care overlay darkens these three points on the Meadow sky.
            const open = [100, 232, 370].filter((x) => {
              const rgb565 = frame.getUint16(5 + (154 * 480 + x) * 2, true);
              return (rgb565 >> 11) < 12 && ((rgb565 >> 5) & 63) < 41 && (rgb565 & 31) >= 10;
            }).length >= 2;
            frameSeen ||= open === expectedOpen;
            return;
          }
          const event = JSON.parse(data);
          if (event.t !== "stat") return;
          const now = Math.round(event.time * 1000);
          if (now < nextTap) return;
          if (phase === "press" || phase === "release") {
            const down = phase === "press";
            socket.send(JSON.stringify({ t: "touch", x: 91, y: 59, down: Number(down) }));
            phase = down ? "release" : "frame";
            if (down) nextTap = now + 145;
            else releasedAt = now;
          } else if (frameSeen) {
            samples.push(now - releasedAt);
            expectedOpen = !expectedOpen;
            frameSeen = false;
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
  if (p95 > 60) throw new Error("Touch-to-display latency budget exceeded");
} finally {
  socket?.close();
  if (emu.exitCode === null && emu.signalCode === null) emu.kill();
  await exited.catch(() => {});
  log.end();
  await finished(log);
}
