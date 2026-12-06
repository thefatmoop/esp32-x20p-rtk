const assert = require('node:assert/strict');
const {test} = require('node:test');
const {Converter} = require('../web/rinex.js');
const {epoch, frame} = require('./rinex.test.cjs');

const records = [{sv: 3, sig: 0}, {sv: 3, sig: 3}];
function fixture(t, options = {}) { return epoch(t, {records, lock: 64500, ...options}); }
function lli3(body, code = 'L1C') {
  const types = ['C1C','L1C','D1C','S1C','C2L','L2L','D2L','S2L'];
  return Number(body.split('\n')[1][3 + types.indexOf(code) * 16 + 14].trim() || 0);
}
function lli2(body, band = 1) {
  return Number(body.split('\n')[band === 1 ? 1 : 2][band === 1 ? 30 : 14].trim() || 0);
}

test('30-second selection keeps native fractional times and carries intervening slips', () => {
  for (const version of ['2.11', '3.04', '4.00']) {
    const bytes = [];
    for (let t = 0; t <= 60; t++) bytes.push(fixture(432000 + t + .004, {lock: t === 17 ? 0 : 64500}));
    const raw = Buffer.concat(bytes), scan = new Converter({version, interval: 30, clockAlign: false});
    scan.push(raw);
    const c = new Converter({version, interval: 30, clockAlign: false, compact: true, types: scan.observationTypes});
    const chunks = [];
    for (const bytes of bytesIterator(raw, 131)) { const text = c.push(bytes); if (text) chunks.push(text); }
    const body = chunks.join('');
    assert.equal(c.stats.epochs, 61); assert.equal(c.stats.gaps, 0);
    assert.equal(c.exportStats.epochs, 3); assert.equal(c.exportStats.dualEpochs, 3);
    assert.equal(c.exportStats.last - c.exportStats.first, 60);
    assert.match(c.header(), /30\.000\s+INTERVAL/);
    assert.deepEqual(c.firstCalendar.slice(0,5), [2026,9,11,0,0]);
    assert(Math.abs(c.firstCalendar[5]-.004)<1e-9);
    const outputs = version !== '2.11' ? body.split(/(?=> )/) : body.match(/(?:[^\n]*\n){3}/g);
    assert.equal(outputs.length, 3);
    const flags = outputs.map(text => version !== '2.11' ? lli3(text) : lli2(text));
    assert.deepEqual(flags, [1, 1, 0]);
    assert.equal(c.pending.length, 0);
  }
});

function* bytesIterator(bytes, size) { for (let i=0;i<bytes.length;i+=size) yield bytes.subarray(i,i+size); }

test('slips remain pending across blank retained phases and clear only on valid phase', () => {
  const c = new Converter({version:'3.04',interval:30,types:{G:['C1C','L1C','D1C','S1C','C2L','L2L','D2L','S2L']}});
  c.push(fixture(432000));
  for (let t=1;t<60;t++) c.push(fixture(432000+t,{cpStd:t===30?15:2}));
  assert.equal(lli3(c.push(fixture(432060))),1);
  for (let t=61;t<90;t++) c.push(fixture(432000+t));
  assert.equal(lli3(c.push(fixture(432090))),0);
});

test('RINEX 2 retains L2 channel changes that occur entirely between output epochs', () => {
  const c = new Converter({version:'2.11',interval:30});
  c.push(fixture(432000));
  for (let t=1;t<=30;t++) {
    const text=c.push(fixture(432000+t,{records:[records[0],{sv:3,sig:t===15?4:3}]}));
    if(t===30) assert.equal(lli2(text,2),1);
  }
});

test('compact column discovery includes late signals and excludes wholly blank fields', () => {
  const first = fixture(432000), second = fixture(432001,{records:[...records,{sv:3,sig:7}]});
  const p = Buffer.from(second.subarray(6,-2));
  p[16+64+30] = 0; p.writeFloatLE(NaN,16+64+16); // L5 has signal strength only.
  const raw=Buffer.concat([first,frame(2,0x15,p)]),scan=new Converter();scan.push(raw);
  assert.deepEqual(scan.observationTypes.G,['C1C','L1C','D1C','S1C','C2L','L2L','D2L','S2L','S5Q']);
  const c=new Converter({compact:true,types:scan.observationTypes}),body=c.push(raw);
  const types=c.header().split('\n').find(line=>line.includes('SYS / # / OBS TYPES'));
  assert.equal(Number(types.slice(3,6)),9);
  assert(!c.header().includes('L5Q  0.00000'));
  assert(!body.split('\n').filter(Boolean).some(line=>line.endsWith(' ')));
  assert.equal(body.split('\n')[3].slice(-16).trim(),'45.000');
});

test('grid selection crosses week rollover without shifting time or introducing input gaps', () => {
  const c = new Converter({interval:30}); let body='';
  for(let t=604770;t<604800;t++) body+=c.push(fixture(t-.005));
  for(let t=0;t<=30;t++) body+=c.push(fixture(t+.004,{week:2436}));
  assert.equal(c.exportStats.epochs,3);assert.equal(c.stats.gaps,0);
  assert.match(body,/> 2026 09 13 00 00\s+0\.0040000/);
  assert.deepEqual(c.lastCalendar.slice(0,5),[2026,9,13,0,0]);
});

test('invalid plans/intervals and captures without selected epochs fail explicitly', () => {
  assert.throws(()=>new Converter({interval:7}),/interval/);
  assert.throws(()=>new Converter({types:{G:['C1Z']}}),/column plan/);
  assert.throws(()=>new Converter({types:{G:['C1C','C1C']}}),/column plan/);
  const c=new Converter({interval:30});assert.equal(c.push(fixture(432001)), '');
  assert.throws(()=>c.header(),/selected interval/);assert.throws(()=>c.filename(),/selected interval/);
});
