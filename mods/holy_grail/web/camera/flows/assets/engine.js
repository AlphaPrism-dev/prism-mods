// SPDX-License-Identifier: AGPL-3.0-only
"use strict";

const photo = scene => scene === "daylight" ? "url('assets/clear-daylight.jpg')" : "url('assets/blue-hour.jpg')";
const Overdrive = (() => {
  // Synthetic stills workload, not measured camera throughput.
  const meterMs=90, applyMs=80;
  // The camera edits guard and ramp independently. SMNU combines them in one row.
  const menu = CONTROLLER_MENU.slice();
  menu[6] = ["Highlight guard", 1, ["Off", "On"]];
  const minimum = index => Number.parseFloat(menu[1][2][index]);
  const night = index => Number.parseFloat(menu[2][2][index]);
  const frames = index => Number(menu[3][2][index]);
  const frameCount = c => c.frameCount ?? frames(c.frames);
  const maxFrames = 9999;
  const reserve = index => Number.parseFloat(menu[7][2][index]);
  const shutterCap = index => Number.parseFloat(menu[8][2][index]);
  const limit = (value, min, max) => Math.max(min, Math.min(max, value));
  const bytes = Uint8Array.from(atob(CONTROLLER_BYTES), value => value.charCodeAt(0));
  const controller = new WebAssembly.Module(bytes);
  const sceneList = [
    { id: "daylight", label: "Clear daylight", preview: "Midday lake", hook: "A steady scene for a fixed exposure." },
    { id: "sunset", label: "Sunset", preview: "Day to night", hook: "The light fades from late afternoon into blue hour." },
    { id: "sunrise", label: "Sunrise", preview: "Night to day", hook: "The lake brightens from twilight into morning." },
    { id: "clouds", label: "Clouds & highlights", preview: "Passing weather", hook: "Clouds cross the lake before a highlight breaks through." },
    { id: "delay", label: "Slow card & missing preview", preview: "Slow write", hook: "Early frames lose their preview. A later write misses its deadline." },
    { id: "disconnect", label: "Camera disconnect", preview: "Interrupted capture", hook: "The camera link drops during the fourth frame." }
  ];
  const delays = [0, 2, 5, 10, 30];
  const apertures = ["f/2.8", "f/4", "f/5.6", "f/8", "f/11"];
  // Index 0 corresponds to Av = 3 EV. VIEW 2 uses a simulated f/2.8–22 lens.
  const fStops = ["2.8","3.2","3.5","4","4.5","5","5.6","6.3","7.1","8","9","10","11","13","14","16","18","20","22"].map(n => "f/" + n);
  const delaySeconds = c => c.delaySeconds ?? delays[c.delay];
  const openingLights = { daylight: 12, sunset: 11.4, sunrise: 2, clouds: 11.4, delay: 11.4, disconnect: 11.4 };
  const initialCamera = { shutter: 8000, iso: 100, aperture: "f/8", mode: "A" };
  const faultText = {
    overdue: "The next shot missed its deadline.",
    captureTimeout: "The simulated camera took too long to finish this shot.",
    lostMeter: "Three consecutive RAWs arrived without a usable preview.",
    disconnect: "The camera disconnected during the shot. Check the card for the last frame.",
    readback: "The camera reported different exposure settings before the shutter fired.",
    camera: "The controller could not apply the requested exposure."
  };
  const timed = new Set(["delay", "waiting", "applying", "exposing", "saving", "metering", "draining", "restoring"]);
  const finished = new Set(["complete", "stopped", "fault", "unconfirmed"]);
  const config = (scene = "sunset") => ({
    ramp: scene === "daylight" ? 0 : 1,
    cadence: scene === "daylight" ? 0 : 1,
    base: 3, night: 2, frames: ["sunset", "sunrise", "clouds"].includes(scene) ? 2 : 0, delay: 0, aperture: 3,
    iso: 2, compensation: 3, protect: 1, reserve: 1, shutter: 3
  });
  function validate(c) {
    const count = frameCount(c);
    if (!Number.isInteger(count) || count < 1 || count > maxFrames) return "Invalid frame count.";
    if (!Number.isInteger(delaySeconds(c)) || delaySeconds(c) < 0 || delaySeconds(c) >= 360000) return "Invalid start delay.";
    if (c.ramp && c.params >= 2 && !(c.minAv <= c.av && c.av <= c.maxAv)) return "Start aperture outside limits.";
    if (c.ramp && c.cadence && night(c.night) < minimum(c.base)) {
      return "Night interval must be at least as long as the day interval.";
    }
    if (reserve(c.reserve) >= minimum(c.base)) return "Write reserve must be shorter than the start interval.";
    return "";
  }
  const hms = seconds => [Math.floor(seconds / 3600), Math.floor(seconds / 60) % 60, seconds % 60]
    .map(part => String(part).padStart(2, "0"));
  const formatTime = (ms, fraction = false) => {
    const seconds = Math.max(0, fraction ? Math.ceil(ms / 100) / 10 : Math.ceil(ms / 1000));
    if (fraction && seconds < 60) return seconds.toFixed(1) + " s";
    const s = Math.ceil(seconds);
    if (s < 60) return s + " s";
    if (s < 3600) return Math.floor(s / 60) + "m " + String(s % 60).padStart(2, "0") + "s";
    return hms(s).join(":");
  };
  const formatShutter = us => us < 290000 ? "1/" + Math.round(1e6 / us) + " s" : Number((us / 1e6).toFixed(2)) + " s";
  function duration(c) {
    const count = frameCount(c);
    const delay = delaySeconds(c);
    const low = delay + minimum(c.base) * (count - 1);
    const high = c.ramp && c.cadence ? delay + night(c.night) * (count - 1) : low;
    return formatTime(low * 1000) + (low === high ? "" : "–" + formatTime(high * 1000));
  }
  // The start delay precedes the first shutter. The last exposure, write,
  // meter reading and restore all belong to the take.
  function forecastTake(settings, scene, previous) {
    const key = JSON.stringify([scene, settings]);
    if (previous?.key === key) return previous;
    const trial = new Run(settings, scene);
    while (trial.active) trial.step();
    if (trial.phase !== "complete") return { key, duration: null };
    return { key, duration: trial.now, firstShot: trial.firstShot, takeSeconds: trial.takeSeconds };
  }
  const wallTime = new Intl.DateTimeFormat("en-US", {
    hour: "numeric", minute: "2-digit", second: "2-digit", hour12: true
  });
  const localDay = d => Date.UTC(d.getFullYear(), d.getMonth(), d.getDate()) / 86400000;
  function clockAt(now, seconds) {
    const stamp = new Date(now + seconds * 1000);
    const days = localDay(stamp) - localDay(new Date(now));
    return wallTime.format(stamp) + (days ? " +" + days + "d" : "");
  }
  function reviewTimes(forecast, now = Date.now()) {
    // Use the same whole seconds as the LCD duration so all three readouts agree.
    const start = Math.round(forecast.firstShot / 1000);
    return [clockAt(now, start), clockAt(now, start + forecast.takeSeconds)];
  }
  const gaussian = (x, center, width) => Math.exp(-(((x - center) / width) ** 2));

  class Run {
    constructor(settings, scene, injections = []) {
      const error = validate(settings);
      if (error) throw new Error(error);
      this.c = { ...settings };
      this.scene = scene;
      this.api = new WebAssembly.Instance(controller).exports;
      this.queue = new Set(injections);
      this.original = { ...initialCamera };
      this.camera = { ...this.original };
      this.goal = frameCount(settings);
      this.now = 0;
      this.firstShot = null;
      this.lastShot = null;
      this.raws = 0;
      this.connected = true;
      this.restored = null;
      this.stopping = false;
      this.reason = "";
      this.warning = "";
      this.held = false;
      this.limited = false;
      this.protection = 0;
      this.rate = 0;
      this.light = openingLights[scene];
      this.trace = [];
      this.reviewSamples = [];
      const c = this.c;
      const api = this.api;
      const adaptive = c.ramp ? c.cadence : 0;
      if (api.hg_setup(adaptive, c.base, c.night, c.frames, c.iso, c.compensation, c.protect, c.reserve) !== 1
        || (c.frameCount !== undefined && api.hg_frame_count(this.goal) !== 1)
        || api.hg_start_delay(delaySeconds(c)) !== 1
        || api.hg_shutter_limit(c.shutter) !== 1) throw new Error("The exposure configuration was rejected.");
      const av = c.av ?? (9 + 3 * c.aperture);
      if (c.params !== undefined && api.hg_ramp_params(c.ramp ? c.params : 0, c.minAv, c.maxAv) !== 1)
        throw new Error("The ramp parameters were rejected.");
      let index = scene === "sunrise" ? 43 : scene === "daylight" ? 18 : 22;
      const maxOpen = Math.min(minimum(c.base) - reserve(c.reserve), shutterCap(c.shutter));
      while (api.hg_us(index) > maxOpen * 1000000) index--;
      const iso = scene === "sunrise" ? Math.min(18, 9 + c.iso * 3) : 0;
      if (api.hg_begin(index, iso, av) !== 1) throw new Error("The opening exposure does not fit the shooting interval.");
      this.openingEV = api.hg_get(10);
      this.plan = this.exposure();
      this.due = api.hg_get(7);
      this.transition(this.due > 0 ? "delay" : "waiting", this.due, "Sequence armed");
    }
    get active() { return timed.has(this.phase); }
    get takeSeconds() { return this.firstShot === null ? 0 : Math.round((this.now - this.firstShot) / 1000); }
    get ended() { return finished.has(this.phase); }
    get remaining() { return this.until === Infinity ? 0 : Math.max(0, this.until - this.now); }
    get next() { return this.stopping || this.ended || this.phase === "restoring" ? null : Math.max(0, this.due - this.now); }
    get interval() { return this.api.hg_get(8); }
    get trend() {
      if (!this.c.ramp) return "Fixed exposure";
      if (this.raws < 3) return "Reading light";
      const rate = this.api.hg_get(24);
      return rate < -0.5 ? "Light falling" : rate > 0.5 ? "Light rising" : "Light steady";
    }
    exposure() {
      const get = this.api.hg_get;
      return {
        s: get(4), i: get(5), av: get(6), ev: get(10),
        shutter: this.api.hg_us(get(4)), iso: this.api.hg_iso(get(5)),
        aperture: fStops[get(6) - 9], mode: "M"
      };
    }
    log(label) {
      this.trace.push({ time: this.now, phase: this.phase, label, raws: this.raws });
      if (this.trace.length > 350) this.trace.shift();
    }
    transition(phase, deadline, label) {
      this.phase = phase;
      this.until = deadline;
      if (label) this.log(label);
    }
    inject(kind) { this.queue.add(kind); }
    take(kind) { return this.queue.delete(kind); }
    act(ms) {
      const target = this.now + Math.max(0, ms);
      while (this.active && this.until <= target) {
        this.now = this.until;
        this.advance();
      }
      if (this.active) this.now = target;
    }
    step() {
      if (!this.active) return;
      this.now = this.until;
      this.advance();
    }
    stop() {
      if (!this.active || this.stopping || this.phase === "restoring") return;
      this.stopping = true;
      this.reason = "Requested by photographer";
      this.log("Stop confirmed; no new shutter triggers");
      if (this.phase === "exposing" || this.phase === "saving" || this.phase === "metering") {
        this.drain = this.phase;
        this.transition("draining", this.until, "Finishing the current RAW");
      } else this.restore("stopped");
    }
    restore(outcome) {
      // A stop can let the card finish writing but skip metering. Preserve that
      // frame's actual exposure before the camera reverts to its initial state.
      if (this.raws > this.reviewSamples.length) {
        this.reviewSamples.push({frame:this.raws, ev:this.camera.ev, shutter:this.camera.shutter,
          iso:this.camera.iso, aperture:this.camera.aperture, held:true, nextMs:null});
      }
      this.outcome = outcome;
      this.api.hg_off(0);
      this.transition("restoring", this.now + 700, "Restoring original camera settings");
    }
    reconnect() {
      this.connected = true;
      if (this.phase === "unconfirmed") this.log("Camera connection recovered");
    }
    retryRestore() {
      if (this.phase === "unconfirmed" && this.connected) this.restore(this.outcome);
    }
    fail(code) {
      this.reason = faultText[code];
      this.log(this.reason);
      this.restore("fault");
    }
    advance() {
      const c = this.c;
      const api = this.api;
      const frame = this.raws + 1;
      switch (this.phase) {
        case "delay":
          this.transition("waiting", this.due, "Start delay ended");
          return;
        case "waiting": {
          this.plan = this.exposure();
          this.held = false;
          this.warning = "";
          // Stage settings ahead of the due time. The first frame has no earlier slot.
          const late = this.take("late");
          this.transition("applying", late ? this.due + 650 : Math.max(this.due, this.now + applyMs), "Checking exposure readback");
          return;
        }
        case "applying": {
          this.camera = { ...this.plan };
          const manual = this.take("readback") ? 0 : 1;
          this.ticket = api.hg_claim(this.now, this.plan.s, this.plan.i, this.plan.av, manual);
          if (this.ticket <= 0) return this.fail(this.ticket === -10 ? "overdue" : manual ? "camera" : "readback");
          this.firstShot ??= this.now;
          this.lastShot = this.now;
          this.disconnecting = this.take("disconnect") || this.scene === "disconnect" && frame === 4;
          const exposure = Math.max(190, this.plan.shutter / 1000);
          this.nextDue = this.now + this.interval;
          this.due = this.nextDue;
          this.transition("exposing", this.now + exposure, "Shutter fired");
          return;
        }
        case "exposing":
          if (this.disconnecting) return this.disconnect();
          this.startSaving();
          return;
        case "saving":
          this.rawWritten();
          return;
        case "metering":
          this.finishShot();
          return;
        case "draining":
          if (this.drain === "exposing") {
            if (this.disconnecting) return this.disconnect();
            this.startSaving(true);
          } else if (this.drain === "saving") {
            if (this.rawWritten(true)) this.restore("stopped");
          } else this.restore("stopped");
          return;
        case "restoring":
          if (!this.connected || this.take("restore")) {
            this.restored = false;
            this.transition("unconfirmed", Infinity, "Settings restoration could not be confirmed");
          } else {
            this.camera = { ...this.original };
            this.restored = true;
            this.transition(this.outcome, Infinity, "Original settings restored");
          }
          return;
      }
    }
    disconnect() {
      this.connected = false;
      this.fail("disconnect");
    }
    startSaving(drain = false) {
      const slow = this.take("slow") || this.scene === "delay" && this.raws === 8;
      const writeTime = slow ? this.interval + 750 :
        Math.max(120, Math.min(380, this.nextDue - this.now - meterMs - applyMs));
      this.writeDeadline = this.nextDue + 500;
      const writeEnd = this.now + writeTime;
      this.drain = "saving";
      this.transition(drain ? "draining" : "saving", Math.min(writeEnd, this.writeDeadline + 1), "Writing RAW");
    }
    rawWritten(drain = false) {
      if (this.now > this.writeDeadline) {
        this.api.hg_check_time(this.now);
        this.fail("captureTimeout");
        return false;
      }
      this.raws++;
      if (!drain) this.transition("metering", this.now + meterMs, "RAW saved; reading preview");
      else this.log("In-flight RAW saved");
      return true;
    }
    sceneProgress() {
      return (this.raws - 1) / Math.max(1, this.goal - 1);
    }
    finishShot() {
      const c = this.c;
      const p = this.sceneProgress();
      const smooth = p * p * (3 - 2 * p);
      const missing = this.take("preview") || this.scene === "delay" && this.raws <= 2;
      let spark = 0;
      if (this.scene !== "daylight") {
        const dawn = this.scene === "sunrise";
        const start = this.openingEV + (dawn ? -0.5 * c.compensation : 0);
        const end = dawn ? 13 : -4.6;
        const clouds = this.scene === "clouds" ? 1.7 * gaussian(p, .37, .04) + 0.8 * gaussian(p, .66, .05) : 0;
        this.light = start + (end - start) * smooth - clouds;
        spark = this.scene === "clouds" && p > .44 && p < .48 ? 18 : 0;
      }
      const lum = this.scene === "daylight" ? 0 : limit(this.light - this.api.hg_get(10), -8, 7);
      const checked = this.api.hg_check_time(this.now);
      if (checked !== 1) return this.fail("captureTimeout");
      // In ordinary Interval mode the camera plan ignores the ramp calculation.
      const result = c.ramp && missing ? this.api.hg_hold_meter(this.ticket)
        : this.api.hg_observe(this.ticket, c.ramp ? lum : 0, 0, c.ramp ? spark : 0);
      this.held = Boolean(c.ramp && missing);
      if (this.held) {
        this.warning = "Preview unavailable. Holding exposure.";
        this.log(this.warning);
      }
      if (result < 0) return this.fail(result === -12 ? "lostMeter" : "camera");
      this.limited = Boolean(c.ramp && this.api.hg_get(17));
      this.protection = c.ramp ? this.api.hg_get(13) : 0;
      this.rate = c.ramp ? this.api.hg_get(12) : 0;
      this.reviewSamples.push({ frame: this.raws, ev: this.camera.ev, shutter: this.camera.shutter,
        iso: this.camera.iso, aperture: this.camera.aperture, held: this.held, nextMs: this.api.hg_get(7) });
      if (this.raws >= this.goal) return this.restore("complete");
      this.due = this.api.hg_get(7);
      this.plan = this.exposure();
      this.transition("waiting", Math.max(this.now, this.due - 160), "Waiting for next frame");
    }
  }
  return { Run, sceneList, config, minimum, night, frames, frameCount, maxFrames, reserve, shutterCap, delays, apertures, fStops,
    validate, formatTime, formatShutter, hms, duration, forecastTake, reviewTimes, clockAt, menu, initialCamera };
})();
