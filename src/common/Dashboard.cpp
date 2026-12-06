#include "Dashboard.h"

#include "AppConfig.h"
#include <Update.h>
#if defined(RTK_BASE_FIRMWARE)
#include <ESPmDNS.h>
#endif

namespace
{
#if defined(RTK_BASE_FIRMWARE)
const char kFirmwareIdentity[] = "X20P-RTK-FW-IDENTITY:BASE:1";
#elif defined(RTK_ROVER_FIRMWARE)
const char kFirmwareIdentity[] = "X20P-RTK-FW-IDENTITY:ROVER:1";
#else
#error "Firmware role is required"
#endif

const char kDashboardPage[] PROGMEM = R"HTML(
<!doctype html>
<html lang="en">
<head>
  <meta charset="utf-8">
  <meta name="viewport" content="width=device-width,initial-scale=1">
  <title>RTK Link</title>
  <style>
    :root{color-scheme:dark;--bg:#0b1013;--card:#121a1f;--line:#243039;--text:#edf5f2;--muted:#8fa29d;--mint:#58d6a7;--amber:#f2bd66;--red:#ff7a78;--blue:#71b7ff}
    *{box-sizing:border-box} body{margin:0;background:radial-gradient(circle at 80% -10%,#17352f 0,transparent 32rem),var(--bg);color:var(--text);font:15px/1.45 system-ui,-apple-system,Segoe UI,sans-serif}
    main{width:min(940px,calc(100% - 28px));margin:0 auto;padding:38px 0 30px}body[data-role="base"] main{width:min(1800px,calc(100% - 28px))}body[data-role="rover"] main{width:min(1500px,calc(100% - 28px))} header{display:flex;align-items:flex-start;justify-content:space-between;gap:24px;margin-bottom:24px}
    .eyebrow{color:var(--mint);font-size:12px;font-weight:750;letter-spacing:.16em;text-transform:uppercase}.title{font-size:clamp(29px,6vw,48px);letter-spacing:-.045em;margin:4px 0 5px}.detail{color:var(--muted);max-width:660px}
    .pill{white-space:nowrap;border:1px solid var(--line);border-radius:999px;padding:8px 12px;background:#10171b;color:var(--muted)}.pill:before{content:"";display:inline-block;width:8px;height:8px;border-radius:50%;background:currentColor;margin-right:8px}.pill.ok{color:var(--mint)}.pill.warn{color:var(--amber)}.pill.bad{color:var(--red)}
    #cards{display:grid;grid-template-columns:repeat(2,minmax(0,1fr));gap:14px}body[data-role="base"] #content{display:grid;grid-template-columns:minmax(0,1fr) minmax(380px,440px);gap:14px;align-items:start}body[data-role="rover"] #content{display:grid;grid-template-columns:minmax(0,1fr) minmax(380px,440px);gap:14px;align-items:start}body[data-role="base"] #cards{grid-template-columns:repeat(3,minmax(0,1fr))}.card{background:color-mix(in srgb,var(--card) 94%,transparent);border:1px solid var(--line);border-radius:16px;padding:17px 18px;box-shadow:0 12px 32px #0004}.card h2{font-size:13px;letter-spacing:.1em;text-transform:uppercase;color:var(--muted);margin:0 0 12px}
    .row{display:flex;justify-content:space-between;align-items:baseline;gap:18px;padding:8px 0;border-top:1px solid #1d282f}.row:first-of-type{border:0}.label{color:var(--muted)}.value{text-align:right;font-variant-numeric:tabular-nums;overflow-wrap:anywhere}.value.ok{color:var(--mint)}.value.warn{color:var(--amber)}.value.bad{color:var(--red)}
    #sky-card{display:none;margin-top:14px}body[data-role="base"] #sky-card{margin-top:0}body[data-role="rover"] #sky-card{margin-top:0}.sky-head,.plot-head{display:flex;justify-content:space-between;gap:16px;align-items:baseline}.sky-head span,.plot-head span{color:var(--muted);font-size:13px}.sky-wrap{display:grid;place-items:center;min-height:320px}#sky{display:block;max-width:620px;width:100%;aspect-ratio:1}.legend{display:flex;justify-content:center;flex-wrap:wrap;gap:14px;color:var(--muted);font-size:12px}.legend i{display:inline-block;width:9px;height:9px;border-radius:50%;margin-right:5px}
    #drift-card{display:none;margin-top:14px}body[data-role="rover"] #drift-card{display:block}.plot-actions{display:flex;gap:8px;align-items:center}.plot-actions select,.plot-actions button{border:1px solid var(--line);border-radius:9px;background:#0e161a;color:var(--text);padding:7px 9px;font:inherit}.plot-actions button{cursor:pointer;color:var(--mint)}.plot-actions button:disabled{cursor:wait;color:var(--muted)}.drift-wrap{display:grid;place-items:center;min-height:350px;margin-top:8px}#drift{display:block;width:100%;max-width:620px;aspect-ratio:1}.plot-metrics{display:grid;grid-template-columns:repeat(3,minmax(0,1fr));gap:8px;margin-top:10px}.metric{border:1px solid #1d282f;border-radius:10px;padding:8px;text-align:center}.metric b{display:block;font-variant-numeric:tabular-nums}.metric span{display:block;color:var(--muted);font-size:11px;margin-top:2px}.plot-note{color:var(--muted);font-size:12px;margin-top:10px}
    #firmware-card{margin-top:14px}.firmware-form{display:grid;gap:10px}.firmware-form input[type=file]{width:100%;color:var(--muted);font:inherit}.firmware-form button{border:1px solid #39755f;border-radius:9px;background:#15372d;color:var(--mint);padding:9px 12px;font:inherit;font-weight:700;cursor:pointer}.firmware-form button:disabled{cursor:wait;opacity:.55}.upload-track{height:7px;overflow:hidden;border-radius:999px;background:#0b1114;border:1px solid var(--line)}#upload-progress{width:0;height:100%;background:var(--mint);transition:width .12s}.upload-status{min-height:1.4em;color:var(--muted);font-size:12px}
    footer{display:flex;justify-content:space-between;gap:20px;margin-top:16px;color:var(--muted);font-size:13px}.mono{font-family:ui-monospace,SFMono-Regular,Consolas,monospace}@media(max-width:1180px){body[data-role="base"] #content{display:block}body[data-role="base"] #sky-card{margin-top:14px}body[data-role="rover"] #content{display:block}body[data-role="rover"] #sky-card{margin-top:14px}}@media(max-width:1000px){body[data-role="base"] #cards{grid-template-columns:repeat(2,minmax(0,1fr))}}@media(max-width:680px){main{padding-top:24px}header{display:block}.pill{display:inline-block;margin-top:14px}#cards,body[data-role="base"] #cards{grid-template-columns:1fr}.sky-wrap{min-height:260px}.plot-head{display:block}.plot-actions{margin-top:10px}.plot-metrics{grid-template-columns:1fr}.metric b{font-size:12px}footer{display:block}footer span{display:block;margin-top:5px}}
  </style>
</head>
<body><main>
)HTML"
#if defined(RTK_BASE_FIRMWARE)
R"HTML(<style>
#survey-card{margin-top:14px}.survey-actions{display:grid;gap:10px}.survey-actions a{border:1px solid #39755f;border-radius:9px;background:#15372d;color:var(--mint);padding:9px 12px;text-align:center;text-decoration:none;font-weight:700}.survey-actions a:hover{background:#245442}.survey-actions a:focus-visible{outline:2px solid var(--text);outline-offset:3px}footer a{color:var(--mint)}
</style>)HTML"
#endif
R"HTML(
  <header><div><div class="eyebrow" id="role">RTK LINK</div><h1 class="title" id="name">Starting…</h1><div class="detail" id="detail">Waiting for the first live update.</div></div><div class="pill warn" id="state">Connecting</div></header>
  <div id="content"><section id="cards"></section><aside id="side">
  <article class="card" id="sky-card"><div class="sky-head"><h2>Satellite sky map</h2><span id="sky-status">Waiting for NAV-SAT</span></div><div class="sky-wrap"><canvas id="sky"></canvas></div><div class="legend"><span><i style="background:#58d6a7"></i>GPS</span><span><i style="background:#ff7a78"></i>GLONASS</span><span><i style="background:#71b7ff"></i>Galileo</span><span><i style="background:#d18cff"></i>BeiDou</span><span>Filled = used in navigation</span></div></article>
  <article class="card" id="drift-card"><div class="plot-head"><div><h2>Local ENU drift</h2><span id="drift-status">Waiting for a valid position origin</span></div><div class="plot-actions"><select id="drift-window" aria-label="Trace window"><option value="30">30 s</option><option value="120">2 min</option><option value="600">10 min</option></select><button id="zero-drift" type="button">Reset origin</button></div></div><div class="drift-wrap"><canvas id="drift"></canvas></div><div class="plot-metrics"><div class="metric"><b id="drift-current">--</b><span>Current E / N / U</span></div><div class="metric"><b id="drift-rms">--</b><span>2D RMS</span></div><div class="metric"><b id="drift-max">--</b><span>Max radius / span</span></div></div><div class="legend"><span><i style="background:#58d6a7"></i>RTK fixed</span><span><i style="background:#f2bd66"></i>RTK float</span><span><i style="background:#ff7a78"></i>No carrier fix</span></div><div class="plot-note">Relative repeatability about the selected origin; this is not an absolute-accuracy test.</div></article>
  <article class="card" id="firmware-card"><h2>Firmware update</h2><form class="firmware-form" id="firmware-form"><div class="plot-note" id="firmware-hint">Select this device's PlatformIO firmware.bin file.</div><input id="firmware-file" name="firmware" type="file" accept=".bin,application/octet-stream" required><button id="firmware-upload" type="submit">Upload and reboot</button><div class="upload-track"><div id="upload-progress"></div></div><div class="upload-status" id="upload-status">No file selected.</div></form></article>
)HTML"
#if defined(RTK_BASE_FIRMWARE)
R"HTML(<article class="card" id="survey-card"><h2>OPUS survey recording</h2><div class="survey-actions"><a href="/survey">Open survey page →</a><a href="/base-position">Base antenna position →</a></div></article>)HTML"
#endif
R"HTML(
  </aside></div>
  <footer><span>AP <b id="ssid">—</b> · <span id="ip" class="mono">—</span>
)HTML"
#if defined(RTK_BASE_FIRMWARE)
R"HTML( · <a href="/wiring.txt">Wiring schematic</a>)HTML"
#endif
R"HTML(</span><span><span id="clients">0</span> client(s) · uptime <span id="uptime">—</span></span></footer>
)HTML"
#if defined(RTK_BASE_FIRMWARE)
R"HTML(<script>document.querySelector('footer>span').firstChild.textContent='Wi-Fi ';document.getElementById('clients').nextSibling.textContent=' connected · uptime ';</script>)HTML"
#endif
R"HTML(
</main>
<script>
const schemas={
 base:[
  {title:'Base position',rows:[['Mode','position_mode'],['Startup setting','position_saved'],['Status','survey'],['Elapsed','survey_elapsed'],['Limits','survey_required'],['Position accuracy','mean_accuracy'],['Accuracy target','accuracy_target'],['Observations','observations'],['Timeout fallback','fallback']]},
  {title:'Estimated base pose',rows:[['Latitude','latitude'],['Longitude','longitude'],['Ellipsoid height','height'],['Last position update','position_age']]},
  {title:'GNSS receiver',rows:[['Connection','gnss'],['Navigation fix','fix'],['Satellites used','satellites'],['Horizontal accuracy','horizontal_accuracy'],['Vertical accuracy','vertical_accuracy'],['Position DOP','pdop'],['Antenna monitor','antenna'],['Configuration','config'],['Recovery','gnss_recovery'],['UART','gnss_uart']]},
  {title:'Receiver health',rows:[['CPU / memory / I/O','receiver_load'],['Receiver runtime','receiver_runtime'],['Warnings / errors','receiver_events'],['Valid UBX frames','ubx_frames'],['UBX errors','ubx_errors']]},
  {title:'Signal tracking',rows:[['Configured plan','signal_plan'],['L1','l1_signals'],['L2','l2_signals'],['L5','l5_signals'],['E6 / B3','l6_signals'],['Carriers used in navigation','navigation_carriers'],['Last signal report','signal_age']]},
  {title:'RF front end',rows:[['L1 RF block','rf_l1'],['L2 RF block','rf_l2'],['L5 RF block','rf_l5']]},
  {title:'Correction stream',rows:[['Profile','rtcm_profile'],['Frames generated','rtcm_generated'],['Bytes generated','rtcm_generated_bytes'],['MSM4 counts','rtcm_msm_counts'],['1005 / 1230 counts','rtcm_reference_counts'],['Last message','last_rtcm'],['Receiver RTCM age','source_correction_age'],['Receiver 1005 age','source_reference_age'],['Frames sent by radio','rtcm_frames'],['Radio correction age','correction_age'],['1005 TX age','rtcm_1005_age'],['1074 TX age','rtcm_1074_age'],['1084 TX age','rtcm_1084_age'],['1094 TX age','rtcm_1094_age'],['1124 TX age','rtcm_1124_age'],['1230 TX age','rtcm_1230_age'],['Pending queue','rtcm_queue'],['Superseded / stale','stale_rtcm'],['GNSS UART backlog','uart_backlog'],['Source CRC errors','source_crc_errors']]},
  {title:'LoRa transmitter',rows:[['Radio','radio'],['Channel','channel'],['Modem','modem'],['TX power','tx_power'],['TX load / rate','tx_load'],['Driver / radio','radio_reference'],['Packets sent','radio_packets'],['Send failures','send_failures']]}
 ],
 rover:[
  {title:'RTK solution',rows:[['Carrier solution','fix'],['Navigation fix','nav_fix'],['Differential','differential'],['Satellites used','satellites'],['Horizontal accuracy','horizontal_accuracy'],['Vertical accuracy','vertical_accuracy'],['Position DOP','pdop'],['X20P correction age','correction_age']]},
  {title:'RTK availability',rows:[['Tracking state','availability_state'],['Time in RTK fixed','rtk_fixed_time'],['Fix to float events','fix_to_float_events'],['Time in RTK float','rtk_float_time'],['Fix/float to below-float events','below_float_events'],['Time below RTK float','below_float_time'],['Corrections >15 s events','old_correction_events'],['Time with corrections >15 s','old_correction_time']]},
  {title:'Position',rows:[['Latitude','latitude'],['Longitude','longitude'],['MSL height','height'],['Ground speed','ground_speed'],['Position update','position_age']]},
  {title:'Local position',rows:[['Origin','drift_origin'],['East','local_east'],['North','local_north'],['Up','local_up'],['2D radius','local_radius'],['Retained samples','drift_samples'],['Last trace point','drift_age']]},
  {title:'GNSS receiver',rows:[['Connection','gnss'],['Configuration','config'],['Recovery','gnss_recovery'],['UART','gnss_uart'],['Pi output','pi_output'],['Satellite report','satellite_age'],['UBX errors','ubx_errors']]},
  {title:'Signal bands',rows:[['Configured plan','signal_plan'],['L1','l1_signals'],['L2','l2_signals'],['L5','l5_signals'],['E6 / B3','l6_signals'],['L1/L2/L5 participation','all_bands'],['Last signal report','signal_age']]},
  {title:'Correction stream',rows:[['Expected profile','rtcm_profile'],['RTCM transport age','transport_age'],['1005 transport age','rtcm_1005_age'],['1074 transport age','rtcm_1074_age'],['1084 transport age','rtcm_1084_age'],['1094 transport age','rtcm_1094_age'],['1124 transport age','rtcm_1124_age'],['1230 transport age','rtcm_1230_age'],['RTCM frames injected','rtcm_frames'],['RTCM bytes injected','rtcm_bytes'],['Last message','last_rtcm'],['Frame gaps','frame_gaps'],['Write failures','write_failures'],['CRC / rejected','correction_errors']]},
  {title:'LoRa receiver',rows:[['Radio','radio'],['Channel','channel'],['Modem','modem'],['Driver / radio','radio_reference'],['Pin mapping','radio_difference'],['Last packet','radio_packet_age'],['Last RSSI','rssi'],['Last SNR','snr'],['Packet rate','rx_rate'],['Packets received','radio_packets'],['PHY RX errors','phy_rx_errors'],['Duplicate fragments','duplicate_fragments'],['Reassembly drops','reassembly_drops']]}
 ]
};
const constellation={0:{p:'G',c:'#58d6a7'},1:{p:'S',c:'#f2bd66'},2:{p:'E',c:'#71b7ff'},3:{p:'B',c:'#d18cff'},5:{p:'Q',c:'#ff9f68'},6:{p:'R',c:'#ff7a78'},7:{p:'N',c:'#d6e46b'}};
let currentRole='',lastSky=null,lastTrackMeta=null,trackGeneration=null,lastTrackSeq=0,trackBusy=false,trackPoints=[],firmwareBusy=false;
function row(label,key,d){const value=d[key]??'—',tone=d[key+'_tone']||'';return `<div class="row"><span class="label">${label}</span><span class="value ${tone}">${value}</span></div>`}
function render(d){
 currentRole=d.role||'';
 document.body.dataset.role=currentRole;
 document.title=`${d.name||'RTK Link'} status`;document.getElementById('role').textContent=(d.role||'RTK').toUpperCase();document.getElementById('name').textContent=d.name||'RTK Link';document.getElementById('detail').textContent=d.detail||'';
 const state=document.getElementById('state');state.textContent=d.state||'Unknown';state.className=`pill ${d.state_tone||''}`;
 const groups=schemas[d.role]||[];document.getElementById('cards').innerHTML=groups.map(g=>`<article class="card"><h2>${g.title}</h2>${g.rows.map(r=>row(r[0],r[1],d)).join('')}</article>`).join('');
 document.getElementById('sky-card').style.display=(currentRole==='base'||currentRole==='rover')?'block':'none';
 document.getElementById('firmware-hint').textContent=`Select .pio/build/${currentRole||'device'}/firmware.bin. Wrong-role images are rejected.`;
 document.getElementById('ssid').textContent=d.ap_ssid||'—';document.getElementById('ip').textContent=d.ap_ip||'—';document.getElementById('clients').textContent=d.ap_clients??0;document.getElementById('uptime').textContent=d.uptime||'—';
}
async function refresh(){if(firmwareBusy)return;try{const response=await fetch('/api/status',{cache:'no-store'});if(!response.ok)throw Error(response.status);render(await response.json())}catch(error){const state=document.getElementById('state');state.textContent='Dashboard link lost';state.className='pill bad'}}
function drawSky(data){
 lastSky=data;const canvas=document.getElementById('sky'),wrap=canvas.parentElement,size=Math.max(250,Math.min(620,wrap.clientWidth)),dpr=window.devicePixelRatio||1;
 canvas.width=Math.round(size*dpr);canvas.height=Math.round(size*dpr);canvas.style.width=`${size}px`;canvas.style.height=`${size}px`;
 const ctx=canvas.getContext('2d');ctx.setTransform(dpr,0,0,dpr,0,0);ctx.clearRect(0,0,size,size);
 const cx=size/2,cy=size/2,r=size*.42;ctx.lineWidth=1;ctx.strokeStyle='#304049';ctx.fillStyle='#8fa29d';ctx.font='11px system-ui';ctx.textAlign='center';ctx.textBaseline='middle';
 for(const f of [1,.667,.333]){ctx.beginPath();ctx.arc(cx,cy,r*f,0,Math.PI*2);ctx.stroke()}
 ctx.beginPath();ctx.moveTo(cx-r,cy);ctx.lineTo(cx+r,cy);ctx.moveTo(cx,cy-r);ctx.lineTo(cx,cy+r);ctx.stroke();
 ctx.fillText('N',cx,cy-r-13);ctx.fillText('E',cx+r+13,cy);ctx.fillText('S',cx,cy+r+13);ctx.fillText('W',cx-r-13,cy);
 ctx.textAlign='left';ctx.fillText('30°',cx+4,cy-r*.667);ctx.fillText('60°',cx+4,cy-r*.333);ctx.textAlign='center';
 let used=0;for(const sat of data.satellites||[]){const info=constellation[sat.g]||{p:'?',c:'#f2bd66'},e=Math.max(0,Math.min(90,sat.e)),a=sat.a*Math.PI/180,rr=r*(90-e)/90,x=cx+rr*Math.sin(a),y=cy-rr*Math.cos(a),dot=4+Math.min(3,Math.max(0,(sat.c-20)/10));
  if(sat.u)used++;ctx.beginPath();ctx.arc(x,y,dot,0,Math.PI*2);ctx.fillStyle=sat.u?info.c:'#121a1f';ctx.strokeStyle=info.c;ctx.lineWidth=sat.u?1:1.5;ctx.fill();ctx.stroke();ctx.fillStyle='#edf5f2';ctx.font='10px ui-monospace,monospace';ctx.fillText(`${info.p}${sat.s}`,x,y-dot-7)}
 const age=data.age_ms==null?'waiting for receiver':`${(data.age_ms/1000).toFixed(1)} s old`;document.getElementById('sky-status').textContent=`${(data.satellites||[]).length} above horizon · ${used} used · ${age}`;
}
async function refreshSky(){if(firmwareBusy||(currentRole!=='base'&&currentRole!=='rover'))return;try{const response=await fetch('/api/sky',{cache:'no-store'});if(!response.ok)throw Error(response.status);drawSky(await response.json())}catch(error){document.getElementById('sky-status').textContent='Sky-map data unavailable'}}
function distanceText(value){const a=Math.abs(value);if(a<1)return `${(value*100).toFixed(a<.1?1:0)} cm`;return `${value.toFixed(a<10?2:1)} m`}
function niceExtent(value){const v=Math.max(.02,value),power=Math.pow(10,Math.floor(Math.log10(v))),fraction=v/power;return (fraction<=1?1:fraction<=2?2:fraction<=5?5:10)*power}
function solutionColor(solution){return solution===2?'#58d6a7':solution===1?'#f2bd66':'#ff7a78'}
function drawDrift(meta=lastTrackMeta){
 lastTrackMeta=meta;const canvas=document.getElementById('drift'),wrap=canvas.parentElement,size=Math.max(250,Math.min(620,wrap.clientWidth)),dpr=window.devicePixelRatio||1;
 canvas.width=Math.round(size*dpr);canvas.height=Math.round(size*dpr);canvas.style.width=`${size}px`;canvas.style.height=`${size}px`;
 const ctx=canvas.getContext('2d');ctx.setTransform(dpr,0,0,dpr,0,0);ctx.clearRect(0,0,size,size);ctx.font='11px system-ui';ctx.textAlign='center';ctx.textBaseline='middle';
 const status=document.getElementById('drift-status'),current=document.getElementById('drift-current'),rmsEl=document.getElementById('drift-rms'),maxEl=document.getElementById('drift-max');
 if(!meta||!meta.origin_ready){const have=meta?.origin_samples??0,need=meta?.origin_required??50;status.textContent=`Acquiring valid-position origin ${have} / ${need}`;current.textContent=rmsEl.textContent=maxEl.textContent='--';ctx.fillStyle='#8fa29d';ctx.fillText('Hold the rover still through 5 seconds of valid GNSS positions',size/2,size/2);return}
 const windowSeconds=Number(document.getElementById('drift-window').value)||30,latestTime=trackPoints.length?trackPoints[trackPoints.length-1][1]:0,cutoff=latestTime-windowSeconds*1000,points=trackPoints.filter(point=>point[1]>=cutoff);
 if(!points.length){status.textContent='Origin ready; waiting for trace samples';current.textContent=rmsEl.textContent=maxEl.textContent='--';ctx.fillStyle='#8fa29d';ctx.fillText('Waiting for position samples',size/2,size/2);return}
 let sumRadiusSquared=0,maxRadius=0,maxAbs=.02,minE=Infinity,maxE=-Infinity,minN=Infinity,maxN=-Infinity;
 for(const point of points){const e=point[2],n=point[3],radius=Math.hypot(e,n);sumRadiusSquared+=radius*radius;maxRadius=Math.max(maxRadius,radius);maxAbs=Math.max(maxAbs,Math.abs(e),Math.abs(n));minE=Math.min(minE,e);maxE=Math.max(maxE,e);minN=Math.min(minN,n);maxN=Math.max(maxN,n)}
 const extent=niceExtent(maxAbs*1.12),margin=36,plotSize=size-margin-14,left=(size-plotSize)/2,top=12,cx=left+plotSize/2,cy=top+plotSize/2,half=plotSize/2,mapX=e=>cx+e/extent*half,mapY=n=>cy-n/extent*half;
 ctx.strokeStyle='#25343c';ctx.lineWidth=1;for(let i=-2;i<=2;i++){const x=cx+i*plotSize/4,y=cy+i*plotSize/4;ctx.beginPath();ctx.moveTo(x,top);ctx.lineTo(x,top+plotSize);ctx.stroke();ctx.beginPath();ctx.moveTo(left,y);ctx.lineTo(left+plotSize,y);ctx.stroke()}
 ctx.strokeStyle='#53666f';ctx.beginPath();ctx.moveTo(left,cy);ctx.lineTo(left+plotSize,cy);ctx.moveTo(cx,top);ctx.lineTo(cx,top+plotSize);ctx.stroke();ctx.fillStyle='#8fa29d';ctx.fillText('N +',cx,top-4);ctx.fillText('E +',left+plotSize+10,cy);ctx.fillText(distanceText(extent),left+plotSize-22,cy+13);ctx.fillText(distanceText(extent),cx+28,top+10);
 const step=Math.max(1,Math.floor(points.length/1200));let previous=points[0];for(let index=step;index<points.length;index+=step){const point=points[index];ctx.strokeStyle=solutionColor(point[5]);ctx.lineWidth=1.6;ctx.beginPath();ctx.moveTo(mapX(previous[2]),mapY(previous[3]));ctx.lineTo(mapX(point[2]),mapY(point[3]));ctx.stroke();previous=point}
 const last=points[points.length-1];ctx.fillStyle=solutionColor(last[5]);ctx.beginPath();ctx.arc(mapX(last[2]),mapY(last[3]),4,0,Math.PI*2);ctx.fill();ctx.strokeStyle='#edf5f2';ctx.stroke();ctx.strokeStyle='#edf5f2';ctx.beginPath();ctx.moveTo(cx-5,cy);ctx.lineTo(cx+5,cy);ctx.moveTo(cx,cy-5);ctx.lineTo(cx,cy+5);ctx.stroke();
 const rms=Math.sqrt(sumRadiusSquared/points.length),span=Math.hypot(maxE-minE,maxN-minN),age=meta.age_ms==null?'no live point':`${(meta.age_ms/1000).toFixed(1)} s old`;status.textContent=`${points.length} samples | ${age} | axes +/- ${distanceText(extent)}`;current.textContent=`E ${distanceText(last[2])} / N ${distanceText(last[3])} / U ${distanceText(last[4])}`;rmsEl.textContent=distanceText(rms);maxEl.textContent=`${distanceText(maxRadius)} / ${distanceText(span)}`;
}
async function refreshTrack(){if(firmwareBusy||currentRole!=='rover'||trackBusy)return;trackBusy=true;try{const response=await fetch(`/api/track?since=${lastTrackSeq}`,{cache:'no-store'});if(!response.ok)throw Error(response.status);const data=await response.json();if(trackGeneration!==null&&data.generation!==trackGeneration){trackPoints=[];lastTrackSeq=0}trackGeneration=data.generation;for(const point of data.points||[]){if(point[0]>lastTrackSeq)trackPoints.push(point)}lastTrackSeq=Math.max(lastTrackSeq,data.latest_seq||0);if(trackPoints.length>6000)trackPoints.splice(0,trackPoints.length-6000);drawDrift(data)}catch(error){document.getElementById('drift-status').textContent='Local trace unavailable'}finally{trackBusy=false}}
document.getElementById('drift-window').addEventListener('change',()=>drawDrift());
document.getElementById('zero-drift').addEventListener('click',async event=>{const button=event.currentTarget;button.disabled=true;try{const response=await fetch('/api/track/zero',{method:'POST',cache:'no-store'});if(!response.ok)throw Error(response.status);trackPoints=[];lastTrackSeq=0;trackGeneration=null;lastTrackMeta=null;drawDrift({origin_ready:false,origin_samples:0,origin_required:50});await refreshTrack()}catch(error){document.getElementById('drift-status').textContent='Could not reset origin'}finally{button.disabled=false}});
document.getElementById('firmware-form').addEventListener('submit',event=>{event.preventDefault();const file=document.getElementById('firmware-file').files[0],button=document.getElementById('firmware-upload'),bar=document.getElementById('upload-progress'),status=document.getElementById('upload-status');if(!file||!file.name.toLowerCase().endsWith('.bin')){status.textContent='Select a PlatformIO firmware.bin file.';status.style.color='var(--red)';return}firmwareBusy=true;button.disabled=true;status.style.color='var(--amber)';status.textContent=`Uploading ${file.name}...`;const data=new FormData();data.append('firmware',file,file.name);const request=new XMLHttpRequest();request.open('POST','/update');request.upload.onprogress=e=>{if(e.lengthComputable){const percent=Math.round(e.loaded*100/e.total);bar.style.width=`${percent}%`;status.textContent=`Uploading ${percent}%...`}};request.onload=()=>{if(request.status===200){bar.style.width='100%';status.style.color='var(--mint)';status.textContent='Update accepted. Rebooting; reconnect in a few seconds...';setTimeout(()=>location.reload(),8000)}else{firmwareBusy=false;button.disabled=false;status.style.color='var(--red)';status.textContent=`Update failed: ${request.responseText||request.status}`}};request.onerror=()=>{firmwareBusy=false;button.disabled=false;status.style.color='var(--red)';status.textContent='Upload connection failed; the existing firmware is unchanged.'};request.send(data)});
window.addEventListener('resize',()=>{if(lastSky)drawSky(lastSky);if(lastTrackMeta)drawDrift(lastTrackMeta)});
refresh().then(()=>{refreshSky();refreshTrack()});setInterval(refresh,1000);setInterval(refreshSky,5000);setInterval(refreshTrack,250);
</script></body></html>
)HTML";
} // namespace

