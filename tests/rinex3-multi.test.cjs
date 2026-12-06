const assert = require('node:assert/strict');
const {test} = require('node:test');
const {Converter} = require('../web/rinex.js');
const {epoch, frame} = require('./rinex.test.cjs');

// Explicit expected RINEX IDs/codes, checked against the X20P interface manual.
const signals = [
  [0,3,0,'G03','1C'], [0,3,3,'G03','2L'], [0,3,4,'G03','2S'], [0,3,6,'G03','5I'], [0,3,7,'G03','5Q'],
  [6,3,0,'R03','1C',12], [6,3,2,'R03','2C',12],
  [2,3,0,'E03','1C'], [2,3,1,'E03','1B'], [2,3,3,'E03','5I'], [2,3,4,'E03','5Q'],
  [2,3,5,'E03','7I'], [2,3,6,'E03','7Q'], [2,3,8,'E03','6B'], [2,3,9,'E03','6C'], [2,3,10,'E03','6A'],
  [3,6,0,'C06','2I'], [3,1,1,'C01','2I'], [3,6,2,'C06','7I'], [3,1,3,'C01','7I'],
  [3,6,4,'C06','6I'], [3,1,10,'C01','6I'], [3,6,5,'C06','1P'], [3,6,6,'C06','1D'],
  [3,6,7,'C06','5P'], [3,6,8,'C06','5D'],
  [5,3,0,'J03','1C'], [5,3,1,'J03','1Z'], [5,3,4,'J03','2S'], [5,3,5,'J03','2L'],
  [5,3,8,'J03','5I'], [5,3,9,'J03','5Q'], [1,131,0,'S31','1C'], [7,3,0,'I03','5A']
];
function mixed(tow, list = signals, lock = 64500) {
  const p = Buffer.from(epoch(tow, {records: list.map(([gnss,sv,sig]) => ({gnss,sv,sig})), lock}).subarray(6,-2));
  list.forEach((s,i) => {
    p[16+32*i+23] = s[5] ?? 7;
    p.writeDoubleLE(22000000+i,16+32*i); p.writeDoubleLE(110000000+i+.125,24+32*i);
  });
  return frame(2,0x15,p);
}
function readHeader(header) {
  const types = {}; let sys;
  for (const row of header.split('\n').slice(0,-1)) {
    assert.equal(row.length,80);
    if (row.slice(60).trim() !== 'SYS / # / OBS TYPES') continue;
    if (row[0] !== ' ') { sys=row[0]; types[sys]={count:Number(row.slice(3,6)),codes:[]}; }
    types[sys].codes.push(...row.slice(7,60).trim().split(/\s+/));
  }
  for (const item of Object.values(types)) assert.equal(item.count,item.codes.length);
  return types;
}
test('all mapped signals, satellite IDs, header continuations and native phases are correct', () => {
  const c=new Converter(), body=c.push(mixed(518399.004));
  const types=readHeader(c.header());
  const rows=Object.fromEntries(body.split('\n').slice(1,-1).map(row=>[row.slice(0,3),row]));
  assert.equal(body.slice(32,35),'  8'); assert.equal(c.header()[40],'M');
  signals.forEach(([, , ,id,sig],i)=>{
    const row=rows[id], type=types[id[0]].codes;
    assert.equal(row.length,3+16*type.length);
    const value=k=>Number(row.slice(3+16*type.indexOf(k+sig),17+16*type.indexOf(k+sig)));
    assert.equal(value('C'),22000000+i); assert.equal(value('L'),110000000+i+.125);
    assert.equal(value('D'),-1234.5); assert.equal(value('S'),45);
  });
  assert.equal(c.stats.gpsSatellites,1); assert.equal(c.stats.dualSatellites,1);
  assert.equal(c.stats.satellites,8); assert.equal(c.stats.unsupportedSignals,0);
  const phases=c.header().split('\n').filter(l=>l.includes('SYS / PHASE SHIFT'));
  assert.equal(phases.length,Object.values(types).reduce((n,t)=>n+t.count/4,0));
  assert(phases.every(l=>l.slice(6,14)===' 0.00000'));
  // All systems share RAWX's GPS time; do not offset BeiDou or GLONASS epochs.
  assert(body.startsWith('> 2026 09 11 23 59 59.0040000'));
});
test('GLONASS slot header wraps eight per line and preserves signed channel numbers', () => {
  const list=Array.from({length:11},(_,i)=>[6,i+1,0,'R'+String(i+1).padStart(2,'0'),'1C',i%14]);
  const c=new Converter(); c.push(mixed(100,list));
  const h=c.header(), slots=h.split('\n').filter(l=>l.includes('GLONASS SLOT / FRQ #'));
  assert.equal(slots.length,2); assert.equal(slots[0].slice(0,3),' 11'); assert.equal(slots[1].slice(0,3),'   ');
  assert.equal(slots.map(l=>l.slice(3,60)).join(' ').trim().split(/\s+/).length,22);
  assert(slots[0].includes('R01 -7')); assert(slots[1].includes('R11  3'));
  const bias=h.split('\n').find(l=>l.includes('GLONASS COD/PHS/BIS'));
  assert.equal(bias.slice(0,13),' C1C    0.000');
  assert.throws(()=>c.push(mixed(101,[[6,1,0,'R01','1C',1]])),/frequency changed/);
});
test('non-GPS epochs export in 3.04; unknown IDs remain excluded and reported', () => {
  const c=new Converter(), list=[[2,36,4],[5,3,12],[6,255,0],[0,33,0],[3,64,0],[4,1,0],[6,1,0,'R01','1C',14]];
  const body=c.push(mixed(100,list));
  assert.equal(c.stats.epochs,1); assert.equal(c.stats.gpsSatellites,0); assert.equal(c.stats.unsupportedSignals,6);
  assert(body.includes('E36')); assert.equal(c.header()[40],'E');
  assert.equal(new Converter({version:'2.11'}).push(mixed(100,list)),'');
});
test('same-number satellites have independent loss-of-lock state across constellations', () => {
  const c=new Converter(); c.push(mixed(100));
  const p=Buffer.from(mixed(101).subarray(6,-2)); p.writeUInt16LE(0,16+5*32+24);
  const body=c.push(frame(2,0x15,p)), rows=body.split('\n');
  assert.equal(rows.find(l=>l.startsWith('G03'))[33],' ');
  assert.equal(rows.find(l=>l.startsWith('R03'))[33],'1');
  assert.equal(rows.find(l=>l.startsWith('E03'))[33],' ');
});
test('12-hour multi-GNSS replay crosses midnight with bounded state and no lost epochs', () => {
  const c=new Converter();
  for(let i=0;i<=43200;i++) {
    c.push(mixed(475200+i+.004));
    assert.equal(c.pending.length,0); assert.equal(c.locks.size,signals.length);
  }
  assert.equal(c.stats.epochs,43201); assert.equal(c.stats.last-c.stats.first,43200);
  assert.equal(c.stats.gaps,0); assert.equal(c.stats.invalidEpochs,0);
  assert.equal(c.stats.clockResets,0); assert.equal(c.stats.dualEpochs,43201);
  readHeader(c.header());
});
