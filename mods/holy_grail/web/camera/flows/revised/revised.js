// SPDX-License-Identifier: AGPL-3.0-only
"use strict";
const model = Overdrive;
const $ = id => document.getElementById(id);
const lcd = $("lcd");
const scene = $("scene");
const wrap = (n, count) => (n % count + count) % count;
const clamp = (n, low, high) => Math.max(low, Math.min(high, n));
const hms = model.hms;
const interval = seconds => hms(seconds).join(":");
const fstop = av => model.fStops[av - 9];
const shutter = us => model.formatShutter(us).replace(/(1\/\d+) s$/, "$1");
const activeAperture = () => cfg.ramp && cfg.params >= 2;
const adaptive = () => cfg.ramp && cfg.cadence;
function defaults() {
  const settings=model.config(scene.value);
  return {...settings, frameCount:model.frameCount(settings), av:18, minAv:9, maxAv:21, params:0, delaySeconds:0};
}
scene.innerHTML = model.sceneList.map(s => `<option value="${s.id}">${s.label}</option>`).join("");
scene.value = "sunset";
let cfg = defaults();
let run = null, forecast = null, frozen = false, preview = false;
let stack = [{id:"camera", index:0}];
const here = () => stack.at(-1);
let playing=false,takeNumber=0;
const takes=[];
function showFrames(){
  tabOrigin=null;
  const take=takes[0];
  if(!take?.reviewSamples.length)return;
  playing=false;
  push("playback",{take,index:take.cursor});
}
function scrub(index){
  if(here().id!=="playback")return;
  const f=here();
  f.take.cursor=f.index=clamp(index,0,f.take.reviewSamples.length-1);
  const current=f.take.reviewSamples[f.index];
  if(f.take.reviewSamples.length===1)return;
  $("position").textContent=(f.index+1)+" / "+f.take.reviewSamples.length;
  $("scrub").value=f.index+1;
  $("readout").innerHTML=exposure(current);
  $("playback").style.cssText=lightStyle(f.take,f.index);
  const monitor=parent.document.getElementById("monitor");
  if(monitor){
    monitor.style.cssText=lightStyle(f.take,f.index);
    monitor.firstElementChild.textContent=$("position").textContent;
    traceExposure(monitor,f.take,f.index);
  }
  $("toggle").textContent=playing?"● Pause":"● Play";
  if(parent!==window)parent.updateCaptions?.();
}
// The compact body monitor shows the exposure trajectory while the large screen shows the image.
function traceExposure(monitor,take,index){
  const samples=take.reviewSamples;
  const svg=monitor.querySelector("svg");
  if(!svg)return;
  monitor.firstElementChild.textContent="Exposure";
  const data=samples[index];
  if(data && !take.c.ramp){
    svg.style.visibility="hidden";
    monitor.firstElementChild.textContent="Fixed exposure";
    monitor.lastElementChild.textContent=take.reviewSamples[0].aperture;
    return;
  }
  monitor.lastElementChild.textContent=data?(data.ev-samples[0].ev>0?"+":"")+(data.ev-samples[0].ev).toFixed(1)+" EV":"First shot";
  svg.style.visibility=data?"visible":"hidden";
  if(!data)return;
  const path=svg.querySelector("polyline");
  const x=i=>12+656*i/Math.max(1,samples.length-1);
  const y=sample=>124-7*(sample.ev-samples[0].ev);
  if(svg.dataset.count!==String(samples.length)||svg.take!==take){
    svg.take=take;
    svg.dataset.count=samples.length;
    path.setAttribute("points",samples.map((s,i)=>x(i)+","+y(s)).join(" "));
  }
  const marker=svg.querySelector("circle");
  marker.setAttribute("cx",x(index));
  marker.setAttribute("cy",y(data));
}
let lastPlaybackFrame=0;
function togglePlay(){
  if(here().id!=="playback")return;
  const f=here();
  if(f.take.reviewSamples.length===1)return back();
  playing=!playing;
  lastPlaybackFrame=performance.now();
  scrub(playing && f.index===f.take.reviewSamples.length-1 ? 0 : f.index);
}
setInterval(()=>{
  const f=here();
  if(!window.panel.enabled||!playing||f.id!=="playback")return;
  // Give very short interrupted takes enough time to see a replay.
  const frames=f.take.reviewSamples.length;
  const now=performance.now();
  if(frames<20 && now-lastPlaybackFrame<Math.min(500,800/(frames-1)))return;
  lastPlaybackFrame=now;
  if(f.index+2>=f.take.reviewSamples.length)playing=false;
  scrub(f.index+1);
},1000/24);
// One aperture step is 1/3 EV. Approximate display gamma, keeping labels unfiltered.
function exposureStyle(av){
  return "--brightness:"+Math.pow(2,(18-av)/6.6).toFixed(3)+";";
}
function lightStyle(take,index){
  const p=clamp(index/Math.max(1,take.goal-1),0,1);
  const dark=take.scene==="sunrise"?1-p:take.scene==="daylight"?0:p;
  const opening=take.c?.av??cfg.av;
  const missing=take.scene==="delay"&&take.reviewSamples?.[index]?.held;
  return exposureStyle(opening)+"--photo:"+photo(take.scene)+";--night:"+dark.toFixed(3)+";--missing:"+(missing?1:0)+";";
}
const values = {
  ramp:["Fixed Exposure", "Auto Ramping"], cadence:["Fixed Length","Auto Variable"],
  base:model.menu[1][2], night:model.menu[2][2], iso:model.menu[4][2],
  compensation:model.menu[5][2].map(n => n.replace("-", "−")), protect:model.menu[6][2],
  reserve:model.menu[7][2], shutter:model.menu[8][2],
  params:["Shutter + ISO", "Shutter + ISO (Balanced)", "Shutter + Aperture + ISO", "S + A + ISO (Balanced)"]
};
const titles = {
  ramp:"Time-lapse Mode", cadence:"Interval Mode", base:"Interval", night:"Night Interval",
  frameCount:"Frames", delaySeconds:"Start Delay", iso:"Max. ISO", shutter:"Max. Shutter",
  compensation:"Night Target", protect:"Highlight Guard", reserve:"Write Reserve",
  params:"Ramp Params", minAv:"Min. Aperture", maxAv:"Max. Aperture", av:"Aperture"
};
function label(key) {
  if (key==="base" && adaptive()) return "Day Interval";
  if (key==="av") return activeAperture() ? "Start Aperture" : "Fixed Aperture";
  return titles[key];
}
function value(key,n=cfg[key]) {
  if (key==="frameCount") return String(n);
  if (key==="delaySeconds") return n ? interval(n) : "Off";
  if (["av","minAv","maxAv"].includes(key)) return fstop(n);
  return values[key][n];
}
function tip(key,n) {
  switch(key) {
    case "ramp": return n ? "Follow changes in light by adjusting exposure between shots." : "Keep shutter speed, aperture and ISO the same for every shot.";
    case "cadence": return n ? "Gradually change the interval between day and night as the light changes." : "Keep the same time between shots, even as the light changes.";
    case "base": return adaptive() ? "Time between the start of each shot in daylight. Sets the shortest interval." : "Time from the start of one shot to the start of the next.";
    case "night": return "Longest gap between shots as the scene darkens. Allows longer exposures.";
    case "params": return [
      "Change shutter speed first, then ISO. Aperture stays fixed.",
      "Balanced. Alternate shutter speed and ISO when possible. Aperture stays fixed.",
      "As light fades, slow the shutter, then open the aperture, then raise ISO.",
      "Balanced. Share changes across shutter speed, aperture and ISO, avoiding repeats."
    ][n];
    case "av": return activeAperture() ? "Aperture for the first shot. Later shots can use the full ramp range." : "Keep depth of field constant across shots.";
    case "minAv": return "Smallest f-number the ramp can use. This is the widest opening.";
    case "maxAv": return "Largest f-number the ramp can use. This is the narrowest opening.";
    case "iso": return "Highest ISO allowed as light fades. A lower limit can reduce noise.";
    case "shutter": return "Longest exposure allowed. Each shot must still leave time to save the file.";
    case "compensation": return "Set how much darker night should look than day. Zero keeps the same brightness.";
    case "protect": return n ? "Reduce exposure when bright areas start clipping." : "Allow bright areas to clip without correcting the exposure.";
    case "reserve": return "Time kept free between exposures for saving and metering.";
  }
}

