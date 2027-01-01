// Only the visual timeline is seekable. The supplied score runs independently
// through chapter jumps, scrubbing, and the handoff to Explore.
export class LessonClock extends EventTarget {
  #offset = 0;
  #start = null;
  get currentTime() {
    const elapsed =
      this.#start === null ? 0 : (performance.now() - this.#start) / 1000;
    return Math.min(74, this.#offset + elapsed);
  }
  set currentTime(value) {
    this.#offset = value;
    if (this.#start !== null) this.#start = performance.now();
  }
  get ended() {
    return this.currentTime >= 74;
  }
  get paused() {
    return this.#start === null;
  }
  play() {
    if (!this.paused) return;
    this.#start = performance.now();
    this.dispatchEvent(new Event("play"));
  }
  pause() {
    this.#offset = this.currentTime;
    this.#start = null;
  }
}
