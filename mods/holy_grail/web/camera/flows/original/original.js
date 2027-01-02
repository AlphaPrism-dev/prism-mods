// SPDX-License-Identifier: AGPL-3.0-only
"use strict";

const get = id => document.getElementById(id);
const model = Overdrive;
const lcd = get("lcd");
const screen = get("lcd-content");
const sceneSelect = get("scene");
const speedSelect = get("speed");
const menus = model.menu;
const fields = {
  ramp: { label: "Time-lapse mode", values: ["Fixed exposure", "Auto Ramping"] },
  cadence: { label: "Interval mode", values: ["Fixed length", "Auto Variable"] },
  base: { label: "Interval", values: menus[1][2] },
  night: { label: "Night interval", values: menus[2][2] },
  frameCount: { label: "Frames" },
  delaySeconds: { label: "Start delay" },
  params: { label: "Ramp params", values: ["Shutter + ISO", "Shutter + ISO (balanced)",
    "Shutter + Aperture + ISO", "Shutter + Aperture + ISO (balanced)"] },
  av: { label: "Fixed aperture", values: model.fStops },
  minAv: { label: "Min. aperture", values: model.fStops },
  maxAv: { label: "Max. aperture", values: model.fStops },
  iso: { label: "Max. ISO", values: menus[4][2] },
  compensation: { label: "Night target", values: menus[5][2].map(value => value.replace("-", "−")) },
  protect: { label: "Highlight guard", values: menus[6][2] },
  shutter: { label: "Max. shutter", values: menus[8][2] },
  reserve: { label: "Write reserve", values: menus[7][2] }
};
const delayUnits = [
  { label: "Hours", scale: 3600, count: 100 },
  { label: "Minutes", scale: 60, count: 60 },
  { label: "Seconds", scale: 1, count: 60 }
];
const phases = {
  delay: "Start delay", waiting: "Waiting", applying: "Checking exposure", exposing: "Exposing",
  saving: "Saving RAW", metering: "Metering", draining: "Finishing RAW", restoring: "Restoring"
};
const isLive = () => run?.active;
const current = () => path.at(-1);
// The controller represents aperture in thirds of a stop, starting at Av 3 (f/2.8).
const firstAv = 9;
function value(key, index = config[key]) {
  if (key === "frameCount") return String(index);
  if (key === "delaySeconds") return model.hms(index).join(":");
  const range = fields[key].values;
  return range[index - (range === model.fStops ? firstAv : 0)];
}
const adapted = () => config.ramp && config.cadence;
const apertureRamp = () => config.ramp && config.params >= 2;
function compactRamp() {
  const controls = apertureRamp() ? "S + A + ISO" : "Shutter + ISO";
  const balanced = config.params === 1 || config.params === 3;
  return controls + (balanced ? ' <abbr class="ramp-bal" title="Balanced" aria-label="Balanced">BAL</abbr>' : "");
}
function label(key) {
  if (key === "base" && adapted()) return "Day interval";
  if (key === "av" && apertureRamp()) return "Start aperture";
  return fields[key].label;
}
const time = (ms, fractional = false) => model.formatTime(ms, fractional);
const shutter = us => model.formatShutter(us).replace(/(1\/\d+) s$/, "$1");

let scene = model.sceneList[1];
function initialSettings() {
  const settings = model.config(scene.id);
  return { ...settings, frameCount: model.frames(settings.frames), delaySeconds: 0,
    params: 0, av: 18, minAv: firstAv, maxAv: 21 };
}
let config = initialSettings();
let path = [];
let run = null;
let presentation = 0;
let clockFrozen = false;
let lastFrame = performance.now();
let lastPaint = 0;

