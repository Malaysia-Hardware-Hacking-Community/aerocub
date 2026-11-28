// The audio source is the board's PCM stream. This page never requests a laptop microphone.
async function joinVoice({appId, token, channel, uid, agentUid}) {
  AgoraRTC.setLogLevel(4);
  const rtc = AgoraRTC.createClient({mode: "rtc", codec: "vp8"});
  const rtm = new AgoraRTM.RTM(appId, String(uid));
  const context = new AudioContext();
  await context.resume();
  const output = context.createMediaStreamDestination();
  const track = AgoraRTC.createCustomAudioTrack({mediaStreamTrack: output.stream.getAudioTracks()[0]});
  window.petVoice = {rtc, context, output, finalText: "", agentText: "", listening: false, nextSample: 0, lastLoud: 0, speaker: []};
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
    if (data.object === "user.transcription") {
      petVoice.finalText = data.text.trim();
      petVoice.userTurn = data.turn_id;
      petVoice.agentText = "";
      // Drop the join greeting's audio so the board speaks only the answer.
      petVoice.speaker.length = 0;
    }
    // The greeting is its own turn; only the turn answering the question counts.
    if (data.object === "assistant.transcription" && petVoice.finalText &&
        !(data.turn_id < petVoice.userTurn)) petVoice.agentText = data.text.trim();
  });
  rtc.on("user-published", async (user, mediaType) => {
    if (mediaType !== "audio" || String(user.uid) !== String(agentUid)) return;
    await rtc.subscribe(user, "audio");
    user.audioTrack.play();
    // The board plays the reply: keep mono 16 kHz int16, box-filtered down from the SDK rate.
    user.audioTrack.setAudioFrameCallback(buffer => {
      if (!petVoice.listening) return;
      const input = buffer.getChannelData(0);
      const ratio = buffer.sampleRate / 16000;
      const pcm = new Int16Array(Math.floor(input.length / ratio));
      for (let i = 0; i < pcm.length; i++) {
        let sum = 0;
        const from = Math.floor(i * ratio), to = Math.floor((i + 1) * ratio);
        for (let j = from; j < to; j++) sum += input[j];
        pcm[i] = Math.max(-1, Math.min(1, sum / (to - from))) * 32767;
      }
      petVoice.speaker.push(pcm);
    }, 2048);
    setInterval(() => {
      if (petVoice.listening && user.audioTrack.getVolumeLevel() > 0.02) petVoice.lastLoud = performance.now();
    }, 100);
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

function takeSpeaker() {
  const chunks = petVoice.speaker.splice(0);
  const bytes = new Uint8Array(chunks.reduce((n, c) => n + c.byteLength, 0));
  let at = 0;
  for (const c of chunks) {
    bytes.set(new Uint8Array(c.buffer), at);
    at += c.byteLength;
  }
  let text = "";
  for (let i = 0; i < bytes.length; i += 0x8000) text += String.fromCharCode(...bytes.subarray(i, i + 0x8000));
  return btoa(text);
}
