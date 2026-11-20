export function panelFrameFilter() {
  let drawing = false;
  return data => {
    if (data instanceof ArrayBuffer) {
      return drawing && new Uint8Array(data)[0] === 1 ? null : data;
    }
    if (!data.includes("\\u001e") && !data.includes("\\u001f")) return data;

    const event = JSON.parse(data);
    if (event.t !== "serial" || event.src !== "uart0") return data;
    // esp32sim emits UART bytes before the panel snapshot from the same tick.
    event.data = event.data.replace(/[\x1e\x1f]\r?\n?/g, marker => {
      drawing = marker[0] === "\x1e";
      return "";
    });
    return event.data ? JSON.stringify(event) : null;
  };
}