JsonWriter::JsonWriter(size_t reserveBytes)
{
  _json.reserve(reserveBytes);
  _json = '{';
}

String JsonWriter::quoted(const String &value)
{
  String escaped;
  escaped.reserve(value.length() + 8);
  escaped += '"';
  for (size_t i = 0; i < value.length(); ++i)
  {
    const char c = value[i];
    switch (c)
    {
    case '"':
      escaped += F("\\\"");
      break;
    case '\\':
      escaped += F("\\\\");
      break;
    case '\n':
      escaped += F("\\n");
      break;
    case '\r':
      escaped += F("\\r");
      break;
    case '\t':
      escaped += F("\\t");
      break;
    default:
      if (static_cast<uint8_t>(c) >= 0x20)
        escaped += c;
      break;
    }
  }
  escaped += '"';
  return escaped;
}

void JsonWriter::prefix(const char *key)
{
  if (!_first)
    _json += ',';
  _first = false;
  _json += quoted(key);
  _json += ':';
}

void JsonWriter::add(const char *key, const String &value)
{
  prefix(key);
  _json += quoted(value);
}

void JsonWriter::add(const char *key, const char *value)
{
  add(key, String(value == nullptr ? "" : value));
}

void JsonWriter::add(const char *key, bool value)
{
  prefix(key);
  _json += value ? F("true") : F("false");
}

