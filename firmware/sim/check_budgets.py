"""Check both build outputs and the performance and smoke runs in build/sim."""

import json
import re
import subprocess
import sys
from pathlib import Path


if __name__ == "__main__":
    failures = []

    def check(description, value, limit, *, minimum=False):
        print(f"{description}: {value:,} (budget {'>=' if minimum else '<='} {limit:,})")
        within_budget = value >= limit if minimum else value <= limit
        if not within_budget:
            failures.append(description)

    def read_metrics(log, pattern):
        match = re.search(pattern, log)
        if not match:
            raise SystemExit(f"Missing measurement in simulator log: {pattern}")
        return [int(value) for value in match.groups()]

    for build in (Path("build"), Path("build/sim")):
        config = (build / "config/sdkconfig.h").read_text().splitlines()
        for flag in (
            "CONFIG_COMPILER_OPTIMIZATION_PERF 1",
            "CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ 320",
            "CONFIG_FREERTOS_CHECK_STACKOVERFLOW_CANARY 1",
            "CONFIG_ESP_SYSTEM_HW_STACK_GUARD 1",
        ):
            if f"#define {flag}" not in config:
                failures.append(f"{build}: expected {flag}")
        layout = json.loads(subprocess.check_output([
            sys.executable, "-m", "esp_idf_size", "--format", "json2", str(build / "aerocub.map"),
        ]))["layout"]
        diram = next(region["used"] for region in layout if region["name"] == "DIRAM")
        check(f"{build} app flash (bytes)", (build / "aerocub.bin").stat().st_size, 1200 * 1024)
        check(f"{build} static DIRAM (bytes)", diram, 248 * 1024)

    smoke = Path("build/sim/smoke.log").read_text()
    profile = Path("build/sim/latency.log").read_text()
    if not re.search(r"^\[emu\] stop: .*; emulated 13\.000s ", profile, re.MULTILINE):
        raise SystemExit("CPU profile did not complete 13 emulated seconds")
    (instructions,) = read_metrics(profile, r"\[profile-blocks\] top \d+ functions of (\d+) instructions")
    check("Profiled instructions in 13 emulated seconds", instructions, 1_050_000_000)

    scenarios = [("Smoke", smoke)]
    if sys.argv[1:] == ["--voice"]:
        scenarios.append(("Voice", Path("build/sim/voice.log").read_text()))
    elif sys.argv[1:]:
        raise SystemExit("Usage: python sim/check_budgets.py [--voice]")
    for name, log in scenarios:
        (main_stack,) = read_metrics(log, r"aerocub: budget: main_stack=(\d+)")
        (audio_stack,) = read_metrics(log, r"aerocub_io: budget: audio_stack=(\d+)")
        lvgl_stack, internal, psram, dma = read_metrics(
            log, r"aerocub: budget: lvgl_stack=(\d+) internal=(\d+) psram=(\d+) dma_block=(\d+)"
        )
        check(f"{name} main task stack headroom (bytes)", main_stack, 1792, minimum=True)
        check(f"{name} audio task stack headroom (bytes)", audio_stack, 2304, minimum=True)
        check(f"{name} LVGL task stack headroom (bytes)", lvgl_stack, 2560, minimum=True)
        check(f"{name} minimum free internal heap (bytes)", internal, 168 * 1024, minimum=True)
        check(f"{name} minimum free PSRAM heap (bytes)", psram, 14 * 1024 * 1024, minimum=True)
        check(f"{name} largest free DMA block at checkpoint (bytes)", dma, 128 * 1024, minimum=True)

    if failures:
        raise SystemExit("Budgets exceeded: " + ", ".join(failures))
