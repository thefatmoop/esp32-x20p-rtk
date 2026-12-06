const assert = require('node:assert/strict');
const {test} = require('node:test');
const {Converter} = require('../web/rinex.js');
const {epoch, frame} = require('./rinex.test.cjs');
const records = [{sv:3,sig:0},{sv:3,sig:3}];
const fixture = (tow, opts={}) => epoch(tow,{records,lock:64500,...opts});
// Independent fixed-column RINEX 2 reader for one-satellite fixture epochs.
function parse(body) {
  const rows=body.trimEnd().split('\n'), result=[];
  for(let i=0;i<rows.length;i+=3) {
    const fields=(rows[i+1].padEnd(80)+rows[i+2].padEnd(80)).match(/.{16}/g).slice(0,8);
    result.push({time:rows[i].slice(0,26).trim().split(/\s+/).map(Number),
      fields:fields.map(f=>({value:f.slice(0,14).trim()?Number(f.slice(0,14)):null,flags:f.slice(14)}))});
  }
  return result;
}
test('positive and negative clock offsets adjust time, code and both L2 signals with RAWX precision',()=>{
  for(const offset of [.001,-.005,0]) for(const sig of [3,4]) {
    const tow=432030+offset, raw=fixture(tow,{records:[records[0],{sv:3,sig}]}),
      c=new Converter({version:'2.11',interval:30}), r=parse(c.push(raw))[0];
    assert.equal(r.time[5],30); assert.equal(c.exportStats.first,2435*604800+432030);
    assert.equal(c.stats.first,2435*604800+tow);
    // These source values come from the fixture, not another converter.
    const dt=tow-432030;
    const expected=[21400000.125-dt*299792458,112345678.5-dt*1575420000,-1234.5,45,
      21400000.125-dt*299792458,112345678.5-dt*1227600000,-1234.5,45];
    r.fields.forEach((f,i)=>assert(Math.abs(f.value-expected[i])<=.00051));
    assert.equal(r.fields[1].flags,'1 ');assert.equal(r.fields[5].flags,'1 ');
    assert.equal(c.exportStats.clockAdjustedEpochs,offset?1:0);
    assert.equal(c.exportStats.maxClockOffsetSeconds,Math.abs(dt));
    for(const label of ['TIME OF FIRST OBS','TIME OF LAST OBS']) {
      const row=c.header().split('\n').find(r=>r.slice(60).trim()===label);
      assert.equal(Number(row.slice(30,43)),30);
    }
    assert.match(c.header(),/Clock alignment: time, code and phase adjusted together/);
  }
});
test('clock alignment preserves missing, invalid and non-finite code/phase independently',()=>{
  for(const track of [0,1,2,3,7,15]) for(const cpStd of [2,15]) {
    const raw=fixture(432000.001,{track,cpStd}), plain=new Converter({version:'2.11',interval:30,clockAlign:false}),
      aligned=new Converter({version:'2.11',interval:30});
    const before=parse(plain.push(raw))[0],after=parse(aligned.push(raw))[0];
    after.fields.forEach((f,i)=>{assert.equal(f.value===null,before.fields[i].value===null);assert.equal(f.flags,before.fields[i].flags);});
  }
  const payload=Buffer.from(fixture(432000.001).subarray(6,-2));
  payload.writeDoubleLE(NaN,16);payload.writeDoubleLE(Infinity,16+8);
  const out=parse(new Converter({version:'2.11',interval:30}).push(frame(2,0x15,payload)))[0];
  assert.equal(out.fields[0].value,null);assert.equal(out.fields[1].value,null);
});
test('alignment across GPS week rollover updates header and RINEX filename date',()=>{
  const c=new Converter({version:'2.11',interval:30});
  let body=c.push(fixture(604799.995));
  body+=c.push(fixture(30.001,{week:2436}));
  assert.deepEqual(parse(body).map(r=>r.time),[[26,9,13,0,0,0],[26,9,13,0,0,30]]);
  assert.deepEqual(c.firstCalendar,[2026,9,13,0,0,0]);
  assert.equal(c.exportStats.last-c.exportStats.first,30);
  assert.equal(c.filename(),'BASE256a.26o');
});
test('streamed aligned output retains intervening slips and matches the WebUI two-pass writer',()=>{
  const chunks=[];
  for(let t=0;t<=90;t++)chunks.push(fixture(432000+t+.001,{lock:t===17?0:64500,cpStd:t===30?15:2}));
  const raw=Buffer.concat(chunks),scan=new Converter({version:'2.11',interval:30}),body=scan.push(raw),
    writer=new Converter({version:'2.11',interval:30,compact:true,types:scan.observationTypes});
  let streamed='';for(let i=0;i<raw.length;i+=131)streamed+=writer.push(raw.subarray(i,i+131));
  assert.equal(streamed,body);assert.deepEqual(writer.exportStats,scan.exportStats);
  const rows=parse(body);assert.deepEqual(rows.map(r=>r.fields[1].value===null),[false,true,false,false]);
  assert.deepEqual(rows.map(r=>r.fields[1].flags),['1 ','  ','1 ','  ']);
  assert.equal(scan.stats.gaps,0);assert.equal(scan.exportStats.epochs,4);
});
test('original epochs and RINEX 3/4 remain native; unsuitable alignment settings fail',()=>{
  for(const version of ['2.11','3.04','4.00']) {
    const c=new Converter({version});c.push(fixture(432000.001));
    assert.equal(c.clockAlign,false);assert(Math.abs(c.firstCalendar[5]-.001)<1e-9);
  }
  for(const version of ['3.04','4.00'])assert.equal(new Converter({version,interval:30}).clockAlign,false);
  for(const options of [{version:'3.04',interval:30,clockAlign:true},{version:'2.11',clockAlign:true},{clockAlign:'yes'}])
    assert.throws(()=>new Converter(options),/Clock alignment/);
  const c=new Converter({version:'2.11',interval:30});c.push(fixture(432029.999));
  assert.throws(()=>c.push(fixture(432030.001)),/same epoch/);
});

test('10-second export aligns all six samples per minute and carries slips across omitted/blank phases',()=>{
  const chunks=[];
  for(let t=0;t<=60;t++)chunks.push(fixture(432000+t+.001,{lock:t===17?0:64500,cpStd:t===30?15:2}));
  const raw=Buffer.concat(chunks),scan=new Converter({version:'2.11',interval:10}),body=scan.push(raw),
    writer=new Converter({version:'2.11',interval:10,compact:true,types:scan.observationTypes});
  let streamed='';for(let i=0;i<raw.length;i+=137)streamed+=writer.push(raw.subarray(i,i+137));
  assert.equal(streamed,body);assert.deepEqual(writer.exportStats,scan.exportStats);
  const rows=parse(body);
  assert.deepEqual(rows.map(r=>r.time.slice(-2)),[[0,0],[0,10],[0,20],[0,30],[0,40],[0,50],[1,0]]);
  assert.deepEqual(rows.map(r=>r.fields[1].flags),['1 ','  ','1 ','  ','1 ','  ','  ']);
  assert.equal(rows[3].fields[1].value,null);
  assert.equal(scan.stats.epochs,61);assert.equal(scan.stats.gaps,0);
  assert.equal(scan.exportStats.epochs,7);assert.equal(scan.exportStats.clockAdjustedEpochs,7);
  assert.match(scan.header(),/10\.000\s+INTERVAL/);
});
