// SPDX-License-Identifier: AGPL-3.0-only
"use strict";
const $=id=>document.getElementById(id);
const cam=$("cam"),wheel=$("wheel"),choices=$("choices");
let screenFrame=$("display"),edition;
const guide=$("guide"),lab=$("lab");
let panel, lastScreen, toastTimer;
$("diagnostics").onclick=()=>{
  lab.close();
  parent.showDiagnostics();
};
function updateCaptions(){
  if(!panel)return;
  const current=screenFrame.contentDocument.getElementById("lcd").dataset.screen;
  if(lastScreen!==current){
    lastScreen=current;
    clearTimeout(toastTimer);
    $("toast").textContent="";
  }
  const names={menu:"MENU",speed:"Fn",play:"Playback",run:"Record"};
  for(const [id,caption] of Object.entries(panel.captions())){
    const button=$(id);
    if(!button||button.dataset.caption===caption)continue;
    button.dataset.caption=caption;
    button.title=button.ariaLabel=caption && caption!==names[id] ? names[id]+" · "+caption : names[id];
  }
}
const confirming=screen=>screen==="stop"||screen==="confirm-stop";
function sync(){
  if(!panel) return;
  const pending=confirming(screenFrame.contentDocument.getElementById("lcd").dataset.screen);
  $("condition").textContent=pending?"Confirm or cancel Stop on the camera before finishing the take.":edition==="original"?"Changing scenes resets the original menu to its defaults.":"Scene changes keep your exposure and timing settings.";
  for(const id of ["scene","speed","clock","step","finish"]){
    const input=screenFrame.contentDocument.getElementById(id), out=$("sim-"+id);
    out.disabled=input.disabled;
    if(out.tagName==="SELECT")out.value=input.value;
    if(id==="clock")out.textContent=input.textContent;
  }
}
function connect(){
  panel=screenFrame.contentWindow.panel;
  if(!panel)return;
  panel.enabled=true;
  $("settings").disabled=false;
  panel.fitLcd();
  screenFrame.contentWindow.render();
  // Mirror soft keys on the photographed controls, without dispatching a
  // second action. The frame keeps its own touch, pointer and keyboard events.
  const doc=screenFrame.contentDocument;
  doc.addEventListener("click",mirrorButton,true);
  updateCaptions();
  for(const id of ["scene","speed"]){
    const input=screenFrame.contentDocument.getElementById(id), out=$("sim-"+id);
    out.innerHTML=input.innerHTML;
    out.onchange=()=>{input.value=out.value;input.dispatchEvent(new Event("change"));sync()};
  }
  for(const id of ["clock","step","finish"]){
    $("sim-"+id).onclick=()=>{screenFrame.contentDocument.getElementById(id).click();sync();lab.close();$("settings").blur()};
  }
  sync();
}
function mirrorButton(e){
  const button=e.target.closest("button");
  if(!button||button.disabled||!button.closest("#lcd"))return;
  if(e.detail && !reduced.matches){
    const r=screenFrame.getBoundingClientRect();
    const touch=document.createElement("span");
    touch.className="tap";
    touch.style.left=r.left+e.clientX*r.width/screenFrame.clientWidth+"px";
    touch.style.top=r.top+e.clientY*r.height/screenFrame.clientHeight+"px";
    document.body.append(touch);
    setTimeout(()=>touch.remove(),300);
  }
}
$("settings").onclick=e=>{if(e.detail)$("settings").blur();sync();lab.showModal()};
$("help").onclick=e=>{if(e.detail)$("help").blur();guide.showModal()};
for(const dialog of [guide,lab,choices]){
  dialog.querySelector(".close").onclick=()=>dialog.close();
  // Returning from a keyboard interaction should not activate the camera
  // on the next Enter, even when a pointer originally opened the dialog.
  let tabbed=false;
  dialog.addEventListener("keydown",e=>{if(e.key==="Tab")tabbed=true});
  dialog.addEventListener("cancel",()=>{
    if(tabbed)dialog.addEventListener("close",()=>$(dialog===guide?"help":dialog===lab?"settings":"versions").focus(),{once:true});
  });
  dialog.addEventListener("close",()=>{tabbed=false});
  dialog.onclick=e=>{
    const r=dialog.getBoundingClientRect();
    if(e.target===dialog && (e.clientX<r.left||e.clientX>r.right||e.clientY<r.top||e.clientY>r.bottom))dialog.close()
  };
}
function notify(message){
  clearTimeout(toastTimer);
  $("toast").textContent=message;
  toastTimer=setTimeout(()=>$("toast").textContent="",1800);
}
function press(id,source=id){
  if(!panel)return;
  const doc=screenFrame.contentDocument;
  const {screen,phase}=doc.getElementById("lcd").dataset;
  flash(source==="hold"?"ok":source);
  if(id==="speed" && screen!=="playback" && edition!=="original")
    return notify("Fn switches saved takes during playback");
  if(confirming(screen) && ["speed","run","focus","scene","lock","play"].includes(id))
    return notify("Select an option or press MENU to go back");
  const active=!doc.getElementById("clock").disabled;
  if(screen==="edit" && ["speed","run","scene","play"].includes(id))
    return notify("Press center to set or MENU to cancel");
  if(screen==="result" && phase==="unconfirmed" && !["ok","up","down","left","right"].includes(id))
    return notify("Press center to recover the camera");
  if(screen==="result" && ["speed","run"].includes(id))
    return notify("Choose an option and press center");
  if(screen==="playback" && (id==="run" || (id==="speed" && !$("speed").dataset.caption)))
    return notify(id==="speed"?"Only one take saved":"Press MENU to leave playback");
  if(edition==="original" && !active){
    if(screen==="view-setup" && ["menu","reset","hold"].includes(id))
      return notify("Turn the wheel to browse, then press center");
    if(id==="speed")return notify("Fn opens options during a take");
    if(id==="run" && screen!=="review")
      return notify("Select Start time-lapse in the main menu");
    if(id==="play")return notify("Playback is available in Current and Revised");
  }
  if(id==="scene" && doc.getElementById("scene").disabled)return notify("Scene locked during capture");
  if(screen==="live" && !active)return notify("Finishing take…");
  if(!active && ["focus","lock"].includes(id))return notify("Available during capture");
  if(id==="play" && !active && !panel.hasTake())return notify("No frames to review");
  panel.key(id);
  sync();
  if(id==="scene")notify($("sim-scene").selectedOptions[0].text);
}
function keyboard(e){
  if(e.ctrlKey||e.metaKey||e.altKey||lab.open||guide.open||choices.open||!panel)return;
  if(/^[0-9]$/.test(e.key) && e.target.ownerDocument===document && screenFrame.contentDocument.getElementById("count")){
    e.preventDefault();
    screenFrame.contentWindow.typeDigit(e.key);
    return;
  }
  if(["Enter"," "].includes(e.key)&&e.target.closest?.("button")&&e.target.matches(":focus-visible"))return;
  if(e.target.matches?.("input[type=range]")&&["ArrowUp","ArrowDown","ArrowRight","ArrowLeft","End","Home"].includes(e.key))return;
  if(e.key==="["||e.key==="]"){
    e.preventDefault();
    return turn(e.key==="]"?1:-1);
  }
  const id=({home:"home",end:"end",pageup:"pageup",pagedown:"pagedown",arrowup:"up",arrowdown:"down",arrowleft:"left",arrowright:"right",enter:"ok"," ":"run",escape:"menu",m:"menu",f:"speed",c:"scene",r:"reset",p:"play","?":"help",a:"lock",h:"hold"})[e.key.toLowerCase()];
  if(!id)return;
  e.preventDefault();
  if(id==="help")return guide.showModal();
  if(e.target.closest?.("nav[aria-label='Simulator tools'], #cam>button, #wheel"))e.target.blur();
  if(e.repeat && !["up","down","left","right"].includes(id))return;
  press(id);
}
document.addEventListener("keydown",keyboard);