void JsonWriter::add(const char *key, uint32_t value)
{
  prefix(key);
  _json += String(value);
}

void JsonWriter::add(const char *key, int32_t value)
{
  prefix(key);
  _json += String(value);
}

void JsonWriter::add(const char *key, float value, uint8_t decimals)
{
  prefix(key);
  _json += String(value, static_cast<unsigned int>(decimals));
}

String JsonWriter::finish()
{
  if (!_finished)
  {
    _json += '}';
    _finished = true;
  }
  return _json;
}

Dashboard::Dashboard() : _server(80)
{
}

bool Dashboard::begin(const char *roleName,
                      StatusProvider provider,
                      SkyProvider skyProvider,
                      TrackProvider trackProvider,
                      TrackResetHandler trackResetHandler)
{
  _provider = provider;
  _skyProvider = skyProvider;
  _trackProvider = trackProvider;
  _trackResetHandler = trackResetHandler;
  const bool isBase = roleName != nullptr && String(roleName).equalsIgnoreCase("Base");
  const bool isRover = roleName != nullptr && String(roleName).equalsIgnoreCase("Rover");
  if (isBase)
  {
    _ssid = appcfg::kBaseAccessPointSsid;
  }
  else if (isRover)
  {
    _ssid = appcfg::kRoverAccessPointSsid;
  }
  else
  {
    const uint64_t chipId = ESP.getEfuseMac();
    char suffix[7];
    snprintf(suffix, sizeof(suffix), "%06lX", static_cast<unsigned long>(chipId & 0xFFFFFFUL));
    _ssid = String("RTK-") + roleName + '-' + suffix;
  }

  WiFi.mode(WIFI_AP);
  WiFi.setSleep(false);
#if defined(RTK_BASE_FIRMWARE)
  const IPAddress apAddress(192, 168, 4, 1);
  const bool addressConfigured = WiFi.softAPConfig(apAddress, apAddress, IPAddress(255, 255, 255, 0));
#endif
  const char *password = isBase ? appcfg::kBaseAccessPointPassword
                                : (isRover ? appcfg::kRoverAccessPointPassword
                                           : appcfg::kAccessPointPassword);
  _started = WiFi.softAP(_ssid.c_str(),
                         password,
                         appcfg::kAccessPointChannel,
                         false,
                         appcfg::kAccessPointMaxClients);
#if defined(RTK_BASE_FIRMWARE)
  _started = _started && addressConfigured;
#endif

  _server.on("/", HTTP_GET, [this]() {
    _server.sendHeader("Cache-Control", "no-store");
    _server.send_P(200, "text/html", kDashboardPage);
  });
  _server.on("/api/status", HTTP_GET, [this]() {
    _server.sendHeader("Cache-Control", "no-store, max-age=0");
    _server.send(200, "application/json", _provider == nullptr ? String("{}") : _provider());
  });
  _server.on("/api/sky", HTTP_GET, [this]() {
    _server.sendHeader("Cache-Control", "no-store, max-age=0");
    _server.send(200, "application/json", _skyProvider == nullptr ? String("{\"age_ms\":null,\"satellites\":[]}") : _skyProvider());
  });
  _server.on("/api/track", HTTP_GET, [this]() {
    _server.sendHeader("Cache-Control", "no-store, max-age=0");
    const uint32_t since = _server.hasArg("since")
                               ? static_cast<uint32_t>(strtoul(_server.arg("since").c_str(), nullptr, 10))
                               : 0;
    _server.send(200,
                 "application/json",
                 _trackProvider == nullptr
                     ? String("{\"origin_ready\":false,\"points\":[]}")
                     : _trackProvider(since));
  });
  _server.on("/api/track/zero", HTTP_POST, [this]() {
    if (_trackResetHandler != nullptr)
      _trackResetHandler();
    _server.sendHeader("Cache-Control", "no-store, max-age=0");
    _server.send(200, "application/json", "{\"ok\":true}");
  });
  _server.on(
      "/update",
      HTTP_POST,
      [this]() {
        const bool success = !_updateFailed && _updateBytes > 0 && !Update.hasError();
        const String response = success
                                    ? String("{\"ok\":true,\"message\":\"Rebooting\"}")
                                    : String("{\"ok\":false,\"message\":\"") +
                                          (_updateError.isEmpty() ? "Firmware write failed" : _updateError) +
                                          "\"}";
        _server.sendHeader("Cache-Control", "no-store");
        _server.sendHeader("Connection", "close");
        _server.send(success ? 200 : 500, "application/json", response);
        if (success)
        {
          _restartPending = true;
          _restartAtMs = millis() + 1000;
        }
      },
      [this]() {
        HTTPUpload &upload = _server.upload();
        if (upload.status == UPLOAD_FILE_START)
        {
          _updateFailed = false;
          _updateIdentityFound = false;
          _updateBytes = 0;
          _updateIdentityMatched = 0;
          _updateError = "";
          String filename = upload.filename;
          filename.toLowerCase();
#if defined(RTK_BASE_FIRMWARE)
          if (_updateAllowed && !_updateAllowed())
          {
            _updateFailed = true;
            _updateError = "Finish the recording, download or SD operation before updating firmware";
          }
          else
#endif
          if (!filename.endsWith(".bin"))
          {
            _updateFailed = true;
            _updateError = "Select a .bin firmware image";
          }
          else if (!Update.begin(UPDATE_SIZE_UNKNOWN))
          {
            _updateFailed = true;
            _updateError = "Could not start firmware update";
            Update.printError(Serial);
          }
          else
          {
            Serial.printf("Firmware upload started: %s\n", upload.filename.c_str());
          }
        }
        else if (upload.status == UPLOAD_FILE_WRITE && !_updateFailed)
        {
          for (size_t index = 0; index < upload.currentSize && !_updateIdentityFound; ++index)
          {
            const char byte = static_cast<char>(upload.buf[index]);
            if (byte == kFirmwareIdentity[_updateIdentityMatched])
            {
              ++_updateIdentityMatched;
              if (_updateIdentityMatched == sizeof(kFirmwareIdentity) - 1)
                _updateIdentityFound = true;
            }
            else
            {
              _updateIdentityMatched = byte == kFirmwareIdentity[0] ? 1 : 0;
            }
          }
          const size_t written = Update.write(upload.buf, upload.currentSize);
          _updateBytes += written;
          if (written != upload.currentSize)
          {
            _updateFailed = true;
            _updateError = "Firmware flash write failed";
            Update.printError(Serial);
            Update.abort();
          }
        }
        else if (upload.status == UPLOAD_FILE_END)
        {
          if (!_updateFailed && !_updateIdentityFound)
          {
            _updateFailed = true;
            _updateError = "Wrong firmware role or missing identity marker";
            Update.abort();
          }
          else if (_updateFailed || _updateBytes == 0 || !Update.end(true))
          {
            _updateFailed = true;
            if (_updateError.isEmpty())
              _updateError = "Firmware image validation failed";
            Update.printError(Serial);
            Update.abort();
          }
          else
          {
            Serial.printf("Firmware upload complete: %u bytes\n",
                          static_cast<unsigned int>(_updateBytes));
          }
        }
        else if (upload.status == UPLOAD_FILE_ABORTED)
        {
          _updateFailed = true;
          _updateError = "Firmware upload was aborted";
          Update.abort();
          Serial.println("Firmware upload aborted");
        }
      });
  _server.onNotFound([this]() {
    _server.sendHeader("Location", "/");
    _server.send(302, "text/plain", "");
  });
  _server.begin();
#if defined(RTK_BASE_FIRMWARE)
  if (_started && MDNS.begin("rtk-base"))
    MDNS.addService("http", "tcp", 80);
#endif
  return _started;
}

