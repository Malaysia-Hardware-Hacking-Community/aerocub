"""Bounded Agora voice turns using the RTC and Signaling Web SDKs on the relay host."""

import base64
import os
from contextlib import ExitStack, contextmanager
from pathlib import Path
import time
import uuid

import httpx
from agora_agent import Agent, Agora, Area, generate_client_token
from agora_agent.agentkit.token import generate_convo_ai_token
from dotenv import dotenv_values
from playwright.sync_api import sync_playwright

from voice import describe


ROOT = Path(__file__).resolve().parent
USER = 101
AGENT = 102


class AgoraVoice:
    def __init__(self, browser, app_id, certificate, agent_id, studio):
        self.browser = browser
        self.app_id = app_id
        self.certificate = certificate
        self.agent_id = agent_id
        self.studio = studio
        self.turn = ExitStack()
        self.page = None
        self.state = {}
        self.asked = None  # pet words requested for the current session
        self.prepared = None  # pet words the agent actually received
        self.speaker_host = None  # board IP; its port 3334 plays the agent reply

    def session_request(self, path, token, body=None):
        url = f"https://preview.ai.agora.io/conversational-ai/v1/projects/{self.app_id}/sessions{path}"
        response = httpx.post(url, headers={"Authorization": "agora token=" + token},
                              json=body, timeout=10)
        if not response.is_success:
            raise RuntimeError(f"Agora session request returned HTTP {response.status_code}: {response.text[:300]}")
        return response.json()

    def prepare(self):
        # Each question gets a new channel so a late transcript can never answer another push.
        self.turn.close()
        channel = "aerocub-" + uuid.uuid4().hex[:16]
        page = self.browser.new_page()
        self.turn.callback(page.close)
        if os.environ.get("AEROCUB_RTM_LOG"):
            page.on("console", lambda message: print(message.text[:300], flush=True))
        page.route("http://localhost/aerocub", lambda route: route.fulfill(
            content_type="text/html", body="<!doctype html><title>Aerocub voice</title>"))
        page.goto("http://localhost/aerocub")
        for script in ("node_modules/agora-rtc-sdk-ng/AgoraRTC_N-production.js",
                       "node_modules/agora-rtm-sdk/agora-rtm.js", "agora-audio.js"):
            page.add_script_tag(path=ROOT / script)
        token = generate_client_token(self.app_id, self.certificate, channel, USER, token_expire=300)
        page.evaluate("args => joinVoice(args)", {
            "appId": self.app_id, "token": token, "channel": channel, "uid": USER, "agentUid": AGENT,
        })
        self.asked = describe(self.state)
        self.prepared = None
        # Before the board's first snapshot, send neutral values: agents may mark the variables required.
        self.start_session(channel, self.asked or describe({"hunger": "0", "clean": "100", "happy": "100", "energy": "100"}))
        page.wait_for_function("uid => petVoice.rtc.remoteUsers.some(u => u.uid === uid)",
                               arg=AGENT, timeout=15000)
        self.page = page
        self.used = False
        self.renew_at = time.monotonic() + 140
        print("Agora voice ready (live RTC + Signaling).", flush=True)

    def start_session(self, channel, words):
        if self.studio == "classic":
            client = Agora(area=Area.AP, app_id=self.app_id, app_certificate=self.certificate)
            agent = Agent(client=client).with_advanced_features({"enable_rtm": True})
            session = agent.create_session(channel=channel, name=channel, agent_uid=str(AGENT),
                                           remote_uids=[str(USER)], pipeline_id=self.agent_id,
                                           idle_timeout=20, expires_in=300)
            session.start()
            self.turn.callback(session.stop)
            return
        agent_token = generate_convo_ai_token(self.app_id, self.certificate, channel, AGENT, token_expire=300)
        body = {
            "agent_id": self.agent_id,
            "transport": {"type": "rtc", "channel": channel, "token": agent_token,
                          "uid": str(AGENT), "subscribe_uids": [str(USER)]},
            "lifecycle": {"idle_timeout_ms": 20000, "max_duration_ms": 180000},
            "data_policy": {"retention": "none"},
        }
        started = None
        if words:
            # Fills {{hunger}} etc. in the saved agent's instructions; agents without those variables reject it.
            try:
                started = self.session_request("", agent_token, {**body, "values": words})
                self.prepared = words
            except RuntimeError as error:
                print(f"Agent has no pet variables, AI replies off: {error}", flush=True)
        if started is None:
            started = self.session_request("", agent_token, body)
        self.turn.callback(self.session_request, "/" + started["agent_session_id"] + "/stop", agent_token)

    def play(self, pcm, *, first):
        if first and self.used:
            self.prepare()
        self.used = True
        self.page.evaluate("clip => playBoardAudio(clip)", base64.b64encode(pcm).decode("ascii"))

    def agent_reply(self):
        """The agent's final words for this push, only if its prompt held the pet's current state."""
        from playwright.sync_api import TimeoutError as BrowserTimeout

        if not self.prepared or describe(self.state) != self.prepared:
            return None
        try:
            result = self.page.wait_for_function("() => petVoice.agentText", timeout=6000)
        except BrowserTimeout:
            return None
        return result.json_value()

    def finish_speaking(self):
        """Stream the agent's voice to the board until it stops talking; the next push replaces it."""
        import socket

        speaker = None
        if self.speaker_host:
            try:
                speaker = socket.create_connection((self.speaker_host, 3334), timeout=3)
            except OSError as error:
                print(f"Board speaker unreachable: {error}", flush=True)
        try:
            # The reply may start a few seconds after the transcript; then wait for 1.2 s of quiet.
            started = time.monotonic()
            while time.monotonic() < started + 20:
                pcm = base64.b64decode(self.page.evaluate("takeSpeaker()"))
                if speaker and pcm:
                    speaker.sendall(pcm)
                quiet = self.page.evaluate(
                    "petVoice.lastLoud ? performance.now() - petVoice.lastLoud > 1200 : null")
                if quiet or (quiet is None and time.monotonic() > started + 8):
                    break
                time.sleep(0.04)
        except OSError as error:
            print(f"Board speaker stream stopped: {error}", flush=True)
        finally:
            if speaker:
                speaker.close()

    def final_transcript(self):
        from playwright.sync_api import TimeoutError as BrowserTimeout

        try:
            result = self.page.wait_for_function("() => petVoice.finalText", timeout=4300)
        except BrowserTimeout:
            return None
        return result.json_value()


@contextmanager
def open_agora(studio="preview"):
    config = dotenv_values(ROOT / ".env")
    if not all(config.get(key) for key in ("AGORA_APP_ID", "AGORA_APP_CERTIFICATE")):
        raise ValueError("Bind the project with agora project env write server/.env --project Aerocub")
    key = "AGORA_CLASSIC_PIPELINE_ID" if studio == "classic" else "AGORA_AGENT_ID"
    if not config.get(key):
        raise ValueError(f"Set {key} to the saved {studio} pet agent in server/.env")
    with sync_playwright() as playwright:
        browser = playwright.chromium.launch(args=["--autoplay-policy=no-user-gesture-required"])
        try:
            voice = AgoraVoice(browser, config["AGORA_APP_ID"], config["AGORA_APP_CERTIFICATE"], config[key], studio)
            with voice.turn:
                yield voice
        finally:
            browser.close()
