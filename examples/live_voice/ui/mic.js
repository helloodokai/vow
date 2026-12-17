// The microphone as 24 kHz 16-bit PCM, the Realtime API's own format, in pieces of 100 ms.
class Mic extends AudioWorkletProcessor {
  constructor() {
    super();
    this.step = sampleRate / 24000;        // the web view's rate to the model's
    this.at = 0;
    this.out = new Int16Array(2400);
    this.n = 0;
  }

  process([input]) {
    const ch = input[0];
    if (!ch) return true;
    for (; this.at < ch.length; this.at += this.step) {
      this.out[this.n++] = Math.max(-1, Math.min(1, ch[Math.floor(this.at)])) * 0x7fff;
      if (this.n === this.out.length) {
        this.port.postMessage(this.out.buffer, [this.out.buffer]);
        this.out = new Int16Array(2400);
        this.n = 0;
      }
    }
    this.at -= ch.length;
    return true;
  }
}

registerProcessor("mic", Mic);
