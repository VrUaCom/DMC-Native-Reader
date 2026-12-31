#pragma once

// The page a phone gets from phone_camera.cpp: a surface for fingers. It only
// reports them; what they mean is decided by touch.cpp here.

#include <string_view>

namespace dmcresource::spider::phone {

inline constexpr std::string_view kPhonePage = R"page(<!doctype html>
<html lang="en"><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1,maximum-scale=1,user-scalable=no,viewport-fit=cover">
<title>DMC Native Reader camera</title>
<style>
html,body{margin:0;height:100%;background:#0b0b0e;color:#ebebee;font:16px system-ui,sans-serif;overscroll-behavior:none}
body{display:flex;flex-direction:column;-webkit-user-select:none;user-select:none;-webkit-touch-callout:none}
#say{padding:max(14px,env(safe-area-inset-top)) 16px 10px;font-weight:600}
#pad{flex:1;margin:0 12px;border:1px solid #333342;border-radius:14px;background:#121216;touch-action:none;display:flex;align-items:center;justify-content:center;text-align:center;line-height:1.7;color:#a6a6b2}
#pad.on{border-color:#78aaff}
#pad{position:relative;overflow:hidden}#view{position:absolute;inset:0;width:100%;height:100%;object-fit:contain;pointer-events:none}
.row{display:flex;gap:12px;padding:12px 12px 0}
.row:last-of-type{padding-bottom:max(14px,env(safe-area-inset-bottom))}
button,a{flex:1;min-height:48px;border:1px solid #333342;border-radius:12px;background:#1a1a22;color:#ebebee;font:inherit}
a{display:flex;align-items:center;justify-content:center;text-align:center;text-decoration:none;padding:4px 10px;box-sizing:border-box}
#ask{flex:1;display:flex;flex-direction:column;justify-content:center;gap:14px;padding:0 16px}
#ask button,#ask a{flex:none;min-height:64px}
#ask p{margin:0 4px 10px;color:#a6a6b2;line-height:1.5}
.off{display:none!important}
</style>
<div id="say" role="status">How do you want to move the camera?</div>
<div id="ask">
<button id="fingers">With my fingers, here</button><p>This page is a surface for your fingers. Nothing is installed.</p>
<a class="reader">In my hand, with the Reader app</a><p>Walk and turn: this phone or tablet is the camera and shows what it sees. No file is needed here, only DMC Native Reader 2.0.4 or newer.</p>
</div>
<div id="pad" class="off"><div>One finger: turn<br>Two fingers: move, pinch to zoom, twist<br>One held, one sliding: come closer</div><img id="view" class="off" alt="What the camera sees"></div>
<div class="row off"><button id="back" aria-label="The motion before">⏮</button><button id="play" aria-label="Play or stop">⏯</button><button id="next" aria-label="The next motion">⏭</button></div>
<div class="row off"><button id="reset">Reset view</button><a class="reader">In my hand</a><button id="end">End</button></div>
<script>
"use strict";
const say=document.getElementById("say"),pad=document.getElementById("pad");
const code=location.pathname,store="nr"+code;
let key=null,state="",queue=[],busy=false,fails=0,last=0;
try{key=sessionStorage.getItem(store)}catch(e){}
const fingers=new Map(),names=new Map();
const text={asking:"Allow this phone on the other screen",on:"Your fingers move the camera",ended:"The session has ended",moved:"The Reader on this phone is the camera now"};
const over=()=>state==="ended"||state==="moved";
function links(path){for(const a of document.querySelectorAll("a.reader"))a.href="dmcreader://join/"+location.host+path}
function pad_on(){document.getElementById("ask").className="off";for(const e of [pad,...document.querySelectorAll(".row")])e.classList.remove("off")}
function show(s){if(s===state)return;state=s;say.textContent=text[s]||s;pad.className=s==="on"?"on":"";if(over()){try{sessionStorage.removeItem(store)}catch(e){}}}
function put(phase,id){let line=phase+" "+id+" "+Math.round(performance.now()+1);for(const [i,p] of fingers)line+=" "+i+" "+Math.round(p[0]*10)+" "+Math.round(p[1]*10);
 const at=queue.length-1;if(phase===1&&at>=0&&queue[at][0]===1)queue[at]=[1,line];else queue.push([phase,line]);send()}
async function send(){if(busy||!key||over())return;busy=true;const now=queue;queue=[];last=performance.now();
 try{const box=pad.getBoundingClientRect();
  const r=await fetch("/s/"+key,{method:"POST",body:Math.round(box.width)+" "+Math.round(box.height)+"\n"+now.map(m=>m[1]).join("\n"),signal:AbortSignal.timeout?AbortSignal.timeout(4000):undefined});
  fails=0;show(r.ok?await r.text():"ended")}
 catch(e){if(++fails>1){state="";say.textContent="No connection. Trying again…"}}
 busy=false;if(queue.length&&fails===0)send()}
function at(e){const b=pad.getBoundingClientRect();return[e.clientX-b.left,e.clientY-b.top]}
function name(e){if(!names.has(e.pointerId)){let n=0;while([...names.values()].includes(n))n++;names.set(e.pointerId,n)}return names.get(e.pointerId)}
pad.addEventListener("pointerdown",e=>{e.preventDefault();try{pad.setPointerCapture(e.pointerId)}catch(x){}const n=name(e);fingers.set(n,at(e));put(0,n)});
pad.addEventListener("pointermove",e=>{if(!names.has(e.pointerId))return;const n=name(e);fingers.set(n,at(e));put(1,n)});
function up(e){if(!names.has(e.pointerId))return;const n=name(e);if(e.type==="pointerup")fingers.set(n,at(e));put(e.type==="pointerup"?2:3,n);
 if(e.type==="pointerup")fingers.delete(n);else fingers.clear();names.delete(e.pointerId);if(e.type!=="pointerup")names.clear()}
pad.addEventListener("pointerup",up);pad.addEventListener("pointercancel",up);
for(const t of ["touchstart","touchmove","contextmenu","gesturestart"])document.addEventListener(t,e=>{if(!(e.target instanceof HTMLButtonElement))e.preventDefault()},{passive:false});
document.addEventListener("visibilitychange",()=>{if(document.hidden&&fingers.size){fingers.clear();names.clear();put(3,0)}});
document.getElementById("reset").onclick=()=>{queue.push([9,"r"]);send()};
for(const [id,what] of [["play","p"],["next","n"],["back","b"]])document.getElementById(id).onclick=()=>{queue.push([9,what]);send()};
document.getElementById("end").onclick=()=>{queue.push([9,"e"]);send()};
let seen=0,url=null;const view=document.getElementById("view");
async function look(){let pause=250;if(key&&state==="on"&&!document.hidden){try{const r=await fetch("/s/"+key,{method:"POST",body:"P1\n"+seen+" "+Math.min(1280,Math.round(Math.max(pad.clientWidth,pad.clientHeight)*(window.devicePixelRatio||1)))});
  if(r.ok){const all=new Uint8Array(await r.arrayBuffer()),end=all.indexOf(10);pause=12;if(end>0&&all.length>end+1){seen=parseInt(new TextDecoder().decode(all.subarray(0,end)))||0;
   const fresh=URL.createObjectURL(new Blob([all.subarray(end+1)],{type:"image/jpeg"})),old=url;url=fresh;view.src=fresh;view.className="";try{await view.decode()}catch(e){}if(old)URL.revokeObjectURL(old)}}}catch(e){}}
 setTimeout(look,pause)}
look();
setInterval(()=>{if(performance.now()-last>(state==="on"?900:400))send()},200);
links(code);
if(key){links("/s/"+key);pad_on();send()}
document.getElementById("fingers").onclick=async()=>{pad_on();say.textContent="Connecting…";
 try{const r=await fetch(code+"/join",{method:"POST"});if(!r.ok){show("ended");say.textContent="This code was already used. Make a new one.";return}
  key=await r.text();links("/s/"+key);try{sessionStorage.setItem(store,key)}catch(e){}show("asking")}
 catch(e){say.textContent="No connection. Scan the code again."}};
</script></html>
)page";

inline constexpr std::string_view kPhoneGone = R"page(<!doctype html>
<html lang="en"><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>DMC Native Reader camera</title>
<body style="background:#0b0b0e;color:#ebebee;font:18px system-ui,sans-serif;padding:24px">This code is no longer valid. Make a new one in the Reader and scan it.</body></html>
)page";

}  // namespace dmcresource::spider::phone
