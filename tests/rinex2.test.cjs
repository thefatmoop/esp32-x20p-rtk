const assert = require('node:assert/strict');
const {test} = require('node:test');
const {Converter} = require('../web/rinex.js');
const {epoch, frame} = require('./rinex.test.cjs');
const legacy = () => new Converter({version: '2.11'});

function changed(tow, records, edit = () => {}) {
  const p = Buffer.from(epoch(tow, {records, lock: 64500}).subarray(6, -2));
  edit(p);
  return frame(2, 0x15, p);
}
function observations(body) {
  const lines = body.split('\n').slice(0, -1);
  const count = Number(lines[0].slice(29, 32)), extra = Math.ceil(count / 12);
  const ids = lines.slice(0, extra).map(l => l.slice(32, 68)).join('').trim().match(/G\d\d/g);
  const sats = {};
  for (let i = 0; i < count; ++i) {
    const row = lines[extra + i * 2].padEnd(80) + lines[extra + i * 2 + 1].padEnd(80);
    sats[ids[i]] = Array.from({length: 8}, (_, j) => row.slice(j * 16, j * 16 + 16));
  }
  return sats;
}

test('RINEX 2 header, epoch columns, and native carrier values match its format', () => {
  const c = legacy(), body = c.push(epoch()), lines = body.split('\n').slice(0, -1);
  assert.equal(lines[0].slice(0, 32), ' 26  9 11  0  0  0.0000000  0  2');
  assert.equal(lines[0].slice(32, 38), 'G03G08');
  assert(lines.every(l => l.length === 80));
  const g03 = observations(body).G03;
  assert.equal(Number(g03[0].slice(0, 14)), 21400000.125);
  assert.equal(Number(g03[1].slice(0, 14)), 112345678.5);
  assert.equal(Number(g03[5].slice(0, 14)), 112345678.5); // native L2, no RINEX 3 phase shift
  assert.equal(g03[1][14], '1');
  const h = c.header({antenna: 'SFESPK6618H      NONE', height: 1.2345});
  assert.equal(h.slice(0, 9), '     2.11');
  assert(h.includes('     8    C1    L1    D1    S1    C2    L2    D2    S2'));
  assert(h.includes('     1     1                                                WAVELENGTH FACT L1/2'));
  assert(!h.includes('SYS / PHASE SHIFT')); assert(!h.includes('SYS / # / OBS TYPES'));
  assert(h.includes('SFESPK6618H     NONE')); assert(h.includes('        1.2345'));
  assert(h.split('\n').slice(0, -1).every(l => l.length === 80));
});

test('RINEX 2 wraps a full 32-satellite epoch into three satellite-list lines', () => {
  const records = Array.from({length: 32}, (_, i) => ({sv: 32 - i, sig: 0}));
  const c = legacy(), body = c.push(epoch(432000, {records})), lines = body.split('\n');
  assert.equal(lines[0].slice(29, 32), ' 32');
  assert.equal(lines[1].slice(0, 32), ' '.repeat(32));
  assert.equal(lines[2].slice(32, 56), 'G25G26G27G28G29G30G31G32');
  assert.equal(Object.keys(observations(body)).length, 32);
  assert.equal(lines.length - 1, 3 + 32 * 2);
});

test('RINEX 2 selects one whole L2 channel and flags changes to its phase ambiguity', () => {
  const c = legacy(), both = [{sv: 3, sig: 0}, {sv: 3, sig: 3}, {sv: 3, sig: 4}];
  const edit = p => { p.writeDoubleLE(24000000, 80); p.writeDoubleLE(120000000, 88); };
  let g = observations(c.push(changed(432000, both, edit))).G03;
  assert.equal(Number(g[4].slice(0, 14)), 21400000.125); // chooses L2CL
  assert.equal(Number(g[5].slice(0, 14)), 112345678.5);
  g = observations(c.push(changed(432001, both, edit))).G03;
  assert.equal(g[5][14], ' ');
  const onlyS = [{sv: 3, sig: 0}, {sv: 3, sig: 4}];
  g = observations(c.push(changed(432002, onlyS))).G03;
  assert.equal(g[5][14], '1'); // L2CM was already tracked, but selected channel changed
  g = observations(c.push(changed(432003, onlyS))).G03;
  assert.equal(g[5][14], ' ');
  g = observations(c.push(changed(432004, both))).G03;
  assert.equal(g[5][14], '1');
});

