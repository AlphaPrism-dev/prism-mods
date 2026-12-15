// Run the unmodified VIEW controller with a virtual clock and identical observations.
// SPDX-License-Identifier: AGPL-3.0-only
const fs=require('node:fs'),vm=require('node:vm'),path=require('node:path');
const assert=require('node:assert/strict'),crypto=require('node:crypto');
process.chdir(path.join(__dirname,'..'));
const c=new WebAssembly.Instance(new WebAssembly.Module(fs.readFileSync('build/grail.wasm'))).exports;
const sources={
'exposure.js':'6e75ce2729dee012655365e30d25e10fd0d8d8ab2a6bddbf3c0db942053da3a8',
'interpolate.js':'4a8f84abef8cb09b0d7848c62ddb3c0ec0cdf686a10c63484273002af16339e9',
'time-value.js':'42a6f9726888a2ce4f031fa67ac9425fcc4f03a6ad0ed3ac2a605954c261fdc6'};
let now=0,peak=0,n=0;
class Clock extends Date{constructor(...args){super(...(args.length?args:[now]))}static now(){return now}}
function source(name){
  const src=fs.readFileSync(path.join(process.env.VIEW_SRC||'reference',name),'utf8');
  assert.equal(crypto.createHash('sha256').update(src).digest('hex'),sources[path.basename(name)]);
  const exports={};const module={exports};
  vm.runInNewContext(src,{module,exports,Date:Clock,console:{log(){}},require:source},{filename:name});
  return module.exports;
}
const tlp=source('intervalometer/exposure.js');
const get=c.hg_get;
function compare(id,x){
  const err=Math.abs(x-get(id));
  assert.ok(err<1e-8,JSON.stringify({n,id,x,test:get(id),err}));
  peak=Math.max(peak,err);
}
for(const mode of [0,1])for(const direction of [-1,1])for(const highlight of [0,1])for(const base of [0,3]){
  const day=base===0?2:5,night=15;
  c.hg_off(0);
  assert.equal(c.hg_setup(mode,base,2,5,3,3,highlight,1),1);
  assert.equal(c.hg_begin(...(direction>0?[39,15,12]:[18,0,12])),1);
  tlp.init(get(15),get(16),-1.5,0,!!highlight);
  let x=get(9);
  for(let j=0;j<1800;j++){
    now=get(7)+(j%33===5?121:0);
    const expected=mode?day+(night-day)*Math.max(0,Math.min(1,(8-x)/10)):day;
    assert.equal(get(8),Math.round(expected*1000));
    const f=c.hg_claim(now,get(4),get(5),get(6),1);assert.equal(f,n+1);
    const lum=.1+.62*direction*Math.sin(j/143)+.18*Math.sin(j/30)+(j%297===4?1.2:0);
    const hist=Array(256).fill(0);
    hist[255]=(j%191>=90&&j%191<=98)?17:0;hist[254]=(j%67===2?4:0);
    hist[103]=256-hist[254]-hist[255];
    x=tlp.calculate('auto','auto',x,lum,hist,get(15),get(16));
    assert.equal(c.hg_observe(f,lum,hist[254],hist[255]),1);
    compare(9,x);compare(11,tlp.status.targetEv);compare(12,tlp.status.rate);
    compare(13,tlp.status.highlightProtection);compare(20,tlp.status.manualOffsetEv);n++;
  }
  assert.equal(get(0),4);
}
console.log("PASS VIEW v1.8.48 TLP Auto vs C/WASM:",n,"observations, 16 sequences, 5 values per frame, max absolute difference",peak);
