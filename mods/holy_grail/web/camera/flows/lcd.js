// SPDX-License-Identifier: AGPL-3.0-only
"use strict";
// The two tabbed editions share the same physical controls and LCD soft keys.
const fnButton = title => `<button data-key="speed"><kbd>Fn</kbd> ${title}</button>`;
const okButton = title => `<button data-key="ok">● ${title}</button>`;
const menuButton = title => `<button data-key="menu"><kbd>MENU</kbd> ${title}</button>`;
const turns = '<span class="turns">'+[-1,1].map(step=>{
  const label="Turn wheel "+(step<0?"counterclockwise":"clockwise");
  return `<button data-turn="${step}" title="${label}" aria-label="${label}">
    <svg aria-hidden="true" viewBox="0 0 24 24" stroke="currentColor" stroke-width="2.1" fill="none" stroke-linecap="round" stroke-linejoin="round">
      <path d="M20 10a8 8 0 1 0-2 7M20 4v6h-6"/>
    </svg></button>`;
}).join("")+'</span>';
function footer(action, middle=turns, menu=menuButton("Back")){
  return `<footer><div>${menu}</div><div>${middle}</div><div>${action}</div></footer>`;
}
function softKey(id){
  if(parent!==window && parent.press)return parent.press(id);
  key(id);
}
function turnWheel(step){
  if(parent!==window && parent.turn)return parent.turn(step);
  move(step);
}
function stepFrame(step){
  const frame=here(),count=frame.take.reviewSamples.length;
  const index=frame.index+step;
  if(index<0 || index>=count)
    parent.notify?.(count===1?"Only one frame saved":index<0?"First frame":"Last frame");
  playing=false;
  scrub(index);
}
// Keep the live view and the footer under the pointer between press and
// release. Only the changing readings should be replaced on clock ticks.
function refreshDisplay(lcd,markup){
  const template=document.createElement("template");
  template.innerHTML=markup;
  const display=lcd.firstElementChild, next=template.content.firstElementChild;
  display.className=next.className;
  display.style.cssText=next.style.cssText;
  display.replaceChildren(...next.childNodes);
}
function bindLcd(lcd, click){
  lcd.onclick=e=>{
    const button=e.target.closest("button");
    if(!button){
      if(!e.target.closest("input") && e.target.closest(".shot,.live"))softKey("ok");
      return;
    }
    if(button.disabled)return;
    const d=button.dataset;
    if(d.key)return softKey(d.key);
    if(d.turn)return turnWheel(Number(d.turn));
    click(d);
  };
  lcd.addEventListener("wheel",e=>{
    if(e.ctrlKey||e.metaKey)return;
    if(parent!==window && parent.handleScroll)return parent.handleScroll(e);
    e.preventDefault();
    const step=Math.sign(e.deltaY||e.deltaX);
    if(step)move(step);
  },{passive:false});
}