function screenState(type, extra = {}) {
  return { type, selected: 0, ...extra };
}
function push(type, extra) {
  path.push(screenState(type, extra));
  render();
}
function back() {
  if (path.length > 1) path.pop();
  else if (current().type === "result" && run.restored) return prepareNext();
  render();
}
function home() {
  path = [screenState("view-setup")];
}
function prepareNext() {
  run = null;
  clockFrozen = false;
  home();
  render();
}
function changeScene() {

  if (isLive() || run?.phase === "unconfirmed") return;
  scene = model.sceneList.find(item => item.id === sceneSelect.value);
  config = initialSettings();
  prepareNext();
}
function edit(key) {
  push("edit", { key, draft: config[key], unit: delayUnits.length - 1 });
}
function wrap(n, length) {
  return ((n % length) + length) % length;
}
function stepValue(key, index, steps) {
  if (key === "frameCount") return Math.max(1, Math.min(model.maxFrames, index + steps));
  if (key === "delaySeconds") return Math.max(0, Math.min(359999, index + steps));
  const range = fields[key].values;
  if (range !== model.fStops) return wrap(index + steps, range.length);
  // Only cycle through stops that can be used with the other selected limit.
  const low = key === "maxAv" || (key === "av" && apertureRamp()) ? config.minAv : firstAv;
  const high = key === "minAv" || (key === "av" && apertureRamp()) ? config.maxAv : firstAv + range.length - 1;
  return low + wrap(index - low + steps, high - low + 1);
}
function commit(key, n) {
  config[key] = n;
  if (apertureRamp()) config.av = Math.max(config.minAv, Math.min(config.maxAv, config.av));
}
let forecast = null;
function showSchedule() {
  const line = get("take-clock");
  if (!line) return;
  const [first, finish] = model.reviewTimes(forecast);

  get("first-shot").textContent = first;
  get("take-finish").textContent = finish;
}
setInterval(showSchedule, 1000);
function review() {
  push("review");
}
function fixTiming(){
  home();
  const night = model.validate(config).startsWith("Night");
  if (!night) path.push(screenState("ramp"));
  current().selected = rows(current()).findIndex(item=>item.key===(night?"night":"reserve"));
  render();
}
function start() {
  if (model.validate(config)) return;
  run = new model.Run(config, scene.id);
  path = [screenState("live")];
  clockFrozen = false;
  presentation = 0;
  get("announce").textContent = "Time-lapse armed.";
  render();
}
function startStopPrompt() {
  if (!isLive() || run.stopping || run.phase === "restoring") return;
  push("confirm-stop");
}
function stop() {
  clockFrozen = false;
  path = [screenState("live")];
  run.stop();
  render();
}
function restore() {
  if (!run.connected) {
    run.reconnect();
    return render();
  }
  run.retryRestore();
  clockFrozen = false;
  path = [screenState("live")];
  render();
}
function cycleDisplay(direction) {
  const modes = 2;
  presentation = (presentation + direction + modes) % modes;
  render();
}
const row = (title, action, detail = "", critical = false, tip = "") => ({ title, detail, action, critical, tip });
const field = key => ({ ...row(label(key), () => edit(key), value(key), false, settingTip(key, config[key])), key });
function rows(frame) {
  switch (frame.type) {
    case "view-setup":
      return [
        row("Exposure preview", () => push("preview"), value("av") + "  ›"),
        field("ramp"), ...(config.ramp ? [field("params"), field("cadence")] : []), field("base"),
        ...(adapted() ? [field("night")] : []),
        row(config.ramp ? "Ramping options" : "Camera settings", () => push("ramp"), "›"),
        field("frameCount"), field("delaySeconds"),
        row("Start time-lapse", review, "›")
      ];
    case "ramp":
      return [
        field("av"),
        ...(apertureRamp() ? [field("minAv"), field("maxAv")] : []),
        ...(config.ramp ? ["iso", "shutter", "compensation", "protect"].map(field) : []),
        field("reserve")
      ];
    case "review":
      return [
        model.validate(config) ? row("Check timing", fixTiming, "›") : row("Start time-lapse", start, "›"),
      ];
    case "run-menu":
      return [
        row("Return to shooting", () => { path = [screenState("live")]; render(); }, "‹"),
        row("Stop time-lapse", startStopPrompt, "", true)
      ];
    case "confirm-stop":
      return [row(clockFrozen?"Resume shooting":"Keep shooting", () => { clockFrozen=false; path = [screenState("live")]; render(); }),
        row("Stop & restore", stop, "", true)];
    case "result":
      return run.phase === "unconfirmed"
        ? [row(run.connected ? "Retry restore" : "Reconnect camera", restore, "›")]
        : [row("New take", prepareNext, "›")];
    default:
      return null;
  }
}
function menuMarkup(entries, shown = 5) {
  const selected = current().selected;
  const startIndex = Math.max(0, selected - shown + 1);
  return `<div class="menu-list" role="listbox" aria-label="Camera menu">${entries.slice(startIndex, startIndex + shown).map((entry, i) => {
    const index = startIndex + i;
    return `<button type="button" role="option" tabindex="-1" class="lcd-row ${entry.critical ? "critical" : ""}"
      data-index="${index}" aria-selected="${String(index === selected)}" aria-disabled="${String(!entry.action)}">
      <span>${entry.title}</span><span>${entry.key === "params" ? compactRamp() : entry.detail}</span></button>`;
  }).join("")}</div>`;
}
function settingTip(key, n) {
  switch (key) {
    case "ramp": return n ? "Adjust exposure between shots as the light changes." : "Keep shutter, aperture and ISO fixed for the take.";
    case "cadence": return n ? "Blend day and night intervals as the light changes." : "Keep the same time between shots in any light.";
    case "base": return adapted() ? "Time between shots in daylight. This is the shortest interval." : "Time from the start of one shot to the next.";
    case "night": return "Longest gap between shots as the scene darkens.";
    case "delaySeconds": return "Wait this long before the first shot.";
    case "params": return [
      "Use shutter speed first, then ISO. Keep aperture fixed.",
      "Balanced. Alternate shutter speed and ISO when possible.",
      "As light fades, slow the shutter, open the aperture, then raise ISO.",
      "Balanced. Share adjustments across shutter, aperture and ISO."
    ][n];
    case "av": return apertureRamp() ? "Start here, then vary aperture within your limits." : "Keep the same depth of field throughout the take.";
    case "minAv": return "Smallest f-number. The lens can open this wide.";
    case "maxAv": return "Largest f-number. The lens can stop down this far.";
    case "iso": return "Highest ISO allowed as light fades. Lower values limit noise.";
    case "shutter": return "Longest exposure allowed after reserving time to save.";
    case "compensation": return "Set how much darker night should look than day.";
    case "protect": return n ? "Reduce exposure when bright areas start clipping." : "Ignore clipped highlights when adjusting exposure.";
    case "reserve": return "Leave time after each shot for saving and metering.";
    default: return "";
  }
}
function delayEditor(frame) {
  const parts = model.hms(frame.draft);
  const dials = delayUnits.map(({label}, i) => {
    const active = i === frame.unit;
    return `<div class="delay-unit" data-unit="${i}" role="group" aria-label="${label}">
      <button type="button" data-delta="1" aria-label="Increase ${label.toLowerCase()}">▲</button>
      <button type="button" class="delay-number" aria-pressed="${active}">
        <strong>${parts[i]}</strong><small>${label}</small>
      </button>
      <button type="button" data-delta="-1" aria-label="Decrease ${label.toLowerCase()}">▼</button>
    </div>`;
  });
  return `<div class="delay-editor"><div class="delay-dials">${dials.join("")}</div>
    <div class="editor-note">${settingTip(frame.key)}</div></div>`;
}
function frameStepHint() {
  return `<div class="editor-note frame-steps">
    <span><b aria-label="Left and right">◀ ▶</b> ±100 frames</span>
    <span><button data-delta="-1" aria-label="Subtract 1 frame">−</button><svg width="18" height="18" viewBox="0 0 20 20" role="img" aria-label="Control wheel"
      fill="none" stroke="currentColor" stroke-width="1.5">
      <circle cx="10" cy="10" r="8.5"/><circle cx="10" cy="10" r="3"/>
      <path d="M10 3v2M10 15v2M3 10h2M15 10h2"/>
    </svg> ±1 frame<button data-delta="1" aria-label="Add 1 frame">+</button></span>
  </div>`;
}
function editorMarkup(frame) {
  const {key, draft} = frame;
  if (key === "delaySeconds") return delayEditor(frame);
  const previous = stepValue(key, draft, -1);
  const next = stepValue(key, draft, 1);
  const tip = previous === draft ? "Widen the aperture limits to allow more stops." : settingTip(key, draft);
  return `<div class="editor-pane">
    <div class="editor-value ${key === "params" ? "ramp-choice" : ""}">
      <button type="button" data-step="-1" aria-label="Previous value" ${previous === draft ? "disabled" : ""}>‹</button>
      <button type="button" class="value" data-key="ok" title="Set">${value(key, draft)}</button>
      <button type="button" data-step="1" aria-label="Next value" ${next === draft ? "disabled" : ""}>›</button>
    </div>
    ${key === "frameCount" ? frameStepHint() : `<div class="editor-note">${tip}</div>`}
  </div>`;
}
function expoMarkup(measurement) {
  return `<div class="expo-line">
    <div><small>SHUTTER</small>${shutter(measurement.shutter)}</div>
    <div><small>APERTURE</small>${measurement.aperture}</div>
    <div><small>ISO</small>${measurement.iso}</div>
  </div>`;
}
function previewMarkup() {
  const error = model.validate(config);
  if (error) return `<div class="notice-pane">${error}</div>`;
  const opening = new model.Run(config, scene.id).plan;
  const ramp = config.ramp ? compactRamp() : "Fixed exposure";
  return `<div class="live-pane preview"><div class="live-phase"><span>Opening frame</span><span>${ramp}</span></div>${expoMarkup(opening)}</div>`;
}
function shotsLeft() {
  const inFlight = run.phase === "exposing" || run.phase === "saving";
  return Math.max(0, run.goal - run.raws - Number(inFlight));
}
function nextShot() {
  return shotsLeft() && run.next !== null ? time(run.next, true) : "—";
}
function liveMarkup() {
  const phase = clockFrozen ? "Paused" : phases[run.phase];
  const currentExposure = ["waiting", "delay", "applying"].includes(run.phase) ? run.plan : run.camera;
  const fired = run.phase === "exposing";
  const tally = `<span class="tally ${fired ? "hot" : ""}" aria-hidden="true"></span>`;
  if (presentation === 1 && !run.stopping && !run.warning) {
    return `<div class="live-pane preview"><div class="live-phase"><span>${tally}${phase}</span><span>${run.raws} / ${run.goal}</span></div>
      ${expoMarkup(currentExposure)}</div>`;
  }
  const alert = run.warning ? "Preview missing · holding" : run.limited ? "Exposure limit" : run.protection > .1 ? "Highlight guard" : run.trend;
  return `<div class="live-pane">
    <div class="live-phase"><span>${tally}${phase}</span><span>${time(run.interval, true)} INT</span></div>
    <div class="value-grid"><div><small>RAW SAVED</small><strong>${run.raws}<em>/${run.goal}</em></strong></div>
    <div><small>${run.phase === "delay" ? "STARTS IN" : "NEXT FRAME"}</small><strong>${nextShot()}</strong></div></div>
    <progress max="${run.goal}" value="${run.raws}" aria-label="RAW frames saved"></progress>
    ${expoMarkup(currentExposure)}
    <div class="live-meta"><span>${time(run.now) + " elapsed"}</span>
      <span class="${run.warning || run.limited ? "alert" : ""}">${run.stopping ? "Shutter stopped" : alert}</span></div>
  </div>`;
}
function resultMarkup(entries) {
  const restored = run.restored;
  const original = run.original;
  const message = restored ? "Original settings restored" : "Settings restore unconfirmed";
  const detail = restored
    ? `${original.mode} · ${shutter(original.shutter)} · ${original.aperture} · ISO ${original.iso}`
    : run.connected ? "Retry restore before another take." : "Recover the camera connection first.";
  return `<div class="result-summary"><p>${run.raws} / ${run.goal} RAW saved</p>
    <p>${message}</p><p>${detail}</p></div>${menuMarkup(entries, 1)}`;
}
function render() {
  const frame = current();
  const entries = rows(frame);
  if (entries) frame.selected = Math.min(frame.selected, entries.length - 1);
  const body = get("camera-body");
  body.dataset.scene = scene.id;
  body.dataset.workflow = "view";
  lcd.dataset.screen = frame.type;
  lcd.dataset.phase = run?.phase || "idle";
  lcd.dataset.footer = frame.type==="live" && (run.stopping || run.phase==="restoring") ? "finishing" : "normal";
  let heading = "";
  let status = "M · RAW";
  let hints = ["MENU Back", "● Select"];
  let markup;
  switch (frame.type) {
    case "view-setup":
      heading = "Time Lapse Overdrive";
      hints = ["", `${frame.selected + 1} / ${entries.length} · ● Select`];
      markup = menuMarkup(entries, 6);
      break;
    case "ramp":
      heading = config.ramp ? "Ramping options" : "Camera settings";
      hints = ["MENU Back", `${frame.selected + 1} / ${entries.length} · ● Select`];
      markup = menuMarkup(entries);
      break;
    case "edit":
      heading = label(frame.key);
      hints = ["MENU Cancel", "● Set"];
      markup = editorMarkup(frame);
      break;
    case "preview":
      heading = "Exposure preview";
      hints = ["MENU Back", "● Close"];
      markup = previewMarkup();
      break;
    case "review": {
      heading = "Review take";
      const timing = adapted() ? value("base") + " → " + value("night") : value("base");
      const count = model.frameCount(config);
      const error = model.validate(config);
      forecast = error ? null : model.forecastTake(config, scene.id, forecast);
      let clocks = "";
      if (forecast?.duration) {
        const duration = model.hms(forecast.takeSeconds).join(":");
        clocks = `<span>First shot<time id="first-shot"></time></span>
            <span>Est. finish<time id="take-finish"></time></span>
            <span class="review-duration">Est. duration<strong id="take-duration">${duration}</strong></span>`;
      }
      markup = `<dl class="review-info"><dt>${value("ramp")}</dt><dd>${timing}</dd>
        <dt>${count} ${count === 1 ? "frame" : "frames"}</dt><dd>${value("av")}${config.delaySeconds ? " · " + value("delaySeconds") + " delay" : ""}</dd></dl>
        ${error ? '<div class="take-warning">' + (error.startsWith("Night") ? "Night interval shorter than day" : "Write reserve too long") + "</div>"
          : forecast.duration ? '<div id="take-clock" aria-label="First shot to estimated finish">' + clocks + '</div>'
          : '<div class="take-warning">Interrupted scene · no finish time</div>'}
        ${menuMarkup(entries, 3)}`;
      break;
    }
    case "live":
      heading = run.stopping ? "Stopping" : "Time-lapse";
      hints = run.stopping || run.phase === "restoring" ? ["Finishing take", ""]
        : ["MENU Options", "● Preview"];
      markup = liveMarkup();
      break;
    case "run-menu":
      heading = "Shooting menu";
      markup = menuMarkup(entries);
      break;
    case "confirm-stop":
      heading = "Stop time-lapse?";
      hints = ["MENU Cancel", "● Select"];
      markup = `<div class="result-summary"><p>${run.raws} RAW saved</p>
        <p>${clockFrozen ? "Shooting is paused." : "Shooting continues until you confirm."}</p></div>${menuMarkup(entries, 2)}`;
      break;
    case "result":
      heading = run.phase === "complete" ? "Take complete" : run.phase === "stopped" ? "Take stopped"
        : run.phase === "unconfirmed" && !run.connected ? "Camera disconnected" : "Take ended";
      hints = ["", "● Select"];
      markup = resultMarkup(entries);
      break;
  }
  get("lcd-title").textContent = heading;
  get("lcd-state").textContent = run?.connected === false ? "OFFLINE" : status;
  if (entries && frame.type !== "view-setup") {
    const tip = entries[frame.selected].tip || menuTip(frame);
    if (tip) markup += `<div class="view-tip">${tip}</div>`;
  }
  // Avoid removing a pressed option as the live clock updates.
  if(screen.lastMarkup!==markup){
    screen.innerHTML=markup;
    screen.lastMarkup=markup;
  }
  showSchedule();
  const soft=(id,text)=>text?`<button type="button" data-key="${id}">${text}</button>`:"<span></span>";
  const nav=["view-setup","ramp"].includes(frame.type)?
    '<div class="jump"><button data-key="up" aria-label="Previous row">▲</button><button data-key="down" aria-label="Next row">▼</button></div>':"";
  const first=hints[0].startsWith("MENU")?soft("menu",hints[0]):`<span>${hints[0]}</span>`;
  const footer=get("lcd-footer"),foot=first+nav+soft("ok",hints[1]);
  if(footer.lastMarkup!==foot){
    footer.innerHTML=foot;
    footer.lastMarkup=foot;
  }
  paintLab();
}
function menuTip(frame) {
  switch (frame.type) {
    case "run-menu": return frame.selected ? "Review the stop request before ending the take." : "The camera keeps shooting while this menu is open.";
    case "confirm-stop": return frame.selected ? "Finish the current shot and restore camera settings." : "Dismiss this prompt and continue shooting.";
    case "result": return run.phase==="fault" ? run.reason : run.restored ? "Reuse these settings for another take." : "Restore the camera before starting again.";
    default: return "";
  }
}

