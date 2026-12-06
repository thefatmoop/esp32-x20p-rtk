const assert = require('node:assert/strict');
const {test} = require('node:test');
const {Converter, calendar, ecef} = require('../web/rinex.js');

function frame(cls, id, payload) {
  const b = Buffer.alloc(payload.length + 8);
  b.set([0xb5, 0x62, cls, id]); b.writeUInt16LE(payload.length, 4); payload.copy(b, 6);
  let a = 0, c = 0;
  for (let i = 2; i < b.length - 2; i++) { a = (a + b[i]) & 255; c = (c + a) & 255; }
  b[b.length - 2] = a; b[b.length - 1] = c;
  return b;
}
function epoch(tow = 432000, options = {}) {
  const records = options.records || [{sv: 3, sig: 0}, {sv: 3, sig: 3}, {sv: 3, sig: 4}, {sv: 8, sig: 0}, {sv: 8, sig: 3}, {sv: 1, sig: 0, gnss: 2}];
  const p = Buffer.alloc(16 + records.length * 32);
  p.writeDoubleLE(tow, 0); p.writeUInt16LE(options.week || 2435, 8);
  p[10] = 18; p[11] = records.length; p[12] = options.reset ? 3 : 1; p[13] = options.version || 1;
  records.forEach((r, i) => {
    const o = 16 + i * 32;
    p.writeDoubleLE(21400000.125, o); p.writeDoubleLE(112345678.5, o + 8); p.writeFloatLE(-1234.5, o + 16);
    p[o + 20] = r.gnss || 0; p[o + 21] = r.sv; p[o + 22] = r.sig;
    p.writeUInt16LE(options.lock ?? 5000, o + 24); p[o + 26] = 45;
    p[o + 28] = options.cpStd ?? 2; p[o + 30] = options.track ?? 7;
  });
  return frame(2, 0x15, p);
}
module.exports = {epoch, frame};
if (require.main === module) {
  test('arbitrary network splits preserve exact epochs and GPS signal mapping', () => {
    const bytes = Buffer.concat([epoch(), epoch(432001, {lock: 6000})]);
    const full = new Converter(), expected = full.push(bytes);
    for (let size = 1; size <= 103; size++) {
      const c = new Converter(); let output = '';
      for (let i = 0; i < bytes.length; i += size) output += c.push(bytes.subarray(i, i + size));
      assert.equal(output, expected); assert.equal(c.pending.length, 0); assert.equal(c.stats.dualEpochs, 2);
      assert.equal(c.stats.gpsSatellites, 2); assert.equal(c.stats.dualSatellites, 2);
    }
    const lines = expected.trimEnd().split('\n');
    assert.match(lines[0], /^> 2026 09 11 00 00/);
    const g03 = lines[1];
    assert.equal(g03.slice(0, 3), 'G03'); assert.equal(g03.length, 323);
    assert.equal(Number(g03.slice(3, 17)), 21400000.125);
    assert.equal(Number(g03.slice(19, 33)), 112345678.5);
    assert.equal(Number(g03.slice(83, 97)), 112345678.5);
    assert.equal(Number(g03.slice(147, 161)), 112345678.5);
    assert.equal(g03[33], '1'); // initial ambiguity marked
    assert.equal(lines[5][33], ' '); // continuous second epoch, including Galileo
  });
  test('checksums, invalid RAWX versions and partial tails are not silently accepted', () => {
    const bad = Buffer.from(epoch()); bad[35] ^= 1;
    const c = new Converter(); c.push(Buffer.concat([bad, epoch(432001), epoch(432002, {version: 2})]));
    assert.equal(c.stats.invalidFrames, 1); assert.equal(c.stats.epochs, 1); assert.equal(c.stats.invalidEpochs, 1);
    c.push(epoch().subarray(0, 11)); assert.equal(c.pending.length, 11);
  });
  test('half-cycle validity, reacquisition and clock resets produce LLI', () => {
    const c = new Converter(); c.push(epoch());
    let row = c.push(epoch(432001, {track: 3, lock: 6000})).split('\n')[1];
    assert.equal(row[33], '2'); assert.equal(c.stats.dualSatellites, 0);
    row = c.push(epoch(432002, {track: 15, lock: 7000})).split('\n')[1];
    assert.equal(row[33], '1'); assert.equal(Number(row.slice(19, 33)), 112345678.5); // no second half-cycle subtraction
    row = c.push(epoch(432003, {reset: true, lock: 8000})).split('\n')[1];
    assert.equal(row[33], '1'); assert.equal(c.stats.clockResets, 1);
    row = c.push(epoch(432004, {cpStd: 15, lock: 9000})).split('\n')[1];
    assert.equal(row.slice(19, 35), ' '.repeat(16));
  });
  test('week rollover, gaps, duplicate epochs and GPS time stay correct', () => {
    const c = new Converter(); c.push(epoch(604799)); c.push(epoch(0, {week: 2436, lock: 6000}));
    assert.equal(c.stats.last - c.stats.first, 1); assert.equal(c.stats.gaps, 0);
    c.push(epoch(3, {week: 2436, lock: 9000})); assert.equal(c.stats.gaps, 1);
    assert.equal(c.push(epoch(3, {week: 2436})), ''); assert.equal(c.stats.invalidEpochs, 1);
    assert.deepEqual(calendar(0), [1980, 1, 6, 0, 0, 0]);
  });
  test('RINEX fixed column headers and WGS84 position', () => {
    const c = new Converter(); c.push(epoch());
    const h = c.header({marker: 'TEST\nBAD', antenna: 'TESTANT         NONE', height: 1.2345});
    const lines = h.trimEnd().split('\n');
    for (const l of h.split('\n').slice(0, -1)) assert.equal(l.length, 80);
    const types = lines.find(l => l.includes('SYS / # / OBS TYPES'));
    assert.equal(types.slice(0, 6), 'G   20'); assert.equal(types.slice(7, 10), 'C1C');
    assert.equal(lines[0][20], 'O'); assert.equal(lines[0][40], 'M');
    assert.deepEqual(ecef(0, 0, 0), [6378137, 0, 0]);
    assert.equal(lines.find(l => l.includes('ANTENNA: DELTA H/E/N')).slice(0, 14), '        1.2345');
    assert(h.includes('TEST BAD'));
  });
}
