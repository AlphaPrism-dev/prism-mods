// SPDX-License-Identifier: AGPL-3.0-only
"use strict";
// Centers and cap sizes in the 1448 × 1086 coordinate system of the body.
const caps=[
 ["scene",182,378,66,66,"C3 · Scene"],
 ["menu",313,378,112,50,"MENU · Tabs / back"],
 ["run",888,362,58,58,"Record · Review / start / stop"],
 ["focus",1018,379,78,78,"AF-ON · Next event"],
 ["lock",1256,378,70,70,"AEL · Freeze or resume"],
 ["stick",1060,529,100,100,"Joystick · Drag or select"],
 ["speed",1044,636,70,70,"Fn"],
 ["play",1038,967,74,74,"Playback · Last take / pause time"],
 ["reset",1164,967,74,74,"C4 · Back"],
 ["roller",1093,303,184,34,"Rear dial · Drag or scroll"]
];
for(const [id,x,y,w,h,label] of caps){
  const b=document.createElement("button");
  b.id=id;
  b.ariaLabel=b.title=label;
  const padding=id==="roller"?14:Math.max(14,(120-h)/2);
  const left=x-w/2,top=y-h/2;
  Object.assign(b.style,{left:left-padding+"px",top:top-padding+"px",width:w+2*padding+"px",height:h+2*padding+"px",borderRadius:w>h?"48px":"50%"});
  b.style.setProperty("--position","-"+left+"px -"+top+"px");
  b.style.setProperty("--pad",padding+"px");
  if(id==="roller")b.innerHTML='<span class="trail" aria-hidden="true"></span>';
  cam.append(b);
}
const stage=$("stage");
const viewport=$("viewport");
const views=[...$("views").querySelectorAll("button")];
let chosenView, largeKeys=false;
function fit(){
  const w=viewport.clientWidth;
  const chrome=$("views").parentElement;
  const compact=w<700 || window.innerHeight<540;
  const view=chosenView || (w<=700 && w<window.innerHeight ? "stacked" : "camera");
  const solo=view==="lcd", stacked=view==="stacked";
  const keys=stacked && compact && largeKeys;
  stage.dataset.view=view;
  stage.classList.toggle("zoomed",solo);
  stage.classList.toggle("dual",stacked);
  stage.classList.toggle("keys",keys);
  for(const button of views)button.setAttribute("aria-pressed",String(button.dataset.view===view));
  $("magnify").hidden=!stacked||!compact;
  $("magnify").setAttribute("aria-pressed",String(keys));
  $("magnify").querySelector("span").textContent=keys?"Show body":"Zoom keys";

  // Size the camera and the separate LCD in one coordinate system. The
  // toolbar stays outside both so resizing never covers the bottom row.
  const h=document.body.clientHeight-chrome.offsetHeight-
    parseFloat(getComputedStyle(document.body).paddingTop)-parseFloat(getComputedStyle(document.body).paddingBottom);
  const width=w-(w>700?52:12), height=Math.max(140,h-18);
  let s=Math.min(width/1448,height/1086,1.16);
  let z=Math.min((w-28)/528,(height-16)/352,2.5);
  const gap=h<500?15:26;
  const beside=keys && h<450 && w>500;
  if(beside){
    // The optional large touch controls fit alongside the LCD on short phones.
    s=Math.min((w*.46-16)/1448,(h-34)/1086);
    z=Math.min((w*.54-16)/528,(h-34)/352);
  }else if(stacked){
    const space=height-16-gap;
    s=Math.min(width/1448,space*(h<450 ? .44 : .51)/1086,.89);
    z=Math.min((w-28)/528,(space-s*1086)/352,1.8);
  }
  const sw=solo?0:s*1448, sh=solo?0:s*1086;
  const total=beside?Math.max(sh,z*352):stacked?sh+gap+z*352:solo?z*352:sh;
  stage.style.width=(beside?sw+20+z*528:Math.max(sw,solo||stacked?z*528:0))+"px";
  stage.style.height=total+"px";
  cam.style.left=beside?(20+528*z)+"px":stacked?"calc(50% - "+sw/2+"px)":"0";
  cam.style.top=beside?(total-sh)/2+"px":stacked?(352*z+gap)+"px":"0";
  cam.style.transform="scale("+s+")";
  cam.style.setProperty("--key-size",Math.max(22,Math.min(36,13/(2.3*s)))+"px");
  cam.style.setProperty("--line",Math.min(10,Math.max(4,2.4/s))+"px");
  // Keep the live frame outside the camera's transformed hit area. In
  // Camera view the opening on the photo is 744 × 496 at (168, 463).
  const embedded=view==="camera";
  screenFrame.style.left=embedded?168*s+"px":beside?"0":"calc(50% - "+264*z+"px)";
  screenFrame.style.top=embedded?463*s+"px":beside?(total-352*z)/2+"px":"0";
  screenFrame.style.transform="scale("+(embedded?744*s/528:z)+")";
  panel?.fitLcd();
}
for(const button of views)button.onclick=()=>{
  clearGesture();
  chosenView=button.dataset.view;
  largeKeys=false;
  fit();
  viewport.scrollTop=0;
  button.blur();
};
$("magnify").onclick=()=>{chosenView="stacked";largeKeys=!largeKeys;fit();$("magnify").blur()};
window.addEventListener("resize",fit);
fit();
const reduced=matchMedia("(prefers-reduced-motion: reduce)");
const detent=Math.PI/12;
let ticks=0, gesture=null, handledPress=null;
const orbit=$("orbit"), streak=$("roller").querySelector(".trail");
let head=-Math.PI/2;
function paint(angle=0){
  wheel.style.setProperty("--angle",((ticks*detent+angle)*180/Math.PI)+"deg");
}
function lightTrail(el,direction){
  el.classList.toggle("reverse",direction<0);
  el.classList.add("lit");
  clearTimeout(el.timer);
  el.timer=setTimeout(()=>el.classList.remove("lit"),180);
}
function arc(angle,direction){
  if(reduced.matches)angle=-Math.PI/2;
  head=angle;
  orbit.style.transform="rotate("+head+"rad)";
  lightTrail(orbit,direction);
}
function turn(count,control=wheel){
  if(!panel||!count)return;
  if(screenFrame.contentDocument.getElementById("lcd").dataset.footer==="finishing")
    return notify("Finishing take…");
  const direction=Math.sign(count);
  for(let i=0;i<Math.abs(count);i++)panel.turn(direction);
  if(control.id==="roller"){
    lightTrail(streak,direction);
    return;
  }
  ticks+=count;
  if(!reduced.matches)paint();
  if(!gesture)arc(head+count*detent,direction);
}
function flash(id,held=false){
  const b=$(id);
  if(!b)return;
  if(b.parentElement===wheel){
    for(const key of wheel.querySelectorAll("button.hit"))if(key!==b)key.classList.remove("hit");
    // Keep the direction when .hit clears so the fading arc cannot jump to Up.
    const angle={up:0,right:90,down:180,left:270}[id];
    if(angle!==undefined)wheel.style.setProperty("--press-angle",angle+"deg");
  }
  b.classList.add("hit");
  clearTimeout(b.timer);
  if(!held)b.timer=setTimeout(()=>b.classList.remove("hit"),230);
}
function point(e){
  const r=wheel.getBoundingClientRect();
  const x=e.clientX-r.x-r.width/2,y=e.clientY-r.y-r.height/2;
  return {angle:Math.atan2(y,x),radius:Math.hypot(x,y)/r.width};
}
const side=a=>["right","down","left","up"][(Math.round(a/(Math.PI/2))+4)%4];
function begin(e){
  if((!e.isPrimary && e.pointerType==="touch") || e.button!==0)return;
  const group=e.target.closest("#wheel, #cam>button");
  if(!group)return;
  // A new primary press supersedes a release lost outside the window.
  if(gesture)clearGesture();
  handledPress=null;
  const {angle,radius}=point(e);
  const center=e.target.id==="ok"||radius<.213;
  const id=group===wheel ? (center?"ok":side(angle)) : group.id;
  gesture={pointer:e.pointerId,group,id,x:e.clientX,y:e.clientY,last:angle,rest:0,drag:false,scale:wheel.getBoundingClientRect().width/226};
  try{group.setPointerCapture?.(e.pointerId)}
  catch(error){if(error.name!=="NotFoundError")throw error}
  if(id!=="roller")flash(id,true);
  document.activeElement?.blur();
  e.preventDefault();
}
function movePointer(e){
  const g=gesture;
  if(!g||g.pointer!==e.pointerId)return;
  const x=e.clientX-g.x,y=e.clientY-g.y;
  const dist=Math.hypot(x,y);
  if(g.group===wheel && g.id!=="ok"){
    const {angle,radius}=point(e);
    if(radius<.15||radius>1.2){g.last=null;g.drag=true;$(g.id).classList.remove("hit");return}
    if(g.last===null){g.last=angle;return}
    const delta=angle-g.last;
    g.last=angle;
    const travel=Math.atan2(Math.sin(delta),Math.cos(delta));
    g.rest+=travel;
    g.travel=Math.max(g.travel||0,dist);
    // On a small wheel, two pixels of hand movement can exceed four degrees.
    // Keep presses stable without swallowing a full detent on the smallest rim.
    const touch=e.pointerType==="touch";
    const withinTap=dist<=(touch?5:2.5) && Math.abs(g.rest)<detent*.75;
    if(!g.drag && (withinTap || (Math.abs(g.rest)<.068 && dist<=(touch?Math.max(5,10*g.scale):4))))return;
    g.drag=true;
    wheel.classList.add("drag");
    $(g.id).classList.remove("hit");
    // Either endpoint can lose a CSS pixel in WebKit. Keep the fractional
    // remainder, and bound the allowance on very small wheels.
    const tolerance=Math.min(detent/5,2/(84*g.scale));
    const count=Math.sign(g.rest)*Math.floor((Math.abs(g.rest)+tolerance)/detent);
    g.rest-=count*detent;
    if(count)g.turned=true;
    turn(count);
    if(Math.abs(travel)>.004)arc(angle,Math.sign(travel));
    if(!reduced.matches)paint(g.rest);
  }else if(g.id==="roller"){
    const count=Math.trunc(x/Math.max(10,g.scale*30));
    if(count!==0){g.drag=true;turn(count-(g.steps||0),g.group);g.steps=count}
    else if(g.steps){turn(-g.steps,g.group);g.steps=0}
    else if(Math.abs(y)>Math.max(8,20*g.scale))g.drag=true;
  }else{
    if(dist>Math.max(7,16*g.scale) && (g.id!=="ok" || point(e).radius>.26))g.drag=true;
    if(g.id==="stick"&&!reduced.matches){
      $("stick").style.setProperty("--dx",Math.max(-9,Math.min(9,x/g.scale))+"px");
      $("stick").style.setProperty("--dy",Math.max(-9,Math.min(9,y/g.scale))+"px");
    }
  }
}
function clearGesture(e){
  const g=gesture;
  if(!g || (e?.pointerId!==undefined && g.pointer!==e.pointerId))return;
  gesture=null;
  $(g.id).classList.remove("hit");
  $("stick").style.removeProperty("--dx");
  $("stick").style.removeProperty("--dy");
  wheel.classList.remove("drag");
  if(!reduced.matches)paint();
  if(g.group.hasPointerCapture?.(g.pointer))g.group.releasePointerCapture(g.pointer);
}
function activate(group,id,x,y){
  if(id==="roller"){
    const rect=group.getBoundingClientRect();
    return turn(x!==undefined && x<rect.x+rect.width*.45?-1:1,group);
  }
  if(id==="stick"){
    if(x===undefined)return press("ok","stick");
    const cap=group.getBoundingClientRect();
    const dx=x-(cap.x+cap.width/2),dy=y-(cap.y+cap.height/2);
    const direction=Math.hypot(dx,dy)>Math.max(4,cap.width*.22)?side(Math.atan2(dy,dx)):"ok";
    return press(direction,"stick");
  }
  press(id);
}
function release(e){
  const g=gesture;
  if(!g||g.pointer!==e.pointerId)return;
  movePointer(e);
  // Settle close to a detent when rounded endpoints fall just short.
  if(g.group===wheel && g.drag && g.last!==null){
    if(Math.abs(g.rest)>detent/2)turn(Math.sign(g.rest));
    // A sub-detent drag always settles back without a directional press.
    else if(!g.turned && g.travel>3 && e.pointerType==="mouse" && Math.abs(g.rest)>.04)notify("Turn one click to move");
  }
  handledPress={group:g.group,time:e.timeStamp};
  clearGesture(e);
  if(!g.drag)activate(g.group,g.id,g.x,g.y);
  else if(g.id==="stick")press(side(Math.atan2(e.clientY-g.y,e.clientX-g.x)),"stick");
}
cam.addEventListener("pointerdown",begin);
window.addEventListener("pointermove",movePointer);
window.addEventListener("pointerup",release);
function interrupt(e){
  if(!gesture || (e.pointerId!==undefined && e.pointerId!==gesture.pointer))return;
  if(gesture.drag || e.type==="pointercancel")handledPress={group:gesture.group,time:e.timeStamp};
  clearGesture(e);
}
window.addEventListener("pointercancel",interrupt);
cam.addEventListener("lostpointercapture",interrupt);
window.addEventListener("blur",interrupt);
window.addEventListener("resize",interrupt);
// Only suppress a click paired with a release we actually handled. A browser
// may deliver a click alone, even when it has a pointer type or click count.
cam.addEventListener("click",e=>{
  const group=e.target.closest("#wheel, #cam>button");
  if(!group || e.button!==0)return;
  const prior=handledPress;
  handledPress=null;
  if((e.detail || e.pointerType) && prior?.group===group && e.timeStamp-prior.time<500)return;
  const previous=gesture;
  if(previous)clearGesture();
  if(previous?.drag && previous.group===group)return;
  let id=e.target.closest("button")?.id;
  const positioned=!!(e.clientX || e.clientY);
  if(!id && group===wheel && positioned){
    const {angle,radius}=point(e);
    id=radius<.213?"ok":side(angle);
  }
  if(id)activate(group,id,positioned?e.clientX:undefined,positioned?e.clientY:undefined);
});
let scrollRest=0,scrollTime=0,scrollTarget;
function handleScroll(e){
  if(e.ctrlKey||e.metaKey||gesture||lab.open||guide.open||choices.open)return;
  e.preventDefault();
  const mode=e.deltaMode;
  const delta=Math.abs(e.deltaX)>Math.abs(e.deltaY)?e.deltaX:e.deltaY;
  if(!delta)return;
  const now=performance.now();
  const control=e.currentTarget===$("roller")?$("roller"):wheel;
  if(now-scrollTime>150||delta*scrollRest<0||scrollTarget!==control)scrollRest=0;
  scrollTarget=control;
  scrollTime=now;
  if(mode!==0||Math.abs(delta)>=60){
    scrollRest=0;
    turn(Math.sign(delta)*Math.max(1,Math.round(Math.abs(delta)/(mode===1?3:mode===2?1:100))),control);
  }else{
    scrollRest+=delta;
    const count=Math.trunc(scrollRest/60);
    scrollRest-=60*count;
    turn(count,control);
  }
}
for(const el of [wheel,$("roller")])el.addEventListener("wheel",handleScroll,{passive:false});