function paintLab() {
  sceneSelect.disabled = Boolean(isLive() || run?.phase === "unconfirmed");
  get("finish").disabled = !isLive() || current().type==="confirm-stop";
  get("clock").disabled = get("step").disabled = get("finish").disabled || run.stopping || run.phase==="restoring";
  get("clock").textContent = clockFrozen ? "Resume clock" : "Freeze time";
  if (parent === window || frameElement?.hidden) return;
  const monitor = parent.document.getElementById("monitor");
  const av=current().key==="av"?current().draft:config.av;
  const fraction=run ? Math.min(1,run.raws/Math.max(1,run.goal-1)) : 0;
  const night=scene.id==="daylight"?0:scene.id==="sunrise"?1-fraction:fraction;
  monitor.className = "";
  monitor.style.cssText = "--photo:" + photo(scene.id) + ";--night:"+night+";--brightness:"+Math.pow(2,(18-av)/6.6);
  monitor.firstElementChild.textContent = monitor.lastElementChild.textContent = "";
  parent.updateCaptions?.();
  if (parent.document.getElementById("lab")?.open) queueMicrotask(() => parent.sync?.());
}
function direction(key) {
  const horizontal = key === "left" || key === "right";
  const step = key === "left" || key === "up" ? -1 : 1;
  const frame = current();
  if (["view-setup","ramp"].includes(frame.type) && horizontal) {
    const fieldKey = rows(frame)[frame.selected].key;
    if (!fieldKey) return parent.notify?.("Press center to open the selected row");
    commit(fieldKey, stepValue(fieldKey, config[fieldKey], fieldKey === "frameCount" ? step * 100 : step));
    get("announce").textContent = label(fieldKey) + " " + value(fieldKey);
    return render();
  }
  if (frame.type === "edit" && frame.key === "delaySeconds" && horizontal) {
    frame.unit = wrap(frame.unit + step, delayUnits.length);
    get("announce").textContent = delayUnits[frame.unit].label;
    return render();
  }
  if (frame.type === "edit" && (frame.key === "frameCount" || frame.key === "delaySeconds")) {
    return move(horizontal ? step * 100 : -step);
  }
  move(step);
}
function turn(steps) { move(steps); }
function move(steps) {
  const frame = current();
  if (frame.type === "live" && !run.stopping && run.phase !== "restoring") return cycleDisplay(steps);
  if (frame.type === "edit") {
    if (frame.key === "delaySeconds") {
      const { scale, count } = delayUnits[frame.unit];
      const old = Math.floor(frame.draft / scale) % count;
      frame.draft += (wrap(old + steps, count) - old) * scale;
    } else frame.draft = stepValue(frame.key, frame.draft, steps);
    get("announce").textContent = label(frame.key) + " " + value(frame.key, frame.draft);
  } else {
    const entries = rows(frame);
    if (frame.type==="preview") return parent.notify?.("Press center or MENU to close preview");
    if (!entries?.length) return;
    if (entries.length===1) return parent.notify?.(entries[0].title+" · Press center");
    frame.selected = ((frame.selected + steps) % entries.length + entries.length) % entries.length;
    get("announce").textContent = entries[frame.selected].title + " " + entries[frame.selected].detail;
  }
  render();
}
function select() {
  const frame = current();
  if (frame.type === "edit") {
    commit(frame.key, frame.draft);
    return back();
  }
  if (frame.type === "preview") return back();
  if (frame.type === "live") {
    if (run.stopping || run.phase === "restoring") return;
    return cycleDisplay(1);
  }
  rows(frame)?.[frame.selected]?.action?.();
}
function menu() {
  if (current().type === "live" && !run.stopping && run.phase !== "restoring") return push("run-menu");
  back();
}
function hold() {
  if (current().type === "live" || current().type === "run-menu") return startStopPrompt();
  back();
}
function phaseChanged() {
  if (run.stopping || run.phase==="restoring") clockFrozen=false;
  if (run.ended) {
    path = [screenState("result")];
    get("announce").textContent = `${run.raws} RAW saved. ${run.restored ? "Settings restored." : "Restore unconfirmed."}`;
    clockFrozen = false;
  } else if (run.phase === "restoring" && current().type !== "live") {
    path = [screenState("live")];
  }
  render();
}
function tick(now) {
  const dt = Math.min(100, now - lastFrame);
  if (window.panel && !panel.enabled) return requestAnimationFrame(tick);
  const ms = dt * Number(speedSelect.value);
  lastFrame = now;
  if (isLive() && !clockFrozen) {
    const previous = run.phase;
    const previousCount = run.raws;
    run.act(ms);
    if (run.phase !== previous || run.raws !== previousCount) {
      phaseChanged();
      lastPaint = now;
    } else if (now - lastPaint > 100) {
      render();
      lastPaint = now;
    }
  }
  requestAnimationFrame(tick);
}
screen.addEventListener("pointerdown", event => {
  if (event.target.closest("[data-index], [data-step], [data-unit], [data-pm-index], [data-pm-turn]")) event.preventDefault();
});
function softKey(id){
  if(parent!==window && parent.press)return parent.press(id);
  key(id);
}
screen.addEventListener("click", event => {
  if (current().type==="live" || event.target.closest('[data-key="ok"], .live-pane, .notice-pane'))return softKey("ok");
  const dial = event.target.closest("[data-unit]");
  if (dial) {
    current().unit = Number(dial.dataset.unit);
    const delta = event.target.closest("[data-delta]");
    return delta ? move(Number(delta.dataset.delta)) : render();
  }
  const step = event.target.closest("[data-step]");
  if (step) return direction(Number(step.dataset.step) < 0 ? "left" : "right");
  const increment=event.target.closest("[data-delta]");
  if (increment) return move(Number(increment.dataset.delta));
  const target = event.target.closest("[data-index]");
  if (!target) return;
  current().selected = Number(target.dataset.index);
  if (target.getAttribute("aria-disabled") === "false") return softKey("ok");
});
get("lcd-footer").addEventListener("click",event=>{
  const button=event.target.closest("[data-key]");
  if(button)softKey(button.dataset.key);
});