// Each tab remembers the selected field, even when a mode hides other rows.
const tabs = [
  {id:"camera", title:"Camera Settings", short:"Camera", icon:"camera"},
  {id:"timing", title:"Time Settings", short:"Time", icon:"timer"},
  {id:"preview", title:"Exposure Preview", short:"Preview", icon:"preview"},
  {id:"review", title:"Start", short:"Start", icon:"start"}
];
const positions={};
const settingsTab=id=>tabs.some(tab=>tab.id===id);
let tabOrigin=null, beforeStart="camera";
const tabIndex=()=>tabs.findIndex(t=>t.id===here().id);
function fields(id){
  if(id==="camera")return [
    "ramp", ...(cfg.ramp?["params"]:[]), "av",
    ...(activeAperture()?["minAv","maxAv"]:[]),
    ...(cfg.ramp?["iso","shutter","compensation","protect"]:[])
  ];
  if(id==="timing")return [
    ...(cfg.ramp?["cadence"]:[]),"base",...(adaptive()?["night"]:[]),
    "frameCount","delaySeconds","reserve"
  ];
  return [];
}
function change(key,n,step){
  if(key==="frameCount")return clamp(n+step,1,model.maxFrames);
  if(key==="delaySeconds")return clamp(n+step,0,359999);
  if(["av","minAv","maxAv"].includes(key)){
    const low=key==="maxAv" || (key==="av" && activeAperture()) ? cfg.minAv : 9;
    const high=key==="minAv" || (key==="av" && activeAperture()) ? cfg.maxAv : 27;
    return low+wrap(n-low+step,high-low+1);
  }
  return wrap(n+step,values[key].length);
}
function set(key,n){
  cfg[key]=n;
  if(activeAperture())cfg.av=clamp(cfg.av,cfg.minAv,cfg.maxAv);
}
function push(id,extra={}){
  stack.push({id,index:0,...extra});
  render();
}
function remember(){
  const f=here();
  const key=fields(f.id)[f.index];
  if(key)positions[f.id]=key;
}
function goTab(id,browse=false){
  remember();
  if(id==="review"&&here().id!=="review"&&tabOrigin!=="review")beforeStart=tabOrigin || here().id;
  if(!browse)tabOrigin=null;
  const index=Math.max(0,fields(id).indexOf(positions[id]));
  stack=[{id,index}];
  render();
}
function home(){
  tabOrigin=null;
  stack=[{id:"camera",index:0}];
  render();
}
function back(){
  const f=here();
  if(f.id==="playback")playing=false;
  if(stack.length>1)stack.pop();
  else if(f.id==="live"&&!run.stopping&&run.phase!=="restoring")return push("stop");
  else if(f.id==="result"&&run.restored)return newTake();
  else if(tabOrigin)return goTab(tabOrigin);
  else if(settingsTab(f.id))tabOrigin=f.id;
  render();
}
function edit(key){
  push("edit",{key,draft:cfg[key],unit:2});
}
function rows(id){
  switch(id){
    case "camera": case "timing":
      return fields(id).map(key=>({key,name:label(key),value:value(key),action:()=>edit(key)}));
    case "review":
      return [model.validate(cfg)?{name:"Check Time Settings",action:fixTiming}:{name:"Start Time-lapse",action:start}];
    case "stop": return [
      {name:(frozen?"Resume":"Continue")+(run.phase==="delay"?" Countdown":" Shooting"),action:()=>{frozen=false;back()}},
      {name:"Stop Time-lapse",action:()=>{stack.pop(); frozen=false; run.stop(); render()}}
    ];
    case "result": return run.restored ? [
      ...(run.reviewSamples.length?[{name:"Review Frames",action:showFrames}]:[]),
      {name:"New Take",action:newTake}
    ] : [{name:run.connected?"Retry Restore":"Reconnect",action:recover}];
    default: return [];
  }
}

