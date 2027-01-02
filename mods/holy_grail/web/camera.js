// SPDX-License-Identifier: AGPL-3.0-only
// Bundle the camera, its LCDs and their artwork without fetching anything at run time.
const camera=$("camera"),diagnostics=$("diagnostics");
const bundle=@@BUNDLE@@;
function objectURL(data,type="text/html;charset=utf-8"){
 return URL.createObjectURL(new Blob([data],{type}));
}
const assets=Object.entries(bundle.images).map(([name,data])=>
 [name,objectURL(bytes(data),name.endsWith(".png")?"image/png":"image/jpeg")]);
function resolveAssets(html){
 for(const [name,url] of assets){
   for(const prefix of ["flows/assets/","../assets/","assets/"])html=html.replaceAll(prefix+name,url);
 }
 return html.replaceAll('href="source.zip"','href="'+$("src").href+'"');
}
const credits=resolveAssets(bundle.credits)
 .replace("LICENSE.txt",objectURL(bundle.license,"text/plain;charset=utf-8"))
 .replace("NOTICE.txt",objectURL(bundle.notices,"text/plain;charset=utf-8"));
window.cameraController={binary,menu};
// The host's load callback can run before WebKit finishes the nested LCD.
const revisedReady=new Promise(resolve=>window.cameraController.onRevised=resolve);
window.cameraScreens=Object.fromEntries(Object.entries(bundle.screens).map(([name,html])=>[name,resolveAssets(html)]));
camera.srcdoc=resolveAssets(bundle.body)
 .replace("flows/control-map.html",objectURL(bundle.map))
 .replace("flows/credits.html",objectURL(credits));

function showDiagnostics(){
 diagnostics.hidden=false;
 show(position);
 diagnostics.scrollIntoView();
 $("back").focus({preventScroll:true});
}
$("back").onclick=()=>{
 stop();
 if(self===top)diagnostics.hidden=true;
 camera.scrollIntoView();
 camera.focus({preventScroll:true});
};

// The AlphaPrism website transfers the eight SMNU choices on load, selecting the
// interval last. Seed the camera once. Subsequent edits on the camera stay local.
if(self!==top){
 diagnostics.hidden=false;
 $("modes").addEventListener("click",()=>{
   const preset={
     ramp:1,cadence:cfg[0],base:cfg[1],night:cfg[2],frames:cfg[3],frameCount:+custom.value,
     iso:cfg[4],compensation:cfg[5],protect:+(cfg[6]!==0),params:Math.max(0,cfg[6]-1),
     reserve:cfg[7],shutter:cfg[8],delaySeconds:timers.reduce((s,input)=>60*s+Number(input.value),0),
   };
   revisedReady.then(apply=>apply(preset));
 },{once:true});
}
camera.addEventListener("load",()=>camera.focus({preventScroll:true}));
