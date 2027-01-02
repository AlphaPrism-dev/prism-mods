// SPDX-License-Identifier: AGPL-3.0-only
"use strict";
const $=id=>document.getElementById(id);
const bytes=s=>Uint8Array.from(atob(s),x=>x.charCodeAt(0));
if(!sourceZip.startsWith("@@")) $("src").href=URL.createObjectURL(new Blob([bytes(sourceZip)],{type:"application/zip"}));
let api;
try{api=new WebAssembly.Instance(new WebAssembly.Module(bytes(binary))).exports}
catch(e){$("notice").textContent="Open this file in a browser with WebAssembly enabled.";throw e}
const get=api.hg_get,defaults=menu.map(x=>x[1]);
let cfg=defaults.slice(),sunrise=false,rows=[],position=0,run=0;
const clamp=(x,a=0,b=1)=>Math.max(a,Math.min(b,x)),fix=x=>Number(x.toFixed(3));
const pad=n=>String(n).padStart(2,"0");
function fmt(t){
 const s=Math.round(t/1000);
 return [Math.floor(s/3600),Math.floor(s/60)%60,s%60].map(pad).join(":");
}
function shutter(us){return us<290000?"1/"+Math.round(1e6/us):fix(us/1e6)+" s"}
function selected(id,n){[...$(id).children].forEach((b,i)=>b.setAttribute("aria-pressed",i===n))}
for(let i=1;i<menu.length;i++){
 const field=document.createElement("label");field.className="field";
 const sel=document.createElement("select");sel.id="option"+i;
 for(const [k,x] of menu[i][2].entries())sel.add(new Option(x,k));
 field.append(menu[i][0],sel);$(i===6?"profile":i<4?"times":"safety").append(field);
 sel.onchange=()=>{
   if(sel.value!=="custom")cfg[i]=+sel.value;
   simulate();
 };
}
const stops=[2.8,3.2,3.5,4,4.5,5,5.6,6.3,7.1,8,9,10,11,13,14,16,18,20,22];
const timers=["hours","minutes","seconds"].map($);
const delays=[0,2,10];
const custom=$("count");
$("option3").add(new Option("Custom…","custom"));
for(const id of ["av","minAv","maxAv"]){
 const el=$(id);
 stops.forEach((f,i)=>el.add(new Option("f/"+f,i+9)));
 el.onchange=()=>simulate();
}
for(const input of [...timers,custom]){
 input.onchange=()=>{
   const n=clamp(Math.trunc(+input.value),+input.min,+input.max);
   input.value=input===custom?n:pad(n);
   simulate();
 };
}
for(const [i,label] of menu[0][2].entries()){
 const b=document.createElement("button");
 b.textContent=label;
 b.onclick=()=>{
   cfg[0]=i%2;
   timers[0].value=timers[1].value="00";
   timers[2].value=pad(delays[Math.floor(i/2)]);
   simulate();
 };
 $("modes").append(b);
}
function lens(){
 const mode=Math.max(0,cfg[6]-1),variable=mode>=2;
 const lo=+$("minAv").value,hi=+$("maxAv").value;
 for(const id of ["minAv","maxAv"]){
   const el=$(id);
   el.parentElement.hidden=!variable;
   for(const opt of el.options)opt.disabled=id==="minAv"?+opt.value>hi:+opt.value<lo;
 }
 for(const opt of $("av").options)opt.disabled=variable&&(+opt.value<lo||+opt.value>hi);
 if(variable)$("av").value=clamp(+$("av").value,lo,hi);
 $("rampNote").textContent=[
   "At dusk, lengthen the shutter first, then raise ISO. Aperture stays fixed.",
   "Share adjustments between shutter and ISO. Aperture stays fixed.",
   "At dusk, lengthen the shutter, open the aperture, then raise ISO. Reverse the order at dawn.",
   "Share adjustments between shutter, aperture and ISO. Avoid repeating the last control when possible."
 ][mode];
 if(api.hg_ramp_params(mode,lo,hi)!==1)throw Error("Invalid ramp settings");
 return +$("av").value;
}
function simulate(reset=false){
 const prev=rows.length>1?position/(rows.length-1):.56;
 const delay=timers.reduce((s,input)=>60*s+Number(input.value),0);
 stop();selected("scene",+sunrise);selected("modes",cfg[0]+2*Math.max(0,delays.indexOf(delay)));
 if(cfg[0]&&cfg[1]===5&&cfg[2]===0)cfg[2]=1;
 if(cfg[1]===0&&cfg[7]===3)cfg[7]=2;
 const preset=reset||$("option3").value!=="custom";
 for(let i=1;i<menu.length;i++)if(i!==3||preset)$("option"+i).value=cfg[i];
 custom.parentElement.hidden=preset;
 if(preset)custom.value=menu[3][2][cfg[3]];
 $("option2").disabled=!cfg[0];$("option2").options[0].disabled=cfg[1]===5;
 $("option7").options[3].disabled=cfg[1]===0;
 $("timing").textContent=cfg[0]?"The interval grows between 8 and −2 EV as light falls.":"Each shot starts one base interval after the previous shot.";
 const clouds=$("cloud").checked;
 api.hg_off(0);
 if(api.hg_setup(...cfg.slice(0,8))!==1||api.hg_shutter_limit(cfg[8])!==1||
    api.hg_frame_count(+custom.value)!==1||api.hg_start_delay(delay)!==1)throw Error("Setup rejected");
 const openingAv=lens();
 const baseSeconds=parseFloat(menu[1][2][cfg[1]]);
 const writeReserve=parseFloat(menu[7][2][cfg[7]]);
 const openingLimit=Math.min((baseSeconds-writeReserve)*1e6,get(22));
 let firstS=sunrise?39:18;
 while(api.hg_us(firstS)>openingLimit)firstS--;
 const firstI=sunrise?9+cfg[4]*3:0;
 if(api.hg_begin(firstS,firstI,openingAv)!==1)throw Error("First frame rejected");
 const initial=get(10),n=get(3);
 const light0=sunrise?initial+(-cfg[5]*.5):initial;
 const light1=sunrise?11:-3.5;
 rows=[];
 for(let i=0;i<n;i++){
   const t=i/Math.max(1,n-1),u=t*t*(3-2*t);
   const cloud=clouds?1.4*Math.exp(-(((t-.38)/.035)**2))+.65*Math.exp(-(((t-.7)/.04)**2)):0;
   const light=light0+(light1-light0)*u-cloud;
   const due=get(7),si=get(4),ii=get(5),ev=get(10),ramp=get(9),interval=get(8),limit=get(17);
   const lum=clamp(light-ev,-8,7),spark=clouds&&t>.425&&t<.439?14:0;
   const av=get(6),ticket=api.hg_claim(due,si,ii,av,1);
   if(ticket<=0||api.hg_observe(ticket,lum,0,spark)!==1)throw Error("Frame failure "+i);
   rows.push({frame:i+1,time_ms:due,interval_ms:interval,shutter_us:api.hg_us(si),iso:api.hg_iso(ii),f_number:stops[av-9],
      camera_ev:ev,ramp_ev:ramp,scene_ev:light,brightness_ev:lum,change_ev:initial-ev,
      requested_change_ev:initial-ramp,rate_ev_h:get(12),highlight_ev:get(13),trend:get(24),
      limit,day:sunrise?u:1-u,cloud});
 }
 $("scrub").max=n;$("duration").textContent=fmt(rows[n-1].time_ms)+" total";
 $("start").textContent="Opening frame · "+shutter(rows[0].shutter_us)+" · ISO "+rows[0].iso+" · f/"+rows[0].f_number;
 const num=rows.filter(r=>r.limit).length;
 $("notice").textContent=num?num+" frames reach an exposure limit.":"";
 $("sceneName").textContent=sunrise?"Sunrise":"Sunset";
 show(Math.round((reset ? .56 : prev)*(n-1)));
}
function surface(id){
 const c=$(id),d=Math.min(2,window.devicePixelRatio||1),w=c.clientWidth,h=c.clientHeight;
 if(c.width!==Math.round(w*d)||c.height!==Math.round(h*d)){c.width=Math.round(w*d);c.height=Math.round(h*d)}
 const g=c.getContext("2d");g.setTransform(d,0,0,d,0,0);g.clearRect(0,0,w,h);return [g,w,h];
}
function scene(r){
 const [g,w,h]=surface("photo"),v=r.day,twilight=Math.sin(Math.PI*v),sunX=w*.66,sunY=h*(.8-v*.63),horizon=h*.795;
 let seed=63;const rand=()=>((seed=(Math.imul(seed,1664525)+1013904223)>>>0)/4294967296);
 const mix=(a,b,u)=>a.map((x,i)=>x+(b[i]-x)*u);
 const rgb=(a,b,c)=>'rgb('+mix(mix(a,b,v),c,twilight*.94).map(x=>Math.round(x)).join(',')+')';
 const grad=g.createLinearGradient(0,0,0,horizon);
 grad.addColorStop(0,rgb([13,24,51],[48,118,180],[49,53,98]));grad.addColorStop(.51,rgb([38,55,88],[123,182,207],[193,105,97]));
 grad.addColorStop(.88,rgb([81,79,106],[254,220,168],[255,157,75]));grad.addColorStop(1,rgb([117,86,92],[253,232,201],[255,210,120]));
 g.fillStyle=grad;g.fillRect(0,0,w,h);
 for(let i=0;i<130;i++){g.fillStyle="rgba(228,237,255,"+rand()*Math.max(0,.8-v*2)+")";g.fillRect(rand()*w,rand()*h*.56,1.2,1.2)}
 const rad=Math.min(w*.055,h*.106),halo=g.createRadialGradient(sunX,sunY,rad*.3,sunX,sunY,w*.35);
 halo.addColorStop(0,"rgba(255,220,128,"+clamp(v*4)+")");halo.addColorStop(.35,"rgba(255,161,68,"+clamp(v*2,0,.27)+")");halo.addColorStop(1,"rgba(250,166,100,0)");g.fillStyle=halo;g.fillRect(0,0,w,horizon);
 g.fillStyle="rgba(255,241,191,"+clamp(v*5)+")";g.beginPath();g.arc(sunX,sunY,rad,0,Math.PI*2);g.fill();
 for(let i=0;i<31;i++){g.fillStyle="rgba(255,210,177,"+(.012+rand()*.052)+")";g.beginPath();g.ellipse(rand()*w,rand()*h*.48+h*.11,w*(.01+rand()*.22),rand()*h*.012,-.03,0,2*Math.PI);g.fill()}
 for(let j=0;j<3;j++){
   g.fillStyle=['#4d405a66','#43384c99','#242639'][j];g.beginPath();g.moveTo(0,horizon);
   for(let x=0;x<w+3;x+=2){g.lineTo(x,horizon-h*((.095-.019*j)*(.79+.39*Math.sin(10*x/w+j)+.17*Math.sin(30*x/w+j))+.01*rand()))}
   g.lineTo(w,horizon);g.fill();
 }
 for(let i=0;i<270;i++){
    const x=rand()*w,z=rand()*h*.062;g.fillStyle="#252436";g.fillRect(x,horizon-z,w/140,z+1);
    if(rand()>v+.28){g.fillStyle="#ffc17f";g.fillRect(x,horizon-z+2,1.35,1)}
 }
 // Mosque and pencil minarets on the near shore.
 g.save();g.translate(w*.29,horizon);const k=Math.min(w/760,h/280);g.scale(k,k);g.fillStyle="#171925";
 function dome(x,y,r){g.beginPath();g.arc(x,y,r,Math.PI,2*Math.PI);g.fill();g.fillRect(x-r,y-1,2*r,2-y)}
 for(const x of [-68,-43,44,67]){const z=Math.abs(x)>50?86:110;
 g.fillRect(x-1.9,-z,3.8,z);g.beginPath();g.moveTo(x-2,-z);g.lineTo(x,-z-18);g.lineTo(x+2,-z);g.fill();for(let i=0;i<3;i++)g.fillRect(x-3.5,-z+10+i*12,7,2)}
 dome(0,-40,27);g.fillRect(-.8,-77,1.6,13);dome(-29,-21,18);dome(29,-21,18);dome(0,-14,19);
 for(let i=0;i<11;i++){g.fillStyle="rgba(249,184,100,"+((1-v)*.8)+")";g.fillRect(-36+7*i,-16,2,4)}
 g.restore();
 const sea=g.createLinearGradient(0,horizon,0,h);sea.addColorStop(0,rgb([42,52,81],[118,161,185],[173,99,84]));sea.addColorStop(1,"#202335");g.fillStyle=sea;g.fillRect(0,horizon,w,h-horizon);
 for(let i=0;i<630;i++){let y=horizon+rand()*(h-horizon);const lit=i<138;g.fillStyle=lit?'rgba(255,204,126,'+(rand()*.75*clamp(v*4))+')':'rgba(205,216,240,'+(rand()*.16)+')';g.fillRect(lit?sunX+(rand()-.5)*w*.12:rand()*w,y,rand()*w*.032,rand()*1.4)}
 g.fillStyle="rgba(16,21,38,"+clamp(.06+r.cloud*.34-r.brightness_ev*.07,0,.72)+")";g.fillRect(0,0,w,h);
}
function plot(r){
 // Keep the exposure steps readable even after a long start delay.
 const [g,w,h]=surface("plot"),L=32,R=w-12,T=17,B=h-24;
 const start=rows[0].time_ms,span=rows.at(-1).time_ms-start;
 const a=rows.flatMap(x=>[x.change_ev,x.requested_change_ev]);let lo=Math.floor(Math.min(...a)/4)*4,hi=Math.ceil(Math.max(...a)/4)*4;if(hi-lo<4)hi=lo+4;
 const x=q=>L+(R-L)*(q.time_ms-start)/Math.max(1,span),y=t=>T+(B-T)*(hi-t)/(hi-lo);
 g.textAlign="left";g.lineWidth=1;g.font="11px ui-monospace,monospace";g.fillStyle="#aab0b9";
 for(let i=0;i<=4;i++){let v=lo+i*(hi-lo)/4;g.fillText((v>0?"+":"")+v,0,y(v)+4);g.fillStyle="#333840";g.fillRect(L,y(v),R-L,1);g.fillStyle="#aab0b9"}
 for(let j=0;j<=(span?4:0);j++){
   g.textAlign=j===0?"left":j===4?"right":"center";
   const t=span*j/4;
   g.fillText(span<240000?Math.round(t/1000)+"s":Math.round(t/60000)+"m",L+(R-L)*j/4,h-5);
 }
 for(const field of ["change_ev","requested_change_ev"]){const step=field==="change_ev";g.strokeStyle=step?"#8cd2e6":"#ffb561";g.lineWidth=step?1.4:2;g.beginPath();let prev;
 for(const q of rows){if(prev&&step)g.lineTo(x(q),y(prev[field]));g.lineTo(x(q),y(q[field]));prev=q}g.stroke()}
 g.fillStyle="#e5e7eb7a";g.fillRect(x(r),T,1,B-T);g.fillStyle="#ffba63";g.strokeStyle="#14171b";g.beginPath();g.arc(x(r),y(r.requested_change_ev),5,0,Math.PI*2);g.fill();g.stroke();
}
function show(i){
 position=clamp(i,0,rows.length-1);const r=rows[position];$("scrub").value=position+1;
 $("clock").textContent=fmt(r.time_ms);$("shutter").textContent=shutter(r.shutter_us);$("iso").textContent=r.iso;
 $("aperture").textContent="f/"+r.f_number;
 $("interval").textContent=Number((r.interval_ms/1000).toFixed(2))+" s";
 $("ev").textContent=r.camera_ev.toFixed(2);$("frame").textContent=r.frame+" / "+rows.length;
 $("issue").textContent=r.limit?"Exposure limit":r.highlight_ev>.1?"Highlight guard":"";
 $("point").textContent=(r.change_ev>=0?"+":"")+r.change_ev.toFixed(2)+" stops";
 $("prev").disabled=position===0;$("next").disabled=position===rows.length-1;
 scene(r);plot(r);
}
function icon(){
 $("play").innerHTML='<svg viewBox="0 0 16 16" fill="currentColor"><path d="'+(run?'M3 2h4v12H3zM9 2h4v12H9z':'M4 2v12l10-6z')+'"/></svg>';
 $("play").setAttribute("aria-label",run?"Pause sequence":"Play sequence");
 $("status").textContent=run?"Playing · 30 fps":"Simulated frame";
}
function stop(){cancelAnimationFrame(run);run=0;icon()}
$("play").onclick=()=>{
 if(run)return stop();if(position===rows.length-1)show(0);
 const start=performance.now(),base=position;
 function tick(ts){show(base+Math.max(0,Math.floor((ts-start)*.03)));if(position===rows.length-1)return stop();run=requestAnimationFrame(tick)}
 run=requestAnimationFrame(tick);icon();
};
$("scrub").oninput=e=>{stop();show(+e.target.value-1)};
$("prev").onclick=()=>{stop();show(position-1)};$("next").onclick=()=>{stop();show(position+1)};
$("plot").onpointerdown=e=>{
 stop();
 const b=e.target.getBoundingClientRect(),p=clamp((e.clientX-b.left-32)/(b.width-44));
 const start=rows[0].time_ms,t=start+p*(rows.at(-1).time_ms-start);
 show(rows.findIndex(r=>r.time_ms>=t));
};
[...$("scene").children].forEach((b,i)=>b.onclick=()=>{sunrise=!!i;simulate()});
$("cloud").onchange=()=>simulate();
function resetSequence(){
 cfg=defaults.slice();sunrise=false;$("cloud").checked=false;
 for(const input of timers)input.value="00";
 $("av").value=12;$("minAv").value=9;$("maxAv").value=21;
 simulate(true);
}
$("reset").onclick=resetSequence;
$("export").onclick=()=>{
 const keys=Object.keys(rows[0]).filter(k=>!["day","cloud"].includes(k));
 const csv=[keys.join(","),...rows.map(r=>keys.map(k=>fix(r[k])).join(","))].join("\r\n")+"\r\n";
 const a=document.createElement("a");a.href=URL.createObjectURL(new Blob([csv],{type:"text/csv"}));a.download="Time-Lapse-Overdrive-"+(sunrise?"sunrise":"sunset")+"-"+(cfg[0]?"adaptive":"fixed")+".csv";a.click();setTimeout(()=>URL.revokeObjectURL(a.href),3000)
};
window.onresize=()=>show(position);resetSequence();