void Dashboard::handle()
{
  _server.handleClient();
  if (_restartPending && static_cast<int32_t>(millis() - _restartAtMs) >= 0)
  {
    delay(50);
    ESP.restart();
  }
}

String Dashboard::uptimeText(uint32_t uptimeMs)
{
  const uint32_t totalSeconds = uptimeMs / 1000;
  const uint32_t days = totalSeconds / 86400;
  const uint8_t hours = (totalSeconds / 3600) % 24;
  const uint8_t minutes = (totalSeconds / 60) % 60;
  const uint8_t seconds = totalSeconds % 60;
  char text[32];
  if (days > 0)
    snprintf(text, sizeof(text), "%lu d %02u:%02u:%02u", static_cast<unsigned long>(days), hours, minutes, seconds);
  else
    snprintf(text, sizeof(text), "%02u:%02u:%02u", hours, minutes, seconds);
  return String(text);
}

String Dashboard::ageText(uint32_t lastEventMs, uint32_t nowMs)
{
  if (lastEventMs == 0)
    return String("Never");
  const uint32_t ageMs = nowMs - lastEventMs;
  if (ageMs < 10000)
    return String(ageMs / 1000.0F, 1) + F(" s ago");
  if (ageMs < 60000)
    return String(ageMs / 1000) + F(" s ago");
  return String(ageMs / 60000) + F(" min ago");
}
