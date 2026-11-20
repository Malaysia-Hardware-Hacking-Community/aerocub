import shutil
import signal
import subprocess
import sys
from pathlib import Path
from tempfile import TemporaryDirectory


def serve(command):
    if "--web-dir" in command:
        index = max(i for i, arg in enumerate(command) if arg == "--web-dir") + 1
        if index == len(command):
            raise SystemExit("--web-dir requires the esp32sim web directory")
        original = Path(command[index])
    else:
        binary = shutil.which(command[0])
        if not binary:
            raise SystemExit("Add esp32sim-s31 to PATH")
        original = next(
            (parent / "web" for parent in list(Path(binary).resolve().parents)[:4]
             if (parent / "web/run.html").is_file()),
            None,
        )
        if not original:
            raise SystemExit("Pass --web-dir with the esp32sim web directory")
        command.extend(("--web-dir", str(original)))
        index = len(command) - 1

    # shortcut: overlay the pinned runner until it supports Aerocub's controls and complete frames.
    with TemporaryDirectory(prefix="aerocub-web-") as working:
        web = Path(working) / "web"
        shutil.copytree(original, web)
        shutil.copyfile(Path(__file__).with_name("web-controls.js"), web / "aerocub.mjs")
        shutil.copyfile(Path(__file__).with_name("panel-frames.mjs"), web / "panel-frames.mjs")
        page = web / "run.html"
        html = page.read_text(encoding="utf-8")
        handler = "function handleMessage(data) {"
        startup = "drawRing(); connect();"
        if handler not in html or startup not in html or "</body>" not in html:
            raise SystemExit("Could not load the esp32sim runner page")
        html = html.replace(startup, "drawRing();", 1)
        html = html.replace(handler, handler + "\n    if (window.aerocubFrameFilter) {\n"
                            "      data = window.aerocubFrameFilter(data);\n"
                            "      if (data === null) return;\n    }", 1)
        page.write_text(html.replace("</body>", '<script type="module" src="aerocub.mjs"></script>\n</body>', 1),
                        encoding="utf-8")
        command[index] = str(web)
        with subprocess.Popen(command) as emulator:
            signal.signal(signal.SIGTERM, lambda *_: emulator.terminate())
            status = emulator.wait()
            return status if status >= 0 else 128 - status


if __name__ == "__main__":
    try:
        raise SystemExit(serve(sys.argv[1:]))
    except OSError as error:
        raise SystemExit(str(error)) from error
    except KeyboardInterrupt:
        raise SystemExit(130)