// Directional presses are distinct from wheel turns. In the count editor
// Right/Left add or subtract 100, Up/Down change one, clockwise adds one.
function move(step,axis="wheel"){
  const f=here();
  const horizontal=axis==="horizontal";
  if(tabOrigin){
    if(axis!=="vertical")return goTab(tabs[wrap(tabIndex()+step,tabs.length)].id,true);
    // The d-pad enters the highlighted page without editing or starting it.
    tabOrigin=null;
    f.index=step<0?Math.max(0,fields(f.id).length-1):0;
    return render();
  }
  if(f.id==="edit"){
    const delta=axis==="vertical"?-step:step;
    if(f.key==="delaySeconds"){
      if(horizontal)f.unit=wrap(f.unit+step,3);
      else{
        const parts=hms(f.draft).map(Number);
        parts[f.unit]=wrap(parts[f.unit]+delta,f.unit===0?100:60);
        f.draft=parts[0]*3600+parts[1]*60+parts[2];
      }
    }else if(f.key==="frameCount"){
      f.draft=change(f.key,f.draft,horizontal?step*100:delta);
    }else f.draft=change(f.key,f.draft,step);
  }else if(f.id==="review"){
    // A single Start action has no adjacent row. Return to tab navigation
    // without ever firing Start through a directional press or wheel turn.
    tabOrigin=f.id;
    if(axis!=="vertical")return goTab(tabs[wrap(tabIndex()+step,tabs.length)].id,true);
  }else if(f.id==="preview")set("av",change("av",cfg.av,step));
  else if(f.id==="playback")return stepFrame(step);
  else if(f.id==="live")preview=!preview;
  else{
    const list=rows(f.id),key=list[f.index]?.key;
    if(horizontal&&key)set(key,change(key,cfg[key],step*(key==="frameCount"?100:1)));
    else if(list.length===1)return parent.notify?.(list[0].name+" · Press center");
    else if(list.length)f.index=wrap(f.index+step,list.length);
  }
  render();
}
function select(){
  const f=here();
  if(tabOrigin){tabOrigin=null;return render()}
  if(f.id==="edit"){
    if(f.key==="frameCount" && !validCount())return;
    set(f.key,f.draft);
    return back();
  }
  if(f.id==="preview")return edit("av");
  if(f.id==="playback")return togglePlay();
  if(f.id==="live")return move(1);
  rows(f.id)[f.index]?.action?.();
}
function fixTiming(){
  positions.timing=model.validate(cfg).startsWith("Night")?"night":"reserve";
  goTab("timing");
}
function key(id){
  if(here().id==="stop" && ["speed","run","focus","scene","lock","play"].includes(id))return;
  switch(id){
    case "up": case "down": return move(id==="up"?-1:1,"vertical");
    case "left": case "right": return move(id==="left"?-1:1,"horizontal");
    case "ok": return select();
    case "reset":
      if(!tabOrigin && settingsTab(here().id)){
        if(here().id==="camera" && here().index===0)return parent.notify?.("Already at Camera Settings");
        if(here().id==="camera")return home();
        return goTab(here().id==="review"?beforeStart:"camera");
      }
      return back();
    case "hold": case "menu": return back();
    case "scene":
      if (!scene.disabled) {
        scene.selectedIndex=wrap(scene.selectedIndex+1,scene.length);
        scene.onchange();
      }
      return;
    case "focus": return $("step").click();
    case "play":
      if (here().id==="playback")return togglePlay();
      if (!run?.active && run?.phase!=="unconfirmed")return showFrames();
      return $("clock").click();
    case "lock": return $("clock").click();
    case "home": case "end": case "pageup": case "pagedown":
      if(here().id==="playback"){
        playing=false;
        return scrub(id==="home"?0:id==="end"?Infinity:here().index+(id==="pageup"?-24:24));
      }
      return;
    case "speed":
      if(here().id==="playback"&&takes.length>1){
        playing=false;
        const take=takes[wrap(takes.indexOf(here().take)+1,takes.length)];
        Object.assign(here(),{take,index:take.cursor});
        return render();
      }
      return;
    case "run":
      if (here().id==="live") return back();
      if(here().id==="review"){
        if(model.validate(cfg))return fixTiming();
        return start();
      }
      if(settingsTab(here().id))return goTab("review");
  }
}