test('RINEX 2 preserves blank phase, half-cycle indication, and saturated lock behavior', () => {
  const c = legacy(); c.push(epoch(432000, {lock: 64500}));
  let g = observations(c.push(epoch(432001, {track: 3, lock: 64500}))).G03;
  assert.equal(g[1][14], '2'); assert.equal(c.stats.dualSatellites, 0);
  g = observations(c.push(epoch(432002, {cpStd: 15, lock: 64500}))).G03;
  assert.equal(g[1], ' '.repeat(16)); assert.equal(g[5], ' '.repeat(16));
  g = observations(c.push(epoch(432003, {lock: 64500}))).G03;
  assert.equal(g[1][14], '1'); assert.equal(g[5][14], '1');
  g = observations(c.push(epoch(432004, {lock: 64500}))).G03;
  assert.equal(g[1][14], ' '); assert.equal(g[5][14], ' ');
});

test('RINEX 2 quality count describes the selected L2 channel without substituting its fields', () => {
  const records = [{sv: 3, sig: 0}, {sv: 3, sig: 3}, {sv: 3, sig: 4}];
  const bytes = changed(432000, records, p => p.writeDoubleLE(NaN, 56));
  const c = legacy(), g = observations(c.push(bytes)).G03;
  assert.equal(g[5], ' '.repeat(16)); assert.equal(c.stats.dualEpochs, 0);
  const modern = new Converter({version: '3.04'}); modern.push(bytes);
  assert.equal(modern.stats.dualEpochs, 1);
});

test('both formats retain identical results through arbitrary chunks and week rollover', () => {
  const data = Buffer.concat([epoch(604799, {lock: 64500}), epoch(0, {week: 2436, lock: 64500})]);
  for (const version of ['2.11', '3.04']) {
    const expected = new Converter({version}).push(data);
    for (const size of [1, 7, 31, 128, 8192]) {
      const c = new Converter({version}); let body = '';
      for (let i = 0; i < data.length; i += size) body += c.push(data.subarray(i, i + size));
      assert.equal(body, expected); assert.equal(c.stats.epochs, 2); assert.equal(c.stats.gaps, 0);
    }
  }
});

test('export filenames identify the observation day/hour and reject unsupported versions', () => {
  const c = legacy(); c.push(epoch(507853.004));
  assert.equal(c.filename('BASE'), 'BASE254v.26o');
  assert.equal(c.filename('!ab'), 'AB00254v.26o');
  const modern = new Converter({version: '3.04'}); modern.push(epoch());
  assert.equal(modern.filename('BASE', 'BASE_test'), 'BASE_test.obs');
  assert.throws(() => new Converter({version: '2.10'}), /Unsupported/);
  assert.throws(() => legacy().filename(), /No valid/);
});

test('both formats preserve RAWX fractional seconds at RINEX precision', () => {
  for (const version of ['2.11', '3.04']) {
    const c = new Converter({version});
    const row = c.push(epoch(507853.004)).split('\n')[0];
    assert(row.includes('13.0040000'));
    const first = c.header().split('\n').find(l => l.includes('TIME OF FIRST OBS'));
    assert.equal(first.slice(30, 43).trim(), '13.0040000');
    const next = c.push(epoch(507854.0000001)).split('\n')[0];
    assert(next.includes('14.0000001'));
    const last = c.header().split('\n').find(l => l.includes('TIME OF LAST OBS'));
    assert.equal(last.slice(30, 43).trim(), '14.0000001');
  }
});
