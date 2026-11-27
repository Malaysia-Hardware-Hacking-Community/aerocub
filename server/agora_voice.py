"""Bounded Agora voice turns using the RTC and Signaling Web SDKs on the relay host."""

import base64
from contextlib import ExitStack, contextmanager
from pathlib import Path
import uuid

from agora_agent import Agent, Agora, Area, DeepgramSTT, OpenAI, OpenAITTS, generate_client_token
from dotenv import dotenv_values
from playwright.sync_api import sync_playwright


ROOT = Path(__file__).resolve().parent
USER = 101
AGENT = 102


class AgoraVoice:
    def __init__(self, browser, app_id, certificate):
        self.browser = browser
        self.app_id = app_id
        self.certificate = certificate
        client = Agora(area=Area.AP, app_id=app_id, app_certificate=certificate)
        self.agent = (Agent(client=client)
                      .with_stt(DeepgramSTT(model="nova-3", language="en-US"))
                      .with_llm(OpenAI(model="gpt-4o-mini"))
                      .with_tts(OpenAITTS(model="tts-1", voice="alloy"))
                      .with_advanced_features({"enable_rtm": True}))
        self.turn = ExitStack()
        self.page = None

    def prepare(self):
        # Each question gets a new channel so a late transcript can never answer another push.
        self.turn.close()
        channel = "aerocub-" + uuid.uuid4().hex[:16]
        page = self.browser.new_page()
        self.turn.callback(page.close)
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
        session = self.agent.create_session(channel=channel, agent_uid=str(AGENT),
                                            remote_uids=[str(USER)], name=channel,
                                            idle_timeout=20, expires_in=300)
        session.start()
        self.turn.callback(session.stop)
        page.wait_for_function("uid => petVoice.rtc.remoteUsers.some(u => u.uid === uid)",
                               arg=AGENT, timeout=15000)
        self.page = page
        print("Agora voice ready (live RTC + Signaling).", flush=True)

    def __call__(self, pcm):
        from playwright.sync_api import TimeoutError as BrowserTimeout

        self.page.evaluate("clip => playBoardAudio(clip)", base64.b64encode(pcm).decode("ascii"))
        try:
            result = self.page.wait_for_function("() => petVoice.finalText", timeout=4300)
        except BrowserTimeout:
            return None
        return result.json_value()


@contextmanager
def open_agora():
    config = dotenv_values(ROOT / ".env")
    if not all(config.get(key) for key in ("AGORA_APP_ID", "AGORA_APP_CERTIFICATE")):
        raise ValueError("Bind the project with agora project env write server/.env --project Aerocub")
    with sync_playwright() as playwright:
        browser = playwright.chromium.launch(args=["--autoplay-policy=no-user-gesture-required"])
        try:
            voice = AgoraVoice(browser, config["AGORA_APP_ID"], config["AGORA_APP_CERTIFICATE"])
            with voice.turn:
                yield voice
        finally:
            browser.close()