function tabBar(){
  const buttons=tabs.map((t,i)=>{
    const active=t.id===here().id;
    return `<button data-tab="${i}" aria-label="${t.title}" aria-pressed="${active}" class="tab${active?" current":""}">
      <svg aria-hidden="true"><use href="#${t.icon}"/></svg>${t.short}</button>`;
  });
  return `<nav class="tabs${tabOrigin?" choosing":""}" aria-label="Camera tabs">${buttons.join("")}</nav>`;
}

function tabFooter(hint){
  if(tabOrigin)return footer(okButton("Open"),turns,menuButton("Cancel"));
  return footer(hint,turns,menuButton("Tabs"));
}
function fitLcd(){
  const compact=!!frameElement && frameElement.getBoundingClientRect().width<445;
  const changed=compact!==document.body.classList.contains("compact");
  document.body.classList.toggle("compact",compact);
  if(changed && fields(here().id).length)render();
}
function listMarkup(entries){
  const f=here();
  return '<div class="list" role="listbox">'+entries.map((item,i)=>{
    const on=i===f.index&&!tabOrigin;
    return `<button role="option" aria-selected="${on}" class="row ${on?"selected":""}" data-index="${i}" ${item.action?"":"disabled"}>
      <span>${item.name}</span><span class="val">${item.value||""}</span></button>`;
  }).join("")+'</div>';
}
function menuMarkup(){
  const f=here(),entries=rows(f.id);
  f.index=clamp(f.index,0,entries.length-1);
  const title=tabs[tabIndex()].title;
  const label=["Daylight","Sunset","Sunrise","Clouds","Slow card","Disconnect"][scene.selectedIndex];
  return tabBar()+`<div class="section-title"><span>${title}</span><small>${label}</small></div>`+
    listMarkup(entries)+tabFooter(okButton("Edit"));
}
function keepVisible(){
  const list=lcd.querySelector(".section-title+.list");
  if(!list)return;
  const row=list.children[here().index];
  if(!row)return;
  const height=row.getBoundingClientRect().height;
  const count=Math.round(list.clientHeight/height);
  list.scrollTop=Math.max(0,here().index-count+1)*height;
  if(list.scrollHeight>list.clientHeight+1){
    const bar=document.createElement("div");
    bar.className="track";
    const full=list.clientHeight;
    bar.style.height=full+"px";
    bar.style.top=list.offsetTop+"px";
    bar.style.setProperty("--length",full*full/list.scrollHeight+"px");
    const scroll=()=>bar.style.setProperty("--offset",list.scrollTop*full/list.scrollHeight+"px");
    scroll();
    list.onscroll=scroll;
    lcd.append(bar);
  }
}
function validCount(){
  const input=$("count");
  if(!input)return true;
  const ok=/^[0-9]{1,4}$/.test(input.value)&&Number(input.value)>=1;
  input.setAttribute("aria-invalid",String(!ok));
  $("count-error").hidden=ok;
  if(ok)here().draft=Number(input.value);
  for(const button of lcd.querySelectorAll(".count-step")){
    const n=here().draft;
    button.disabled=change("frameCount",n,Number(button.dataset.change))===n;
  }
  return ok;
}
function editorMarkup(){
  const {key,draft,unit}=here();
  const title=`<div class="editor-title">${label(key)}</div>`;
  const end=footer(okButton("Set"),turns,menuButton("Cancel"));
  if(key==="frameCount"){
    const adjust=step=>`<button class="count-step" data-change="${step}" ${change(key,draft,step)===draft?"disabled":""}
        aria-label="${step>0?"Add":"Subtract"} ${Math.abs(step)} ${Math.abs(step)===1?"frame":"frames"}">${step>0?"+":"−"}${Math.abs(step)}</button>`;
    return title+`<div class="count-editor">
      <div class="count-line">${adjust(-100)}${adjust(-1)}<input id="count" class="value" type="text" aria-label="Number of frames" maxlength="4" inputmode="numeric" autocomplete="off" value="${draft}">${adjust(1)}${adjust(100)}</div>
      <div id="count-error" role="alert" hidden>Enter 1 to 9999 frames</div>
      <div class="count-hint"><span>◀ ▶ &nbsp;±100 frames</span><span>Wheel &nbsp;±1 frame</span></div>
    </div>`+end;
  }
  if(key==="delaySeconds"){
    const blocks=hms(draft).map((v,i)=>{
      const title=["Hours","Minutes","Seconds"][i];
      return `<div class="dial ${unit===i?"active":""}">
        <button data-unit="${i}" data-change="1" aria-label="Increase ${title.toLowerCase()}">▴</button>
        <button data-unit="${i}" aria-pressed="${i===unit}" class="unit">${v}<small>${title}</small></button>
        <button data-unit="${i}" data-change="-1" aria-label="Decrease ${title.toLowerCase()}">▾</button>
      </div>`;
    });
    return title+`<div class="editor delay"><div class="units">${blocks.join("<span>:</span>")}</div><div id="start-clock" class="tip"></div></div>`+end;
  }
  const arrow=step=>`<button aria-label="${step>0?"Next value":"Previous value"}" data-change="${step}" ${change(key,draft,step)===draft?"disabled":""}>${step<0?"‹":"›"}</button>`;
  return title+`<div class="editor"><div class="value-box selected ${key==="params"?"long":""}">${arrow(-1)}<button data-key="ok" title="Set">${value(key,draft)}</button>${arrow(1)}</div>
    <p class="tip">${tip(key,draft)}</p></div>`+end;
}
function exposure(m){
  return `<div class="exposure"><span>${shutter(m.shutter)}</span><span>${m.aperture.replace("f/","F")}</span><span>ISO ${m.iso}</span></div>`;
}
function previewMarkup(){
  const error=model.validate(cfg);
  const opening=error?null:new model.Run(cfg,scene.value).plan;
  const mode=cfg.ramp?value("params"):"Fixed Exposure";
  return tabBar()+`<div class="shot" style="${lightStyle({scene:scene.value,goal:1},0)}">
    <div class="pair"><span>Opening frame</span><span>${mode}</span></div>
    ${error?`<div class="error">${error}</div>`:exposure(opening)}
    </div>`+tabFooter(okButton("Aperture"));
}
function updateClock(){
  const now=Date.now();
  if($("first-shot")){
    const [first,last]=model.reviewTimes(forecast,now);
    $("first-shot").textContent=first;
    $("take-finish").textContent=last;
  }
  if($("start-clock"))$("start-clock").textContent="First shot  "+model.clockAt(now,here().draft);
}
function reviewMarkup(){
  const error=model.validate(cfg);
  forecast=error?null:model.forecastTake(cfg,scene.value,forecast);
  const period=adaptive()?`Day ${value("base")} · Night ${value("night")}`:value("base")+" interval";
  const count=model.frameCount(cfg);
  const mode=cfg.ramp?["Shutter + ISO","S + ISO · Balanced","Shutter + Aperture + ISO","S + A + ISO · Balanced"][cfg.params]:"Fixed Exposure";
  const guard=cfg.protect?"Guard on":"Guard off";
  const limits=activeAperture()?`${value("minAv")} – ${value("maxAv")}`:"Fixed aperture";
  const clocks=forecast?.duration?
    `<div class="pair"><span>First shot${cfg.delaySeconds?" (+"+interval(cfg.delaySeconds)+")":""}</span><time id="first-shot"></time></div>
     <div class="pair"><span>Est. finish</span><time id="take-finish"></time></div>
     <div class="pair duration"><span>Est. duration</span><span id="take-duration">${interval(forecast.takeSeconds)}</span></div>`:
    `<div class="error">${error||"Interrupted scene · no finish time"}</div>`;
  return tabBar()+`<div class="plan">
    <div class="pair"><span>${count} ${count===1?"frame":"frames"}</span><span>${period}</span></div>
    <div class="pair"><span>${mode}</span><span>${value("av")}</span></div>
    ${cfg.ramp?`<div class="pair limits"><span>${limits}</span><span>ISO ≤ ${value("iso")} · ${guard}</span></div>`:""}
    ${clocks}</div>`+
    (error?'<button class="fix" data-fix>Check Time Settings</button>':listMarkup(rows("review")))+
    tabFooter(okButton(error?"Fix":"Confirm"));
}
const phaseNames={delay:"Start delay",waiting:"Waiting",applying:"Setting exposure",exposing:"Exposing",saving:"Saving RAW",metering:"Metering",draining:"Finishing shot",restoring:"Restoring"};
function liveExposure(m){
  return `<div class="readings"><span>${shutter(m.shutter)}</span><span>${m.aperture.replace("f/","F")}</span><span>ISO ${m.iso}</span></div>`;
}
function liveMarkup(){
  const m=["waiting","delay","applying"].includes(run.phase)?run.plan:run.camera;
  const status=frozen?"Paused":phaseNames[run.phase];
  const frames=`${run.raws} / ${run.goal}`;
  const top=`<div class="pair"><span><span class="rec">●</span> ${status}</span><span>${frames}</span></div>`;
  const finalizing=run.stopping||run.phase==="restoring";
  const resume=`<button data-key="play"><kbd>▷</kbd> ${frozen?"Resume":"Pause"}</button>`;
  const bottom=finalizing?'<footer><span class="restoring">Finishing take…</span></footer>':footer(okButton("Display"),resume,'<button data-key="menu"><kbd>MENU</kbd> Stop</button>');
  if(preview&&!run.warning)return `<div class="shot" style="${lightStyle(run,run.raws)}">${top}${liveExposure(m)}</div>`+bottom;
  const light=run.warning?"Preview missing":run.limited?"Exposure limit":run.protection>.1?"Highlight guard":run.trend;
  const next=run.next===null?"—":run.phase==="delay"?interval(Math.ceil(run.next/1000)):model.formatTime(run.next,true);
  return `<div class="live">${top}
    <div class="pair"><div><small>${run.phase==="delay"?"STARTS IN":"NEXT SHOT"}</small><strong>${next}</strong></div>
    <div><small>INTERVAL</small><strong>${model.formatTime(run.interval,true)}</strong></div></div>
    <progress value="${run.raws}" max="${run.goal}"></progress>${exposure(m)}
    <div class="pair subtle"><span>${model.formatTime(run.now)} elapsed</span><span>${light}</span></div></div>`+bottom;
}
function resultMarkup(){
  const samples=run.reviewSamples;
  const heading=run.phase==="complete"?"Take complete":run.phase==="stopped"?"Take stopped":"Take interrupted";
  const reading=(label,s)=>`<div class="pair"><span>${label}</span><span>${shutter(s.shutter)} · ${s.aperture} · ISO ${s.iso}</span></div>`;
  const duration=run.phase==="complete"?"Duration "+interval(run.takeSeconds):"Elapsed "+interval(Math.ceil(run.now/1000));
  const fault=run.phase==="fault"||run.phase==="unconfirmed";
  return `<div class="editor-title">${heading} · #${run.number}</div><div class="summary outcome">
    <div class="pair"><b>${run.raws} / ${run.goal} RAW saved</b><span>${duration}</span></div>
    ${fault?`<div class="error">${run.reason}</div>`:samples.length?reading("First",samples[0])+(samples.length>1?reading("Last",samples.at(-1)):""):""}
    <div class="restore">${run.restored?"Original settings restored":"Restore unconfirmed"}</div></div>`+
     listMarkup(rows("result"))+footer(okButton("Select"),rows("result").length>1?turns:"",run.restored?menuButton("New take"):"");
}
function savedStatus(){
  const state=frozen?"Paused":run.phase==="delay"?"Start delay":"Shooting";
  return state+" · "+run.raws+" RAW saved";
}
function captions(){
  const f=here();
  const labels={menu:"Back",speed:"",run:"",play:takes.length?"Playback":""};
  if(f.id==="stop")return {menu:"Cancel",speed:"",run:"",play:""};
  if(f.id==="live"){
    if(run.stopping||run.phase==="restoring")return {menu:"",speed:"",run:"",play:""};
    return {menu:"Stop",speed:"",run:"Stop",play:frozen?"Resume":"Pause"};
  }
  if(f.id==="result")labels.menu=run.restored?"New take":"";
  if(f.id==="playback"){
    labels.speed=takes.length>1?"Switch take":"";
    labels.play=f.take.reviewSamples.length===1?"Back":playing?"Pause":"Play";
  }else if(settingsTab(f.id)){
    labels.menu=tabOrigin?"Cancel":"Tabs";
    labels.run=f.id==="review"?(model.validate(cfg)?"Fix time":"Start"):"Review";
  }else if(f.id==="edit")labels.menu="Cancel";
  return labels;
}
function markup(){
  switch(here().id){
    case "edit": return editorMarkup();
    case "preview": return previewMarkup();
    case "review": return reviewMarkup();
    case "live": return liveMarkup();
    case "stop": return '<div class="editor-title">Stop time-lapse?</div><div class="summary" id="saved">'+savedStatus()+"</div>"+listMarkup(rows("stop"))+footer(okButton("Select"),turns,menuButton("Cancel"));
    case "result": return resultMarkup();
    case "playback": {
      const {index:i,take}=here();
      const n=take.reviewSamples.length;
      const label=(take.number===takeNumber?"Take ":"Earlier take ")+take.number;
      const switcher=takes.length>1?fnButton("Switch take"):"";
      if(n===1)return `<div class="shot" id="playback" style="${lightStyle(take,i)}">
        <div class="pair"><span>${label}</span><span>1 / 1</span></div>
        ${exposure(take.reviewSamples[0])}</div>`+footer(okButton("Back"),switcher,"");
      return `<div class="shot" id="playback" style="${lightStyle(take,i)}">
        <div class="pair">${switcher?'<button data-key="speed" aria-label="Switch take"><kbd>Fn</kbd> '+label+' ›</button>':'<span>'+label+'</span>'}<span id="position">${i+1} / ${n}</span></div>
        <div><span id="readout">${exposure(take.reviewSamples[i])}</span>
        <input id="scrub" aria-label="Review frame" type="range" value="${i+1}" min="1" max="${n}"></div></div>`+footer('<button id="toggle" data-key="ok">● Play</button>');
    }
    default: return menuMarkup();
  }
}
function render(){
  const finishing=here().id==="live" && (run.stopping||run.phase==="restoring");
  if(finishing) frozen=false;
  const footerMode=finishing?"finishing":frozen?"paused":"normal";
  const keepFooter=here().id==="live"&&lcd.dataset.screen==="live"&&lcd.dataset.footer===footerMode;
  lcd.dataset.footer=footerMode;
  lcd.dataset.screen=here().id;
  lcd.dataset.phase=run?.phase||"idle";
  if(keepFooter)refreshDisplay(lcd,markup());
  else lcd.innerHTML=markup();
  if($("scrub"))$("scrub").oninput=e=>{playing=false;scrub(Number(e.target.value)-1)};
  if($("count")){
    $("count").onfocus=e=>e.target.select();
    $("count").oninput=validCount;
  }
  keepVisible();
  updateClock();
  if(parent!==window && !frameElement?.hidden){
    const take=here().take||run;
    const monitor=parent.document.getElementById("monitor");
    if(monitor){
      const draft=here().id==="edit"&&here().key==="av";
      const av=draft?here().draft:cfg.av;
      const meter=here().id==="preview";
      monitor.classList.toggle("idle",!draft && !meter && !["live","stop","playback","result"].includes(here().id));
      monitor.classList.toggle("meter",meter);
      monitor.classList.toggle("graph",here().id==="playback" || (here().id==="live" && (preview || run.warning)));
      const style=lightStyle(take || {scene:scene.value,goal:1},here().id==="playback"?here().index:take?.raws||0);
      monitor.style.cssText=style;
      if(!take)monitor.style.setProperty("--brightness",Math.pow(2,(18-av)/6.6));
      monitor.firstElementChild.textContent="";
      monitor.lastElementChild.textContent="";
      if(meter){
        monitor.firstElementChild.textContent="Relative to f/8";
        const ev=(18-av)/3;
        monitor.style.setProperty("--stop",((ev+3)/6*100)+"%");
        monitor.lastElementChild.textContent=(ev>0?"+":"")+ev.toFixed(1)+" EV";
      }
      if(monitor.classList.contains("graph"))traceExposure(monitor,take,here().id==="playback"?here().index:take.reviewSamples.length-1);
    }
    if(parent.document.getElementById("lab")?.open)queueMicrotask(()=>parent.sync?.());
  }
  scene.disabled=!!(run?.active||run?.phase==="unconfirmed");
  $("finish").disabled=!run?.active || here().id==="stop";
  $("clock").disabled=$("step").disabled=$("finish").disabled || finishing;
  $("clock").textContent=frozen?"Resume clock":"Freeze time";
  if(parent!==window)parent.updateCaptions?.();
}

