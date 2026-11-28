// The audio source is the board's PCM stream. This page never requests a laptop microphone.
async function joinVoice({appId, token, channel, uid, agentUid}) {
  AgoraRTC.setLogLevel(4);
  const rtc = AgoraRTC.createClient({mode: "rtc", codec: "vp8"});
  const rtm = new AgoraRTM.RTM(appId, String(uid));
  const context = new AudioContext();
  await context.resume();
  const output = context.createMediaStreamDestination();
  const track = AgoraRTC.createCustomAudioTrack({mediaStreamTrack: output.stream.getAudioTracks()[0]});
  window.petVoice = {rtc, context, output, finalText: "", agentText: "", listening: false, nextSample: 0};
  rtm.addEventListener("message", event => {
    if (!petVoice.listening || String(event.publisher) !== String(agentUid)) return;
    let data;
    try {
      const message = typeof event.message === "string" ? event.message : new TextDecoder().decode(event.message);
      data = JSON.parse(message);
    } catch {
      return;
    }
    console.log("rtm " + JSON.stringify(data));
    // Raw names are unconfirmed in the docs; run with AEROCUB_RTM_LOG=1 to see them.
    const done = data?.final === true || data?.turn_status === 1;
    if (!done || typeof data?.text !== "string") return;
    if (data.object === "user.transcription") petVoice.finalText = data.text.trim();
    if (data.object === "assistant.transcription") petVoice.agentText = data.text.trim();
  });
  await rtc.join(appId, channel, token, uid);
  await rtm.login({token});
  await rtm.subscribe(channel);
  await rtc.publish(track);
}

function playBoardAudio(encoded) {
  const bytes = Uint8Array.from(atob(encoded), ch => ch.charCodeAt(0));
  const samples = new DataView(bytes.buffer);
  const {context, output} = petVoice;
  const buffer = context.createBuffer(1, bytes.length / 2, 16000);
  const channel = buffer.getChannelData(0);
  for (let i = 0; i < channel.length; i++) channel[i] = samples.getInt16(2 * i, true) / 32768;
  const source = context.createBufferSource();
  source.buffer = buffer;
  source.connect(output);
  const start = Math.max(context.currentTime, petVoice.nextSample);
  source.start(start);
  petVoice.nextSample = start + buffer.duration;
  petVoice.listening = true;
}
