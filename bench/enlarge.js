// Learned 2x enlargement against a plain stretch, at half resolution, on 2 threads: match with the full picture, flicker (error in how much pixels change from
// frame to frame), time, ms showing it (pr), and whether enlarging only what changed gives the same bytes. node bench/enlarge.js [scenes]
import p from './browser.js'; import { serve } from '../server.js';
const s=await serve(8451), b=await p.launch({executablePath:process.env.CHROME||'/usr/bin/chromium',args:['--no-first-run','--disable-gpu'],protocolTimeout:600000}),out={};
for(const n of (process.argv[2]||'gallery,bottle,stage,dense,product').split(',')){const g=await b.newPage();g.on('pageerror',e=>console.log(e.message));await g.goto('http://localhost:8451/bench.html');await g.waitForFunction('window.ready');
out[n]=await g.evaluate(async n=>{const{PaoRenderer}=await import('/lib/paorender.js'),{scenes}=await import('./scenes.js'),R={};
const sc=await scenes[n].make(),W=1280,H=720,mk=async(k,o)=>{const r=await PaoRenderer.create({threads:2});r.targetMs=0;r.budget=0;Object.assign(r,o);r.setSize(W,H,false);r.toneMapping=sc.toneMapping??0;sc.update(1);await r.render(sc.scene,sc.camera);await r.lodsReady();r._setPixels(k);r._resize=()=>{};return r};
const px=r=>{const c=new OffscreenCanvas(W,H).getContext('2d');c.imageSmoothingEnabled=true;c.imageSmoothingQuality='low';c.drawImage(r.domElement,0,0,W,H);return c.getImageData(0,0,W,H).data},psnr=(a,b)=>{let e=0;for(let i=0;i<a.length;i++)e+=(a[i]-b[i])**2;return 10*Math.log10(65025/(e/a.length*4/3))};
const full=await mk(1,{}),V={old:[.5,{upscale:false,detail:0}],new:[.5,{}],'old .59':[.59375,{upscale:false,detail:0}]};
for(const v in V)V[v].push(await mk(...V[v]));
const q={},f={},t={};let pf,pp={},m=0,d=0;for(const v in V){q[v]=[];f[v]=[];t[v]=[]}
for(let i=0;i<24;i++){sc.update(3+i/30);await full.render(sc.scene,sc.camera);const F=px(full);for(const v in V){const r=V[v][2];await r.render(sc.scene,sc.camera);if(i>3)t[v].push(r.info.total);(R.pr??={})[v]=((R.pr[v]??0)+r.info.present/20);const P=px(r);q[v].push(psnr(P,F));if(i){let e=0,c=0;for(let k=0;k<P.length;k++){const a=F[k]-pf[k],b=P[k]-pp[v][k];e+=(a-b)**2}f[v].push(Math.sqrt(e/P.length*4/3))}pp[v]=P}pf=F}
// changed-only enlarging must equal a fresh one
const A=V.new[2],B=await mk(.5,{});sc.update(3+23/30);await B.render(sc.scene,sc.camera);const x=A.ctx.getImageData(0,0,W,H).data,y=B.ctx.getImageData(0,0,W,H).data;for(let k=0;k<x.length;k++)if(x[k]!==y[k])d++;
const av=a=>a.reduce((x,y)=>x+y)/a.length,md=a=>a.sort((x,y)=>x-y)[a.length>>1];for(const v in V)R[v]=av(q[v]).toFixed(1)+' dB, flicker '+av(f[v]).toFixed(2)+', '+md(t[v]).toFixed(1)+' ms';R.wrong=d;return R},n);await g.close();}
for(const n in out)console.log(n,JSON.stringify(out[n]));await b.close();s.close();
