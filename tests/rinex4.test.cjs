'use strict';
const {test}=require('node:test');
const assert=require('node:assert/strict');
const {Converter}=require('../web/rinex.js');
const {epoch,frame}=require('./rinex.test.cjs');

// Expected fields come from IGS RINEX 4.00 tables A2/A3/14 and the
// X20P RAWX signal identifiers, independently of the converter's column plan.
const fields={G:['C1C','L1C','D1C','S1C','C2L','L2L','D2L','S2L','C5Q','L5Q','D5Q','S5Q'],J:['C1E','L1E','D1E','S1E']};
function sample(tow=604799.004,week=2435) {
  return epoch(tow,{week,records:[{sv:3,sig:0},{sv:3,sig:3},{sv:3,sig:7},{gnss:5,sv:3,sig:12}]});
}
test('RINEX 4.00 fixed columns encode GPS L1/L2/L5 and QZSS L1 C/B',()=>{
  const c=new Converter({version:'4.00',types:fields});
  const body=c.push(sample()), h=c.header({marker:'BASE',antenna:'SFESPK6618H NONE'}).split('\n').slice(0,-1);
  assert(h.every(l=>l.length===80));
  assert.equal(h[0].slice(0,9),'     4.00');assert.equal(h[0][20],'O');assert.equal(h[0][40],'M');
  assert.equal(h[1].slice(60).trim(),'PGM / RUN BY / DATE');
  assert.equal(h.at(-1).slice(60).trim(),'END OF HEADER');
  assert.equal(h.find(l=>l[0]==='J'&&l.includes('SYS / # / OBS TYPES')).slice(0,60).trimEnd(),'J    4 C1E L1E D1E S1E');
  const rows=body.split('\n');
  assert.equal(rows[0],'> 2026 09 12 23 59 59.0040000  0  2');
  const expected='  21400000.125   112345678.5001      -1234.500          45.000  ';
  assert.equal(rows[1],'G03'+expected.repeat(3));
  assert.equal(rows[2],'J03'+expected);
  assert.equal(c.filename('BASE','session_RINEX4_00'),'session_RINEX4_00.rnx');
  assert.equal(c.stats.unsupportedSignals,0);
});
test('RINEX 4 QZSS code is version scoped and cannot leak into RINEX 3',()=>{
  const q=epoch(100,{records:[{gnss:5,sv:3,sig:12}]});
  const r3=new Converter({version:'3.04'}),r4=new Converter({version:'4.00'});
  assert.equal(r3.push(q),'');assert.equal(r3.stats.unsupportedSignals,1);
  assert(r4.push(q).includes('J03'));assert.deepEqual(r4.observationTypes.J,['C1E','L1E','D1E','S1E']);
  assert.throws(()=>new Converter({version:'3.04',types:{J:['C1E']}}),/Invalid observation/);
  assert.throws(()=>new Converter({version:'4.02'}),/Unsupported RINEX version/);
  assert.equal(new Converter().version,'3.04');
});
test('RINEX 4 streaming preserves week rollover, measurement precision and loss of lock',()=>{
  const first=sample(),second=sample(.004,2436);
  const payload=Buffer.from(second.subarray(6,-2));payload.writeUInt16LE(0,16+3*32+24);
  const bytes=Buffer.concat([first,frame(2,0x15,payload)]);
  const complete=new Converter({version:'4.00',types:fields}), expected=complete.push(bytes);
  for(const chunkSize of [1,7,31,128,bytes.length-1]) {
    const c=new Converter({version:'4.00',types:fields});let body='';
    for(let i=0;i<bytes.length;i+=chunkSize)body+=c.push(bytes.subarray(i,i+chunkSize));
    assert.equal(body,expected);assert.equal(c.pending.length,0);assert.equal(c.stats.gaps,0);
  }
  const lines=expected.split('\n');
  assert.equal(lines[3],'> 2026 09 13 00 00  0.0040000  0  2');
  assert.equal(lines[4][33],' ');assert.equal(lines[5][33],'1');
});
