"""Relay push-to-talk audio from the pet to PocketSphinx or its saved Agora agent."""

import argparse
import json
import re
import threading
import time
import unicodedata
from contextlib import nullcontext


def recognize_intent(words):
    words = " ".join(re.findall(r"[a-z]+", words.lower()))
    tokens = set(words.split())
    for intent, terms in (
        ("L", {"where", "enclosure", "habitat"}),
        ("H", {"hungry", "hunger", "food", "snack"}),
        ("E", {"tired", "sleepy", "energy", "rest"}),
        ("B", {"clean", "dirty", "bath", "wash"}),
        ("P", {"play", "ball", "game"}),
        ("N", {"need", "want", "needs"}),
        ("M", {"feeling", "feel", "mood", "doing", "happy"}),
        ("G", {"hi", "hello", "hey"}),
    ):
        if tokens & terms:
            return intent
    if "how are you" in words:
        return "M"
    return "U"


def parse_state(text):
    """Turn the board's care snapshot into prompt values; it is untrusted text that reaches the LLM."""
    state = {}
    for item in (text or "").split(";"):
        key, _, value = item.partition("=")
        if key in ("hunger", "clean", "happy", "energy") and value.isdigit():
            state[key] = str(min(int(value), 100))
        elif key in ("home", "name"):
            state[key] = re.sub(r"[^A-Za-z0-9 '-]", "", value)[:16]
    return state


def describe(state):
    """Coarse words for the agent prompt, so routine decay doesn't restart the session every minute."""
    if not all(key in state for key in ("hunger", "clean", "happy", "energy")):
        return None
    happy = int(state["happy"])
    # Thresholds match the firmware's local replies in answer_voice().
    return {
        "hunger": "hungry" if int(state["hunger"]) >= 60 else "full",
        "clean": "dirty" if int(state["clean"]) <= 45 else "clean",
        "energy": "tired" if int(state["energy"]) <= 24 else "full of energy",
        "happy": "happy" if happy >= 75 else "okay" if happy >= 40 else "sad",
        "home": state.get("home") or "its enclosure",
        "name": state.get("name") or "Aerocub",
    }


def board_text(text, limit=90):
    """Printable ASCII for the board font, without the protocol's line markers."""
    text = text.translate(str.maketrans("\u2018\u2019\u201c\u201d\u2013\u2014\u2026", "''\"\"--."))
    text = unicodedata.normalize("NFKD", text).encode("ascii", "ignore").decode()
    text = " ".join(text.replace("@", "").split())
    return text if len(text) <= limit else text[:limit - 3].rstrip() + "..."


def offline_recognizer():
    from pocketsphinx import Decoder

    decoder = Decoder(samprate=16000, loglevel="ERROR")

    def recognize(pcm):
        decoder.start_utt()
        decoder.process_raw(pcm, False, False)
        decoder.end_utt()
        result = decoder.hyp()
        return result.hypstr if result else ""

    return recognize


class Relay:
    def __init__(self, send, recognize, cloud=None):
        self.send = send
        self.recognize = recognize
        self.cloud = cloud
        self.sent = 0
        self.turn = None
        self.pcm = bytearray()
        self.line = ""

    def receive(self, data):
        lines = (self.line + data).split("\n")
        self.line = lines.pop()
        if len(self.line) > 2048:
            self.line = ""
        for line in lines:
            self.record(line.rstrip("\r"))

    def record(self, line):
        begin = re.fullmatch(r"@B([0-9a-f]{8})(?: ([ -~]{1,120}))?", line)
        if begin or line == "@X":
            self.turn = begin[1] if begin else None
            if begin and self.cloud:
                self.cloud.state = parse_state(begin[2])
        elif line.startswith("@S ") and self.cloud and self.turn is None:
            self.cloud.state = parse_state(line[3:123])
            self.pcm.clear()
            self.sent = 0
        elif self.turn is not None and line.startswith("@A") and len(line) == 1282 and len(self.pcm) < 200 * 640:
            try:
                pcm = bytes.fromhex(line[2:])
            except ValueError:
                return
            if len(pcm) == 640:
                self.pcm.extend(pcm)
                # Start playing long holds before release; short questions fit in the reply window.
                if self.cloud and len(self.pcm) >= 60 * 640 and len(self.pcm) - self.sent >= 10 * 640:
                    self.cloud.play(self.pcm[self.sent:], first=self.sent == 0)
                    self.sent = len(self.pcm)
        elif self.turn is not None and line == "@E":
            packets = len(self.pcm) // 640
            if packets < 12:
                words = None if self.cloud else ""
            elif self.cloud:
                if self.sent < len(self.pcm):
                    self.cloud.play(self.pcm[self.sent:], first=self.sent == 0)
                words = self.cloud.final_transcript()
            else:
                words = self.recognize(bytes(self.pcm))
            if words is not None:
                intent = recognize_intent(words)
                self.send(f"@R{self.turn}{intent}\n")
                print(f"Heard: {words!r}", flush=True)
                print(f"Voice intent {intent} ({packets} audio packets)", flush=True)
                # The local topic reply is already on screen; the agent's own words replace it if they arrive.
                reply = self.cloud.agent_reply() if self.cloud else None
                if reply and board_text(reply):
                    self.send(f"@T{self.turn}{board_text(reply)}\n")
                    print(f"Agent reply: {board_text(reply)}", flush=True)
                if self.cloud:
                    self.cloud.finish_speaking()
            else:
                print("No final transcript before timeout.", flush=True)
            self.turn = None
            self.pcm.clear()


