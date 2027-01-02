// SPDX-License-Identifier: AGPL-3.0-only
"use strict";

// One physical shell. Keep each LCD mounted so an edit or a take survives comparison.
const editions = {
  original: { folder:"original", name:"Original" },
  current: { folder:"view2", name:"Current" },
  revised: { folder:"revised", name:"Revised" }
};
const aliases = {view:"original", view2:"current", tabs:"revised"};
const screens = new Map();
function showVersion(){
  const requested=parent.location.hash.slice(1).toLowerCase();
  const version=Object.hasOwn(editions,requested) ? requested :
    Object.hasOwn(aliases,requested) ? aliases[requested] : "revised";
  for(const d of [guide,lab,choices])if(d.open)d.close();
  if(version===edition)return;
  clearGesture();
  clearTimeout(toastTimer);
  $("toast").textContent="";
  if(edition){
    if(panel){
      if(screenFrame.contentDocument.getElementById("toggle")?.textContent.includes("Pause"))panel.key("play");
      panel.enabled=false;
    }
    screenFrame.removeAttribute("id");
    screenFrame.hidden=true;
    panel=null;
    screenFrame=screens.get(version) || document.createElement("iframe");
  }
  edition=version;
  const {folder,name}=editions[version];
  const original=version==="original";
  $("version-name").textContent=name;
  $("map-link").hash=version;
  $("wheel-help").textContent=original?"Drag around the rim or scroll over the wheel or LCD.":
    "Drag around the rim, scroll over the wheel or LCD, or tap a curved arrow to turn one click.";
  $("versions").ariaLabel="Switch version, "+name;
  for(const a of choices.querySelectorAll("a")){
    if(a.hash==="#"+version)a.setAttribute("aria-current","true");
    else a.removeAttribute("aria-current");
  }
  $("menu-help").textContent=original?"Back, cancel or open the shooting menu":version==="revised"?
    "Choose a tab with the wheel, then press center. In an editor, MENU cancels.":"Back, cancel or switch tabs";
  $("frames-help").hidden=version==="current";
  $("start-help").lastElementChild.textContent=original?
    "Select Start time-lapse at the bottom of the menu. Press center again to start.":
    version==="current"?"From Time-lapse, press MENU and choose Review & start. Press center to start.":
    "Press MENU, turn to Start and press center to open it. Press center again to start.";
  for(const id of ["record-help","review-help"])$(id).hidden=original;
  $("play-help").textContent=original?"Pause or resume time":"Pause or resume time, or review the last take";
  screenFrame.id="display";
  screenFrame.hidden=false;
  screenFrame.title="Time Lapse Overdrive LCD · "+name;
  $("settings").disabled=true;
  if(screens.has(version)){
    connect();
  }else{
    screens.set(version,screenFrame);
    screenFrame.onload=event=>{
      const frame=event.target;
      if(frame===screenFrame)connect();
      else if(frame.contentWindow.panel)frame.contentWindow.panel.enabled=false;
    };
    screenFrame.srcdoc=parent.cameraScreens[folder];
    if(!screenFrame.isConnected)stage.insertBefore(screenFrame,cam);
  }
  fit();
}
$("versions").onclick=e=>{
  if(e.detail)$("versions").blur();
  choices.showModal();
  choices.querySelector("[aria-current]").focus({preventScroll:true});
};
choices.addEventListener("click",e=>{
  const a=e.target.closest("a");
  if(!a||e.ctrlKey||e.metaKey||e.shiftKey||e.altKey)return;
  e.preventDefault();
  choices.close();
  $("versions").blur();
  if(parent.location.hash!==a.hash)parent.location.hash=a.hash;
  else showVersion();
});
parent.addEventListener("hashchange",showVersion);
showVersion();