function start(){
  if (model.validate(cfg)||run?.active) return;
  remember();
  tabOrigin=null;
  run=new model.Run(cfg,scene.value);
  run.number=++takeNumber;

  stack=[{id:"live"}];
  preview=frozen=false;
  lastTick=performance.now();
  render();
}
function newTake(){
  run=null;
  home();
}
function advance(action){
  if(!run?.active)return;
  action();
  if(run.stopping||run.phase==="restoring")frozen=false;
  // Keep the stop dialog's buttons mounted while a pointer is down.
  if (here().id==="stop" && run.active && run.phase!=="restoring"){
    $("saved").textContent=savedStatus();
    const resume=lcd.querySelector('[data-index="0"] span:first-child');
    if(resume && resume.textContent.includes("Countdown") && run.phase!=="delay")
      resume.textContent=rows("stop")[0].name;
    $("clock").textContent=frozen?"Resume clock":"Freeze time";
    return;
  }
  if(run.ended){
    if(run.reviewSamples.length && takes[0]?.number!==run.number){
      takes.unshift({number:run.number,c:run.c,goal:run.goal,scene:run.scene,reviewSamples:run.reviewSamples,cursor:0});
    }
    stack=[{id:"result",index:0}];
    frozen=false;
  } else if(run.phase==="restoring" && here().id!=="live") stack=[{id:"live"}];
  render();
}
function recover(){
  if(!run.connected) run.reconnect();
  run.retryRestore();
  stack=[{id:"live"}];
  render();
}
function setPhoto(){
  lcd.style.setProperty("--photo", photo(scene.value));
}
scene.onchange=()=>{
  if(scene.disabled)return;
  setPhoto();
  if(settingsTab(here().id))return render();
  newTake();
};
$("clock").onclick=()=>{frozen=!frozen;render()};
$("step").onclick=()=>{frozen=true;advance(()=>run.step())};
$("finish").onclick=()=>advance(()=>{while(run.active)run.step()});
// Tab navigation and the physical wheel share a single selection. Keep the
// focused DOM node mounted so Enter, Space and the next Tab work natively.
lcd.addEventListener("focusin",e=>{
  const row=e.target.closest(".row[data-index]");
  if(!row||!row.matches(":focus-visible"))return;
  tabOrigin=null;
  here().index=Number(row.dataset.index);
  for(const item of lcd.querySelectorAll(".row")){
    item.classList.toggle("selected",item===row);
    item.setAttribute("aria-selected",String(item===row));
  }
});
bindLcd(lcd,d=>{
  if(d.tab!==undefined)return goTab(tabs[Number(d.tab)].id);
  if(d.fix!==undefined)return fixTiming();
  if(d.unit!==undefined)here().unit=Number(d.unit);
  if(d.change)return move(Number(d.change));
  if(d.index!==undefined){
    tabOrigin=null;
    here().index=Number(d.index);
    return softKey("ok");
  }
  render();
});
function typeDigit(digit){
  $("count").focus();
  $("count").value=digit;
  $("count").setSelectionRange(1,1);
  validCount();
}
document.onkeydown=e=>{
  if(e.target.id==="count"&&!["Escape","Enter","ArrowUp","ArrowDown","[","]"].includes(e.key))return;
  if($("count") && /^[0-9]$/.test(e.key) && !e.ctrlKey&&!e.metaKey&&!e.altKey){
    e.preventDefault();
    return typeDigit(e.key);
  }
  if(e.target.matches(".tab:focus-visible") && ["ArrowLeft","ArrowRight"].includes(e.key)){
    e.preventDefault();
    const i=wrap(+e.target.dataset.tab+(e.key==="ArrowRight"?1:-1),tabs.length);
    lcd.querySelectorAll(".tab")[i].focus();
    return;
  }
  if(parent!==window && parent.keyboard)return parent.keyboard(e);
};
let lastTick=performance.now();
window.panel={enabled:true,fitLcd,captions,hasTake:()=>takes.length>0,key,turn:step=>move(step)};
// Seed a new embedded camera with the host's SMNU choices before shooting.
parent.parent.cameraController.onRevised(settings=>{
  const next={...cfg,...settings};
  if (run || here().id!=="camera" || model.validate(next)) return;
  cfg=next;
  render();
});
setInterval(()=>{
  const now=performance.now();
  const ms=Math.min(150,now-lastTick)*Number($("speed").value);
  lastTick=now;
  if(!window.panel.enabled)return;
  if(run?.active&&!frozen)advance(()=>run.act(ms));
},75);
setInterval(updateClock,1000);
setPhoto();
render();
