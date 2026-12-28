// Writes pairs of full and half-size frames of all test scenes: node tools/upscale/export.mjs <folder>
import p from '../../bench/browser.js'; import fs from 'node:fs'; import { serve } from '../../server.js';
const D=process.argv[2].replace(/\/?$/,'/'), s=await serve(8449), b=await p.launch({executablePath:'/usr/bin/chromium',args:['--no-first-run','--disable-gpu'],protocolTimeout:600000});
const names='gallery,simple,product,hidden,dense,glass,bottle,fox,leaves,stage,room,lantern'.split(',');
for(const n of names){const g=await b.newPage();await g.exposeFunction('save',(f,x)=>fs.writeFileSync(D+f,Buffer.from(x,'base64')));await g.goto('http://localhost:8449/bench.html');await g.waitForFunction('window.ready');
await g.evaluate(async n=>{const{PaoRenderer}=await import('/lib/paorender.js'),{scenes}=await import('./scenes.js'),r=await PaoRenderer.create(),sc=await scenes[n].make();r.setSize(1280,720,false);r.targetMs=0;r.upscale=false;r.toneMapping=sc.toneMapping??0;sc.update(1);await r.render(sc.scene,sc.camera);await r.lodsReady();r._resize=()=>{};
const b64=u=>{let s='';for(let i=0;i<u.length;i+=32768)s+=String.fromCharCode(...u.subarray(i,i+32768));return btoa(s)};
for(let i=0;i<8;i++){sc.update(2+i*2.7);for(const[k,d]of[[1,0],[.5,0],[.5,1]]){r._setPixels(k);r.detail=d;await r.render(sc.scene,sc.camera);const w=r.w,h=r.h,q=r.ctx.getImageData(0,0,w,h).data,o=new Uint8Array(w*h*3);for(let a=0,c=0;a<q.length;a+=4){o[c++]=q[a];o[c++]=q[a+1];o[c++]=q[a+2]}await save(n+'_'+i+'_'+k+'_'+d+'.rgb',b64(o))}}},n);await g.close();console.log(n);}
await b.close();s.close();