// The original VIEW workflow shares the photographic outer controls and simulator clock.
function key(id) {
  if (["up","down","left","right"].includes(id)) return direction(id);
  switch (id) {
    case "ok": return select();
    case "menu": return menu();
    case "reset": case "hold": return hold();
    case "scene":
      if (sceneSelect.disabled) return;
      sceneSelect.selectedIndex = wrap(sceneSelect.selectedIndex + 1, sceneSelect.length);
      return changeScene();
    case "speed": if (isLive()) menu(); return;
    case "run":
      if (isLive()) return startStopPrompt();
      if (current().type === "review") select();
      return;
    case "play": case "lock": return get("clock").click();
    case "focus": return get("step").click();
  }
}
function captions() {
  const mode = current().type;
  return {
    run: mode === "review" ? "Start" : isLive() && mode!=="confirm-stop"?"Stop":"",
    menu: mode === "live" ? "Options" : mode === "view-setup" ? "" : mode==="edit"?"Cancel":"Back",
    speed: mode==="live"?"Options":mode==="run-menu"?"Back":"",
    play: isLive() && mode!=="confirm-stop" ? (clockFrozen ? "Resume" : "Pause") : ""
  };
}
get("clock").onclick = () => { clockFrozen = !clockFrozen; render(); };
get("step").onclick = () => { clockFrozen = true; run.step(); phaseChanged(); };
get("finish").onclick = () => { while (run.active) run.step(); phaseChanged(); };
sceneSelect.innerHTML = model.sceneList.map(item => `<option value="${item.id}">${item.label}</option>`).join("");
sceneSelect.value = scene.id;
sceneSelect.onchange = changeScene;
document.onkeydown = e => { if (parent !== window) parent.keyboard(e); };
lcd.addEventListener("wheel", e => {
  if (parent !== window) parent.handleScroll(e);
}, {passive:false});
window.panel = {enabled:true, key, turn, captions, fitLcd() {}, hasTake:() => false};
home();
render();
requestAnimationFrame(tick);
