
const $=id=>document.getElementById(id);
const hist=[], maxHist=80;
$('addr').textContent='http://'+location.hostname+'/';

function valid(s){return !!s&&(s.temperature>0.1||s.humidity>0.1||s.co2_ppm>0||s.tvoc_ppb>0||s.smoke_raw>0||s.door_open||s.gas_alarm||s.smoke_alarm||s.temp_alarm)}
function pct(v){return Math.max(0,Math.min(100,Math.round(v||0)))}
function avg(a,k){return a.length?a.reduce((n,x)=>n+(x[k]||0),0)/a.length:0}
function std(a,k,m){return a.length>1?Math.sqrt(a.reduce((n,x)=>n+Math.pow((x[k]||0)-m,2),0)/a.length):0}
function eventLine(t,msg){const e=document.createElement('div');e.className='event';e.innerHTML='<b>'+t+'</b><span>'+msg+'</span>';$('events').prepend(e);while($('events').children.length>8)$('events').lastChild.remove()}
function bar(id,v,c){const p=pct(v);$('e'+id).textContent=p+'%';$('f'+id).style.width=p+'%';$('f'+id).style.background=c}
function baseRisk(s,k,scale){const base=hist.slice(0,-1);if(base.length<8)return 0;const m=avg(base,k),d=Math.max(std(base,k,m),scale);return pct(Math.abs((s[k]||0)-m)/d*18)}
function draw(){
 const c=$('chart'),x=c.getContext('2d'),w=c.width,h=c.height,p=32;
 x.clearRect(0,0,w,h);x.strokeStyle='#183653';x.lineWidth=1;x.font='12px Microsoft YaHei';x.fillStyle='#8faac4';
 for(let i=0;i<5;i++){const y=p+i*(h-p*2)/4;x.beginPath();x.moveTo(p,y);x.lineTo(w-p,y);x.stroke()}
 [['temperature','#00c2d6',0,60],['co2_ppm','#f6a623',350,2000],['smoke_raw','#ff4d5e',0,4095]].forEach(([k,c,min,max])=>{
  x.strokeStyle=c;x.lineWidth=2;x.beginPath();
  hist.forEach((d,i)=>{const xx=p+i*Math.max(1,(w-p*2)/Math.max(1,maxHist-1));const yy=h-p-(Math.max(min,Math.min(max,d[k]||0))-min)/(max-min)*(h-p*2);i?x.lineTo(xx,yy):x.moveTo(xx,yy)});
  x.stroke();
 });
 x.fillText('温度 / CO₂ / 烟雾 · 最近 '+hist.length+' 次采样',p,18);
}
function updateBase(s){
 if(hist.length<8){$('baseState').textContent='学习中';$('baseExplain').textContent='采样不足';return 0}
 const base=hist.slice(0,-1),t=avg(base,'temperature'),c=avg(base,'co2_ppm'),sm=avg(base,'smoke_raw');
 const r=Math.max(baseRisk(s,'temperature',1.5),baseRisk(s,'co2_ppm',80),baseRisk(s,'smoke_raw',80));
 $('baseTemp').textContent=t.toFixed(1)+' ℃';$('baseCo2').textContent=Math.round(c)+' ppm';$('baseSmoke').textContent=Math.round(sm);
 $('baseState').textContent=r>55?'偏移明显':'稳定';$('baseState').style.color=r>55?'#f6a623':'#2ecc71';
 $('baseExplain').textContent=r>55?'当前环境偏离历史基线':'环境接近历史基线';
 return r;
}
async function refreshStatus(){
 try{
  const s=await fetch('/api/status',{cache:'no-store'}).then(r=>r.json());
  $('door').textContent=s.door_open?'已开门':'已锁门';
  $('fan').textContent=s.fan_on?'运行':'关闭';
  $('buzzer').textContent=s.buzzer_on?'告警中':'关闭';
  if(!valid(s)){
   $('riskScore').textContent='--';$('riskState').textContent='待采样';$('riskReason').textContent='传感器未接入或暂无有效数据';
   ['temp','hum','co2','smoke'].forEach(id=>$(id).textContent='--');
   return;
  }
  hist.push({...s,t:Date.now()});while(hist.length>maxHist)hist.shift();
  $('temp').textContent=(s.temperature||0).toFixed(1)+' ℃';$('hum').textContent=Math.round(s.humidity||0)+' %';$('co2').textContent=(s.co2_ppm||0)+' ppm';$('smoke').textContent=s.smoke_raw||0;
  const sr=pct((s.gas_alarm?45:0)+(s.smoke_alarm?40:0)+(s.temp_alarm?25:0));
  const br=updateBase(s),vr=0,fr=pct(sr*.55+br*.25+vr*.20);
  bar('Sensor',sr,'#ff4d5e');bar('Base',br,'#f6a623');bar('Vision',vr,'#00c2d6');bar('Fuse',fr,'#ff4d5e');
  $('riskScore').textContent=fr+'%';$('riskState').textContent=fr>=70?'告警':fr>=35?'预警':'正常';$('riskState').style.color=fr>=70?'#ff4d5e':fr>=35?'#f6a623':'#2ecc71';
  $('riskReason').textContent=fr>=35?'风险来自传感器阈值或基线偏移':'多源证据未发现明显异常';
  draw();
 }catch(e){eventLine('连接异常','无法读取 P4 状态，请确认手机与 P4 在同一热点/局域网')}
}
async function act(cmd){
 const name={door_open:'临时开门',door_close:'立即锁门',fan_on:'打开风扇',fan_off:'关闭风扇',buzzer_on:'蜂鸣告警',buzzer_off:'关闭蜂鸣'}[cmd]||cmd;
 $('actState').textContent='执行中';
 try{await fetch('/api/action?cmd='+encodeURIComponent(cmd),{cache:'no-store'});eventLine('远程处置',name+' 已下发');$('actState').textContent='已下发';setTimeout(refreshStatus,350)}
 catch(e){eventLine('远程处置',name+' 下发失败');$('actState').textContent='失败'}
}
refreshStatus();
setInterval(refreshStatus,3000);
