"""Offline push-to-talk relay for the USB console or an esp32sim localhost runner."""

import argparse
import json
import re
import time

from pocketsphinx import Decoder


def recognize_intent(words):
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


class Relay:
    def __init__(self, send):
        self.send = send
        self.decoder = Decoder(samprate=16000, loglevel="ERROR")
        self.turn = None
        self.packets = 0
        self.line = ""

    def receive(self, data):
        lines = (self.line + data).split("\n")
        self.line = lines.pop()
        if len(self.line) > 2048:
            self.line = ""
        for line in lines:
            self.record(line.rstrip("\r"))

    def record(self, line):
        begin = re.fullmatch(r"@B([0-9a-f]{8})", line)
        if begin or line == "@X":
            if self.turn is not None:
                self.decoder.end_utt()
            self.turn = begin[1] if begin else None
            self.packets = 0
            if self.turn is not None:
                self.decoder.start_utt()
        elif self.turn is not None and line.startswith("@A") and len(line) == 1282 and self.packets < 200:
            try:
                pcm = bytes.fromhex(line[2:])
            except ValueError:
                return
            if len(pcm) == 640:
                self.decoder.process_raw(pcm, False, False)
                self.packets += 1
        elif self.turn is not None and line == "@E":
            self.decoder.end_utt()
            result = self.decoder.hyp()
            intent = recognize_intent(result.hypstr) if result and self.packets >= 12 else "U"
            self.send(f"@R{self.turn}{intent}\n")
            self.turn = None
            print(f"Voice intent {intent} ({self.packets} audio packets)", flush=True)


def serve(send, receive):
    relay = Relay(send)
    heartbeat = 0
    print("Voice relay ready. Hold the AI button while speaking.", flush=True)
    while True:
        now = time.monotonic()
        if now >= heartbeat:
            send("@V\n")
            heartbeat = now + 1
        relay.receive(receive())


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    transport = parser.add_mutually_exclusive_group(required=True)
    transport.add_argument("--serial", metavar="PORT", help="USB console device of the board")
    transport.add_argument("--emulator", metavar="PORT", type=int, help="localhost esp32sim web port")
    args = parser.parse_args()
    if args.serial:
        from serial import Serial

        with Serial(baudrate=115200, timeout=0.1, write_timeout=1) as port:
            port.dtr = port.rts = False
            port.port = args.serial
            port.open()
            serve(lambda data: port.write(data.encode("ascii")),
                  lambda: port.read(min(port.in_waiting or 1, 4096)).decode("ascii", "replace"))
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
                serve(send, receive)
            except ConnectionClosed:
                pass


if __name__ == "__main__":
    try:
        main()
    except KeyboardInterrupt:
        pass
