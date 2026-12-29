'use strict';
/* Подключает HTML-игру к нативному ядру (звук, касания, матч, Wi-Fi). Сам HTML не меняется. */
(()=>{
const A=window.AndroidApp;if(!A)return;
const b64=u8=>{let s='';for(let i=0;i<u8.length;i+=32768)s+=String.fromCharCode.apply(null,u8.subarray(i,i+32768));return btoa(s)};
const unb64=s=>Uint8Array.from(atob(s),c=>c.charCodeAt(0));

/* ---------- настройки устройства ---------- */
if(S.mt===undefined)S.mt='1';
const part=n=>[...document.querySelectorAll('#set section')].find(x=>x.firstElementChild.textContent===n);
const gfx=part('Графика');
gfx.querySelectorAll('select,[data-c="fps"]').forEach(e=>e.closest('label').classList.add('hide'));
$('#au')?.closest('label').classList.add('hide');
gfx.insertAdjacentHTML('beforeend','<label class="f">Поточность <select id="mtm"><option value="1">Многопоточный</option><option value="0">Однопоточный</option></select></label>');
$('#mtm').value=S.mt;$('#mtm').onchange=e=>{S.mt=e.target.value;save()};
part('Общее').insertAdjacentHTML('beforeend','<p class="sub">Если при 3–4 пальцах касания сбрасываются, выключите в телефоне жест «снимок экрана тремя пальцами».</p>');

/* ---------- запуск матча ---------- */
let handed=null,native=false,loading='',run=0,sentSkin,dirty=true;
const sync={mine:false,theirs:false};
const webDraw=draw,webResume=resume,webMenu=toMenu,webPause=pause;

function backdrop(){
 const pic=(ch.bg||ch.vid&&!S.novid)&&!S.nobg;
 if(!!pic!==shown){shown=!!pic;$('#bgd').style.display=shown?'block':'none';dirty=true}
 const moving=!S.nobg&&((ch.sb&&!S.nosb)||(ch.vid&&!S.novid));
 if(!dirty&&!moving&&!loading)return;
 dirty=!!loading;
 g.clearRect(0,0,W,H);
 if(!pic){g.fillStyle='#000';g.fillRect(0,0,W,H)}
 if(loading){g.fillStyle='#fff';g.font='700 26px system-ui';g.textAlign='center';g.fillText(loading,W/2,H*.45);return}
 scene(native?A.songTime():0);
}
draw=()=>{
 if(state!=='play'&&state!=='pause'){dirty=true;return webDraw()}
 if(lanes!==handed){handed=lanes;begin()}
 backdrop();
};
addEventListener('resize',()=>dirty=true);

async function sendSkin(){
 sentSkin=skin;A.imageClear();if(!skin)return;
 ['note','head','body','key','keyD','hit'].forEach((group,gi)=>skin[group].forEach((im,i)=>{
  if(!im)return;
  const k=Math.min(1,1024/im.width,2048/im.height),c=document.createElement('canvas');
  c.width=Math.max(1,im.width*k|0);c.height=Math.max(1,im.height*k|0);
  c.getContext('2d').drawImage(im,0,0,c.width,c.height);
  A.image(gi*4+i,c.toDataURL('image/png').split(',')[1]);
 }));
}
function sendSample(buf){
 const n=Math.min(buf.length,buf.sampleRate*10),out=new Int16Array(n),k=1/buf.numberOfChannels;
 for(let c=0;c<buf.numberOfChannels;c++){const d=buf.getChannelData(c);for(let i=0;i<n;i++)out[i]+=clamp(d[i],-1,1)*32767*k}
 return A.sampleAdd(b64(new Uint8Array(out.buffer)),buf.sampleRate);
}
async function begin(){
 const id=++run,c=ch,i=cur,track=TRACKS[i];
 native=false;loading='Загрузка…';dirty=true;
 A.stopGame();
 ctx.suspend();if(src){try{src.stop()}catch(e){}src=null}
 try{
  A.matchBegin();
  if(skin!==sentSkin)await sendSkin();
  const ids=new Map(),sample=b=>{if(!b)return -1;if(!ids.has(b))ids.set(b,sendSample(b));return ids.get(b)};
  const notes=[];
  for(const n of c.notes)notes.push(n.l,n.t,n.e||0,n.hold?1:0,n.h||0,sample((n.s&&c.smp&&c.smp[n.s])||hs));
  A.sampleGain(S.hv);
  if(track.file){
   const z=await unzip(track.file),data=new Uint8Array(await z[(c.kv.AudioFilename||'').toLowerCase()]());
   for(let o=0;o<data.length;o+=393216)A.audioChunk(b64(data.subarray(o,o+393216)));
   if(id!==run)return;
   if(!A.audioDecode())throw new Error('audio');
  }else A.builtinMusic(i);
  if(id!==run)return;
  const sv=S.nosv?[]:(c.sv||[]).flatMap(s=>[s.t,s.p,s.m]);
  if(!A.chart(JSON.stringify({notes,sv,od:c.od??8,end:c.end,rate:c.rate||1,hv:S.hv})))throw new Error('chart');
 }catch(e){
  console.error(e);
  if(id===run){toMenu();alert('Не удалось загрузить трек')}
  return;
 }
 if(D&&D.mode==='net'&&link&&net===link){
  loading='Ждём соперника…';sync.mine=true;A.lanSend(JSON.stringify({k:'rdy'}));startTogether();
 }else{
  // по кодам и по IP: общий старт с браузером и другими телефонами
  loading='Ждём соперника…';dirty=true;
  if(!window.bmSync(ms=>launch(String(BigInt(A.nowNs())+BigInt(Math.round(ms*1e6))))))launch('');
 }
}
function launch(startNs){
 loading='';native=true;dirty=true;sync.mine=sync.theirs=false;
 A.launch(JSON.stringify({start:startNs,off:S.off,nofail:S.nofail||!!D,classic:S.sm==='classic',duel:!!(D&&D.mode==='net'),
  speed:S.speed,lw:S.lw,fx:S.fx,hp:S.hp,nh:S.nh,cy:S.cy,jy:S.jy,full:!!S.full,particles:!!ch.bg&&!S.nobg,
  mt:S.mt!=='0',cover:!!S.lc,fps:S.fc!==false,vol:S.vol??1,mv:S.mv??1,keys:S.keys.map(k=>k.replace(/Key|Digit/,'')).join('\n')}));
}
function startTogether(){
 if(!(D&&D.host&&sync.mine&&sync.theirs&&state==='play'))return;
 const at=String(BigInt(A.nowNs())+3000000000n);
 A.lanSend(JSON.stringify({k:'at',t:at}));launch(at);
}
function leaveNative(){run++;native=false;loading='';handed=lanes;sync.mine=sync.theirs=false;A.stopGame()}
toMenu=()=>{leaveNative();webMenu();ctx&&ctx.resume()};
pause=()=>{
 if(state!=='play')return;
 if(!D){if(!native)return toMenu();A.pauseGame();webPause();return}
 webPause();                       // дуэль: первое нажатие спрашивает, второе выходит
 if(state==='play')A.armExit();
};
resume=()=>{
 if(!native)return webResume();
 if(state!=='pause')return;
 $('#pause').classList.add('hide');state='play';A.resumeGame();
};

/* ---------- что присылает приложение ---------- */
const app=window.__bm={
 done(r){
  if(!native)return;
  native=false;loading='';
  score=r.score;maxc=r.maxc;judged=r.judged;accPts=r.accPts;hp=r.hp;cnt=r.cnt;errs=r.errs.map(([d,i])=>[d,0,i]);
  state='play';ctx.resume();window.__std=r.std;finish(r.failed);delete window.__std;
 },
 tick(s){score=s;if(D)A.setOpponent(D.peer|0)},
 pause(){                          // приложение свернули: соло и «по очереди» встают на паузу
  if(state!=='play'||!native||(D&&D.mode==='net'))return;
  A.pauseGame();state='pause';$('#pause').classList.remove('hide');
 },
 leftByApp(){if(D&&D.mode==='net'&&(state==='play'||state==='pause')){send({k:'left'});D.busy=false;toMenu()}},
 back(){
  const open=s=>{const e=$(s);return !!e&&!e.classList.contains('hide')};
  if(open('#mtv')){show('#mtv',false);return true}
  if(open('#pro')){closePro();return true}
  if(state==='play'){pause();return true}
  if(state==='pause'){resume();return true}
  if(open('#set')){closeSet();return true}
  if(state==='end'){toMenu();return true}
  if(open('#duel')){$('#duel [data-m="close"]').click();return true}
  for(const s of['#ms','#card'])if($(s).classList.contains('open')){$(s).classList.remove('open');return true}
  if(open('#lob'))return true;    // из лобби выходят кнопкой «Выйти»
  if(open('#menu')){$('#foot [data-go="home"]').click();return true}
  return false;
 }
};

/* ---------- Wi-Fi без кодов: тот же протокол дуэли и очереди, что и в HTML ---------- */
let link=null;
function channel(){
 let up=false;
 const c={get readyState(){return up?'open':'closed'},bufferedAmount:0,
  send:d=>A.lanSend(typeof d==='string'?d:'B'+b64(new Uint8Array(d))),
  close:()=>{up=false;A.lanClose()},
  up(){up=true;c.onopen()},down(){up=false}};
 return c;
}
function begin2(host){
 quit();sync.mine=sync.theirs=false;
 D={mode:'net',host,peer:0};link=channel();pc=link;wire(link);
 $('#found').innerHTML='';
}
$('#s-lan').insertAdjacentHTML('afterbegin','<button class="b" data-wifi="host">Создать игру</button><button class="b" data-wifi="find">Найти игру</button><div id="found"></div>');
$('#lanweb').textContent='Телефоны в одной Wi-Fi сети находят друг друга сами. Для игры с ПК нужен адрес сервера basket-server.py:';
$('#duel').addEventListener('click',e=>{
 const d=e.target.dataset;
 if(d.wifi==='host'){
  begin2(true);const code=String(1000+Math.random()*9000|0);
  if(!A.lanHost(code))return say('Не удалось открыть сеть.');
  say(`Ждём второй телефон. Код ${code}. На нём нажмите «Wi-Fi: найти игру». IP этого телефона: ${A.addresses()}`);
 }
 if(d.wifi==='find'){begin2(false);say('Ищем игру в этой сети…');A.lanFind()}
 if(d.ip){say('Подключаемся… Подтвердите на первом телефоне.');A.lanJoin(d.ip,+d.port)}
});
app.found=hosts=>{
 if(!D||D.host)return;
 if(!hosts.length)return say('Никого не нашли. Нужна одна Wi-Fi сеть или точка доступа одного из телефонов.');
 if(hosts.length===1){say('Нашли. Подтвердите на первом телефоне.');return A.lanJoin(hosts[0].ip,hosts[0].port)}
 $('#found').innerHTML=hosts.map(h=>`<button class="b o" data-ip="${esc(h.ip)}" data-port="${+h.port}">${esc(h.name)} · код ${esc(h.code)}</button>`).join('');
 say('Выберите игру.');
};
const ping=()=>{for(let i=0;i<20;i++)setTimeout(()=>A.lanPing(),i*120)};
app.line=s=>{
 if(!link||net!==link)return;
 const [cmd,name]=s.split('\t');
 if(cmd==='hello'&&D.host){
  if(link.readyState==='open')return;
  if(confirm(`Подключить «${name}»?`)){A.lanSend('welcome\t'+A.deviceName());link.up()}
  else{A.lanSend('no');quit();say('Подключение отклонено.')}
 }else if(cmd==='welcome'&&!D.host){link.up();ping()}
 else if(cmd==='no'){quit();say('Первый телефон отклонил подключение.')}
 else if(s[0]==='B')link.onmessage({data:unb64(s.slice(1)).buffer});
 else if(s[0]==='{'){
  const m=JSON.parse(s);
  if(m.k==='rdy'){sync.theirs=true;startTogether()}
  else if(m.k==='at'){if(sync.mine&&state==='play')launch(String(BigInt(m.t)-BigInt(A.lanOffset())))}
  else{
   if(m.k==='go'){sync.mine=sync.theirs=false;if(!D.host)ping()}
   link.onmessage({data:s});
   if(m.k==='left'&&loading&&state==='play'){D.busy=false;toMenu();status('Соперник вышел из матча.')}
  }
 }
};
app.closed=()=>{
 if(!link||net!==link)return;
 if(link.readyState!=='open'){quit();return say('Не удалось подключиться. Проверьте сеть.')}
 const waiting=state==='play'&&loading;
 link.down();link.onclose();link=null;
 if(waiting)toMenu();
};

/* ---------- сохранение файлов (конфиг, профиль, .osz) ---------- */
// Файл запоминается при создании ссылки: страница может отозвать URL раньше, чем он будет прочитан.
window.showSaveFilePicker=undefined;   // в WebView оставляет пустые файлы, сохраняем через приложение
const blobs=new Map(),mk=URL.createObjectURL.bind(URL),click=HTMLAnchorElement.prototype.click;
URL.createObjectURL=o=>{const u=mk(o);if(o instanceof Blob){blobs.set(u,o);if(blobs.size>40)blobs.delete(blobs.keys().next().value)}return u};
HTMLAnchorElement.prototype.click=function(){
 const blob=this.download&&blobs.get(this.href);
 if(!blob)return click.call(this);
 const name=this.download;
 blob.arrayBuffer().then(b=>{   // кусками: большая карта одной строкой не влезает в память
  const u=new Uint8Array(b);A.saveBegin();
  for(let i=0;i<u.length;i+=393216)A.saveChunk(b64(u.subarray(i,i+393216)));
  A.saveFile(name);
 });
};
})();