def serve(send, receive, cloud=None):
    lock = threading.Lock()

    def locked_send(data):
        with lock:
            send(data)

    # Heartbeats run on their own thread so the board keeps its 4 s relay lease while a session starts.
    stopped = threading.Event()

    def heartbeat():
        while True:
            locked_send("@V\n")
            if stopped.wait(1):
                return

    relay = Relay(locked_send, None if cloud else offline_recognizer(), cloud)
    threading.Thread(target=heartbeat, daemon=True).start()
    try:
        if cloud:
            cloud.prepare()
        print("Voice relay ready. Hold the AI button while speaking.", flush=True)
        while True:
            relay.receive(receive())
            if cloud and relay.turn is None and (cloud.used or time.monotonic() >= cloud.renew_at or
                                                 describe(cloud.state) != cloud.asked):
                cloud.prepare()
    finally:
        stopped.set()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    transport = parser.add_mutually_exclusive_group(required=True)
    transport.add_argument("--serial", metavar="PORT", help="USB console device of the board")
    transport.add_argument("--tcp", metavar="HOST", help="board IP on Wi-Fi (relay port 3333)")
    transport.add_argument("--emulator", metavar="PORT", type=int, help="localhost esp32sim web port")
    parser.add_argument("--agora", nargs="?", const="preview", choices=("preview", "classic"),
                        help="use the saved agent in the selected Agora Studio (default: preview)")
    args = parser.parse_args()
    if args.agora:
        from agora_voice import open_agora

        backend = open_agora(args.agora)
    else:
        backend = nullcontext()
    with backend as cloud:
        run_transport(args, cloud)


def run_transport(args, cloud):
    if cloud:
        cloud.speaker_host = args.tcp
    if args.tcp:
        import socket

        with socket.create_connection((args.tcp, 3333), timeout=5) as sock:
            sock.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
            sock.settimeout(0.1)

            def receive():
                try:
                    data = sock.recv(4096)
                except TimeoutError:
                    return ""
                if not data:
                    raise ConnectionError("board closed the relay connection")
                return data.decode("ascii", "replace")

            serve(lambda data: sock.sendall(data.encode("ascii")), receive, cloud)
    elif args.serial:
        from serial import Serial

        with Serial(baudrate=115200, timeout=0.1, write_timeout=1) as port:
            port.dtr = port.rts = False
            port.port = args.serial
            port.open()
            serve(lambda data: port.write(data.encode("ascii")),
                  lambda: port.read(min(port.in_waiting or 1, 4096)).decode("ascii", "replace"), cloud)
    else:
        from websockets.exceptions import ConnectionClosed
        from websockets.sync.client import connect

        with connect(f"ws://127.0.0.1:{args.emulator}/ws", compression=None, proxy=None) as websocket:
            def send(data):
                websocket.send(json.dumps({"t": "key", "src": "uart0", "data": data}))

            def receive():
                try:
                    message = websocket.recv(timeout=0.1)
                except TimeoutError:
                    return ""
                if isinstance(message, str):
                    event = json.loads(message)
                    if event.get("t") == "serial" and event.get("src") == "uart0":
                        return event["data"]
                return ""

            try:
                serve(send, receive, cloud)
            except ConnectionClosed:
                pass


if __name__ == "__main__":
    try:
        main()
    except KeyboardInterrupt:
        pass
