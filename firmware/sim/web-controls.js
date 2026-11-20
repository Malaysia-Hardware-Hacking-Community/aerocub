import { panelFrameFilter } from "./panel-frames.mjs";

const connectPreview = connect;
connect = () => {
  window.aerocubFrameFilter = panelFrameFilter();
  connectPreview();
};

(() => {
  const display = document.getElementById("lcd");
  display.style.setProperty("border-radius", "29px", "important");

  const button = document.getElementById("audioBtn");
  button.textContent = "Enable audio";
  button.onclick = async () => {
    button.disabled = true;
    try {
      if (audioCtx) {
        const previous = audioCtx;
        audioCtx = null;
        await previous.close();
      } else {
        const next = new (window.AudioContext || window.webkitAudioContext)({ sampleRate: ctxRate });
        try {
          await next.resume();
          playHead = 0;
          audioCtx = next;
        } catch (error) {
          await next.close();
          throw error;
        }
      }
    } catch (error) {
      console.warn("Could not change emulator audio", error);
    } finally {
      button.textContent = audioCtx ? "Mute audio" : "Enable audio";
      button.disabled = false;
    }
  };
})();

connect();
