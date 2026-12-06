/* X20P RAWX to RINEX observations: GPS L1/L2 in 2.11, multi-GNSS in 3.04/4.00.
 * See docs/RINEX304_VALIDATION.md and docs/RINEX4_VALIDATION.md. No NAV export. */
(function (root) {
  'use strict';
  // UBXDOC-304424225-19967, tables 2/4. QZSS svId is already 1..10.
  // QZSS L1C/B (sigId 12) is 1E in RINEX 4.00; absent from 3.04.
  const systems = {
    G: {id: 0, min: 1, max: 32, map: {0:'1C', 3:'2L', 4:'2S', 6:'5I', 7:'5Q'}},
    R: {id: 6, min: 1, max: 31, map: {0:'1C', 2:'2C'}},
    E: {id: 2, min: 1, max: 36, map: {0:'1C', 1:'1B', 3:'5I', 4:'5Q', 5:'7I', 6:'7Q', 8:'6B', 9:'6C', 10:'6A'}},
    C: {id: 3, min: 1, max: 63, map: {0:'2I', 1:'2I', 2:'7I', 3:'7I', 4:'6I', 5:'1P', 6:'1D', 7:'5P', 8:'5D', 10:'6I'}},
    J: {id: 5, min: 1, max: 10, map: {0:'1C', 1:'1Z', 4:'2S', 5:'2L', 8:'5I', 9:'5Q'}},
    S: {id: 1, min: 120, max: 158, map: {0:'1C'}},
    I: {id: 7, min: 1, max: 14, map: {0:'5A'}}
  };
  const byId = Object.fromEntries(Object.entries(systems).map(([sys, def]) => [def.id, sys]));
  const signalPlan = Object.fromEntries(Object.entries(systems).map(([sys, def]) => [sys, [...new Set(Object.values(def.map))]]));
  const obsCodes = signals => signals.flatMap(s => ['C', 'L', 'D', 'S'].map(k => k + s));
  const codes = obsCodes(signalPlan.G);
  const legacyCodes = ['C1', 'L1', 'D1', 'S1', 'C2', 'L2', 'D2', 'S2'];
  const defaultTypes = Object.fromEntries(Object.entries(signalPlan).map(([sys, signals]) => [sys, obsCodes(signals)]));
  // RINEX 4.00 section 1 and tables A2/A3 retain the existing observation
  // layout. Table 14 adds QZSS L1 C/B; the NAV format changes are separate.
  const version4Types = {...defaultTypes, J: obsCodes([...signalPlan.J, '1E'])};
  function observationPlan(types, version = '3.04') {
    const allowed = version === '4.00' ? version4Types : defaultTypes;
    if (!types) return allowed;
    const result = {};
    for (const [sys, list] of Object.entries(types)) {
      if (!Array.isArray(list) || !allowed[sys] || list.some(code => !allowed[sys].includes(code)) || new Set(list).size !== list.length)
        throw new Error('Invalid observation column plan for ' + sys);
      result[sys] = allowed[sys].filter(code => list.includes(code));
    }
    return result;
  }
  const gpsEpoch = Date.UTC(1980, 0, 6);
  const pad = (v, n) => String(v).padStart(n, ' ');
  const clean = (v, n) => String(v || '').replace(/[^\x20-\x7e]/g, ' ').slice(0, n).padEnd(n);
  const line = (v, label) => clean(v, 60) + clean(label, 20) + '\n';
  function antennaField(value) {
    const parts = String(value || '').trim().split(/\s+/);
    if (parts.length === 2 && parts[0].length <= 16 && parts[1].length <= 4)
      return clean(parts[0], 16) + clean(parts[1], 4);
    return clean(value, 20);
  }
  function calendar(time, fraction = time - Math.floor(time)) {
    const whole = Math.floor(time);
    const d = new Date(gpsEpoch + whole * 1000);
    return [d.getUTCFullYear(), d.getUTCMonth() + 1, d.getUTCDate(),
      d.getUTCHours(), d.getUTCMinutes(), d.getUTCSeconds() + fraction];
  }
  function timeHeader(a) {
    return a.slice(0, 5).map(v => pad(v, 6)).join('') + pad(a[5].toFixed(7), 13) + '     GPS';
  }
  function field(value, lli = ' ') {
    if (value === null || !Number.isFinite(value)) return ' '.repeat(16);
    const s = value.toFixed(3);
    if (s.length > 14) return ' '.repeat(16);
    return pad(s, 14) + lli + ' ';
  }
  class Converter {
    constructor({version = '3.04', interval = 0, compact = false, types = null,
      clockAlign = version === '2.11' && interval > 0} = {}) {
      if (!['2.11', '3.04', '4.00'].includes(version)) throw new Error('Unsupported RINEX version: ' + version);
      if (![0, 1, 2, 3, 5, 10, 15, 30].includes(interval)) throw new Error('Unsupported observation interval: ' + interval);
      if (typeof clockAlign !== 'boolean' || (clockAlign && (version !== '2.11' || !interval)))
        throw new Error('Clock alignment requires RINEX 2.11 with a selected observation interval.');
      Object.defineProperty(this, 'version', {value: version, enumerable: true});
      Object.defineProperty(this, 'clockAlign', {value: clockAlign, enumerable: true});
      this.interval = interval;
      this.compact = compact;
      this.types = observationPlan(types, version);
      this.observedTypes = {};
      this.pendingSlips = new Set();
      this.exportStats = {epochs: 0, dualEpochs: 0, first: null, last: null,
        clockAdjustedEpochs: 0, maxClockOffsetSeconds: 0};
      this.pending = new Uint8Array(0);
      this.locks = new Map();
      this.legacyL2 = new Map();
      this.gloSlots = new Map();
      this.stats = {frames: 0, rawEpochs: 0, epochs: 0, dualEpochs: 0,
        dualSatellites: 0, gpsSatellites: 0, gaps: 0, invalidFrames: 0,
        invalidEpochs: 0, skippedBytes: 0, clockResets: 0, first: null, last: null,
        satellites: 0, signals: {}, unsupportedSignals: 0};
      this.position = null;
      this.leapSeconds = null;
      this.firstCalendar = this.lastCalendar = null;
    }
    get observationTypes() { return observationPlan(this.observedTypes, this.version); }
    push(input) {
      const bytes = input instanceof Uint8Array ? input : new Uint8Array(input);
      const data = new Uint8Array(this.pending.length + bytes.length);
      data.set(this.pending); data.set(bytes, this.pending.length);
      let p = 0, output = '';
      while (p + 8 <= data.length) {
        if (data[p] !== 0xb5 || data[p + 1] !== 0x62) { ++p; ++this.stats.skippedBytes; continue; }
        const n = data[p + 4] | data[p + 5] << 8;
        if (n > 8176) { ++p; ++this.stats.invalidFrames; continue; }
        if (p + n + 8 > data.length) break;
        let a = 0, b = 0;
        for (let j = p + 2; j < p + n + 6; ++j) { a = (a + data[j]) & 255; b = (b + a) & 255; }
        if (a !== data[p + n + 6] || b !== data[p + n + 7]) { ++this.stats.invalidFrames; ++p; continue; }
        ++this.stats.frames;
        const payload = new DataView(data.buffer, p + 6, n);
        if (data[p + 2] === 2 && data[p + 3] === 0x15) output += this.raw(payload);
        if (data[p + 2] === 1 && data[p + 3] === 7 && n >= 92 &&
            (payload.getUint8(21) & 1) && payload.getUint8(20) >= 3) {
          this.position = ecef(payload.getInt32(28, true) * 1e-7,
            payload.getInt32(24, true) * 1e-7, payload.getInt32(32, true) * .001);
        }
        p += n + 8;
      }
      this.pending = data.slice(p);
      return output;
    }
    raw(d) {
      ++this.stats.rawEpochs;
      if (d.byteLength < 16 || d.getUint8(13) !== 1 || d.byteLength !== 16 + d.getUint8(11) * 32) {
        ++this.stats.invalidEpochs; return '';
      }
      const tow = d.getFloat64(0, true), week = d.getUint16(8, true);
      if (!Number.isFinite(tow) || tow < 0 || tow >= 604800 || week === 0) {
        ++this.stats.invalidEpochs; return '';
      }
      const time = week * 604800 + tow;
      if (this.stats.last !== null && time <= this.stats.last) { ++this.stats.invalidEpochs; return ''; }
      const reset = !!(d.getUint8(12) & 2);
      if (reset) ++this.stats.clockResets;
      if (d.getUint8(12) & 1) this.leapSeconds = d.getInt8(10);
      const sats = new Map();
      for (let i = 0; i < d.getUint8(11); ++i) {
        const o = 16 + 32 * i, sys = byId[d.getUint8(o + 20)], def = systems[sys];
        const sigId = d.getUint8(o + 22);
        const sig = this.version === '4.00' && sys === 'J' && sigId === 12 ? '1E' : def?.map[sigId];
        const sv = d.getUint8(o + 21);
        if (this.version === '2.11' && (sys !== 'G' || !['1C', '2L', '2S'].includes(sig))) continue;
        if (!sig || sv < def.min || sv > def.max) { ++this.stats.unsupportedSignals; continue; }
        const id = sys + String(sys === 'S' ? sv - 100 : sv).padStart(2, '0');
        if (sys === 'R') {
          const freq = d.getUint8(o + 23) - 7;
          if (freq < -7 || freq > 6) { ++this.stats.unsupportedSignals; continue; }
          if (this.gloSlots.has(id) && this.gloSlots.get(id) !== freq)
            throw new Error('GLONASS frequency changed for ' + id + '; split the raw file before converting.');
          this.gloSlots.set(id, freq);
        }
        const seen = this.stats.signals[sys] ||= [];
        if (!seen.includes(sig)) seen.push(sig);
        const track = d.getUint8(o + 30), lock = d.getUint16(o + 24, true);
        const key = id + ':' + sig, previous = this.locks.get(key);
        const rawPhase = d.getFloat64(o + 8, true);
        const phaseValid = !!(track & 2) && (d.getUint8(o + 28) & 15) !== 15 && Number.isFinite(rawPhase);
        const slip = reset || lock === 0 || !previous || !previous.valid || !phaseValid || lock < previous.lock ||
          time - previous.time > 1.5 || !!((track ^ previous.track) & 8);
        this.locks.set(key, {lock, track, time, valid: phaseValid});
        const lli = (slip ? 1 : 0) | ((track & 4) ? 0 : 2);
        const pr = (track & 1) ? d.getFloat64(o, true) : null;
        // X20P RAWX uses RINEX 3 conventions; preserve native phases, as RTKLIB
        // does. Do not apply a second, assumed inter-signal phase correction.
        // subHalfCyc is already applied by the receiver: never subtract it twice.
        const cp = phaseValid ? rawPhase : null;
        const obs = {pr, cp, doppler: d.getFloat32(o + 16, true), cno: d.getUint8(o + 26), lli,
          full: Number.isFinite(pr) && Number.isFinite(cp) && !!(track & 4)};
        const used = this.observedTypes[sys] ||= [];
        for (const [kind, value] of [['C', pr], ['L', cp], ['D', obs.doppler], ['S', obs.cno]])
          if (value !== null && Number.isFinite(value) && value.toFixed(3).length <= 14 && !used.includes(kind + sig)) used.push(kind + sig);
        if (this.interval && (lli & 1)) this.pendingSlips.add(key);
        if (!sats.has(id)) sats.set(id, new Map());
        sats.get(id).set(sig, obs);
      }
      // Retain epochs with supported observations, including non-GPS-only epochs.
      if (!sats.size) return '';
      // Keep RAWX's fractional second separate from the large GPS-week total.
      // Combining them first loses 0.1 us at present-day GPS epochs.
      let t = calendar(week * 604800 + Math.floor(tow), tow - Math.floor(tow));
      if (this.stats.last !== null && time - this.stats.last > 1.5) ++this.stats.gaps;
      if (this.stats.first === null) this.stats.first = time;
      this.stats.last = time;
      ++this.stats.epochs;
      const gps = new Map([...sats].filter(([id]) => id[0] === 'G').map(([id, obs]) => [Number(id.slice(1)), obs]));
      let dual = 0;
      for (const obs of gps.values()) if (obs.get('1C')?.full &&
          (this.version === '2.11' ? (obs.get('2L') || obs.get('2S'))?.full :
            (obs.get('2L')?.full || obs.get('2S')?.full))) ++dual;
      this.stats.dualSatellites = dual;
      this.stats.gpsSatellites = gps.size;
      this.stats.satellites = sats.size;
      if (dual) ++this.stats.dualEpochs;
      // Select native epochs near a nominal GPST grid, as CONVBIN -ti/-tt does.
      // Track discarded epochs too so intervening slips survive decimation.
      const keep = !this.interval || Math.abs(tow - Math.round(tow / this.interval) * this.interval) <= .01;
      if (keep) {
        let outputTime = time;
        if (this.clockAlign) {
          const roundedTow = Math.round(tow);
          // Subtract while still in time-of-week precision, matching Explorer
          // -TADJ=1. A rounded epoch alone would leave code/phase inconsistent.
          const offset = tow - roundedTow;
          outputTime = week * 604800 + roundedTow;
          if (this.exportStats.last !== null && outputTime <= this.exportStats.last)
            throw new Error('Multiple observations align to the same epoch; use original epochs.');
          t = calendar(outputTime, 0);
          if (offset !== 0) {
            for (const observations of gps.values()) for (const [sig, obs] of observations) {
              if (Number.isFinite(obs.pr)) obs.pr -= offset * 299792458;
              if (Number.isFinite(obs.cp)) obs.cp -= offset * (sig === '1C' ? 1575420000 : 1227600000);
            }
            ++this.exportStats.clockAdjustedEpochs;
            this.exportStats.maxClockOffsetSeconds = Math.max(this.exportStats.maxClockOffsetSeconds, Math.abs(offset));
          }
        }
        if (this.firstCalendar === null) this.firstCalendar = t;
        this.lastCalendar = t;
        if (this.exportStats.first === null) this.exportStats.first = outputTime;
        this.exportStats.last = outputTime; ++this.exportStats.epochs;
        if (dual) ++this.exportStats.dualEpochs;
      }
      if (this.version === '2.11') return this.legacyEpoch(t, gps, keep);
      if (!keep) return '';
      let out = '> ' + pad(t[0], 4) + t.slice(1, 5).map(v => ' ' + String(v).padStart(2, '0')).join('') +
        pad(t[5].toFixed(7), 11) + '  0' + pad(sats.size, 3) + '\n';
      const order = Object.keys(systems);
      for (const id of [...sats.keys()].sort((a, b) => order.indexOf(a[0]) - order.indexOf(b[0]) || a.localeCompare(b))) {
        let row = id;
        const types = this.types[id[0]];
        if (!types?.length) throw new Error('Observation column plan omits ' + id[0] + '; analyze the complete input first.');
        for (const code of types) {
          const sig = code.slice(1), o = sats.get(id).get(sig);
          if (!o) { row += ' '.repeat(16); continue; }
          const value = {C: o.pr, L: o.cp, D: o.doppler, S: o.cno}[code[0]];
          const lli = code[0] === 'L' ? this.phaseFlag(id + ':' + sig, o) : 0;
          row += field(value, lli ? String(lli) : ' ');
        }
        // RINEX 3 satellite observation records are not wrapped at 80 columns.
        out += (this.compact ? row.trimEnd() : row) + '\n';
      }
      return out;
    }
    phaseFlag(key, obs) {
      let lli = obs.lli;
      if (this.interval && Number.isFinite(obs.cp) && this.pendingSlips.has(key)) {
        lli |= 1; this.pendingSlips.delete(key);
      }
      return lli;
    }
    legacyEpoch(t, sats, emit = true) {
      if (t[0] < 1980 || t[0] > 2079) throw new Error('RINEX 2.11 requires observation years 1980–2079. Use RINEX 3.04.');
      const ids = [...sats.keys()].sort((a, b) => a - b);
      const prefix = ' ' + String(t[0] % 100).padStart(2, '0') +
        t.slice(1, 5).map(v => pad(v, 3)).join('') + pad(t[5].toFixed(7), 11) + '  0' + pad(ids.length, 3);
      let out = '';
      // RINEX 2 lists up to twelve satellites per epoch/continuation line.
      for (let i = 0; emit && i < ids.length; i += 12) {
        out += ((i ? ' '.repeat(32) : prefix) + ids.slice(i, i + 12)
          .map(sv => 'G' + String(sv).padStart(2, '0')).join('')).padEnd(80) + '\n';
      }
      for (const sv of ids) {
        const obs = sats.get(sv), l2 = obs.has('2L') ? '2L' : obs.has('2S') ? '2S' : null;
        const previous = this.legacyL2.get(sv);
        // One L2 channel fits in RINEX 2. Never mix code and phase from different
        // channels; mark an ambiguity break if the selected channel changes.
        if (l2) this.legacyL2.set(sv, l2);
        const l2Key = 'G' + String(sv).padStart(2, '0') + ':legacyL2';
        if (this.interval && l2 && ((obs.get(l2).lli & 1) || (previous && previous !== l2))) this.pendingSlips.add(l2Key);
        if (!emit) continue;
        let record = '';
        for (const sig of ['1C', l2]) {
          const o = obs.get(sig);
          const key = sig === l2 ? l2Key : 'G' + String(sv).padStart(2, '0') + ':' + sig;
          const lli = o ? this.phaseFlag(key, o) | (sig === l2 && previous && previous !== l2 ? 1 : 0) : 0;
          record += o ? field(o.pr) + field(o.cp, lli ? String(lli) : ' ') + field(o.doppler) + field(o.cno) : ' '.repeat(64);
        }
        // Eight observations: five fields on the first line, three on the next.
        for (let i = 0; i < record.length; i += 80) out += record.slice(i, i + 80).padEnd(80) + '\n';
      }
      return out;
    }
    filename(marker = 'BASE', stem = marker) {
      if (!this.exportStats.epochs) throw new Error('No valid supported observation epochs at the selected interval.');
      if (this.version === '4.00') return stem + '.rnx';
      if (this.version === '3.04') return stem + '.obs';
      const t = this.firstCalendar;
      const day = Math.round((Date.UTC(t[0], t[1] - 1, t[2]) - Date.UTC(t[0], 0, 1)) / 86400000) + 1;
      const site = (String(marker || 'BASE').replace(/[^A-Za-z0-9]/g, '').toUpperCase() || 'BASE').slice(0, 4).padEnd(4, '0');
      return site + String(day).padStart(3, '0') + String.fromCharCode(97 + t[3]) + '.' + String(t[0] % 100).padStart(2, '0') + 'o';
    }
    header(meta = {}, types = this.types) {
      if (!this.exportStats.epochs) throw new Error('No valid supported observation epochs at the selected interval.');
      const legacy = this.version === '2.11';
      const plan = observationPlan(types, this.version);
      const included = Object.keys(systems).filter(sys => this.stats.signals[sys]);
      let out = line('     ' + this.version + '           OBSERVATION DATA    ' + (included.length > 1 ? 'M' : included[0]), 'RINEX VERSION / TYPE');
      out += line(clean('X20P Browser 1.5', 20) + clean('ESP32 base', 20) +
        new Date().toISOString().replace(/[-:]/g, '').replace('T', ' ').slice(0, 15) + ' UTC', 'PGM / RUN BY / DATE');
      out += line(meta.marker || 'BASE', 'MARKER NAME');
      if (!legacy) out += line('GEODETIC', 'MARKER TYPE');
      out += line(clean(meta.observer, 20) + clean(meta.agency, 40), 'OBSERVER / AGENCY');
      out += line(clean(meta.receiverSerial, 20) + clean('u-blox ZED-X20P', 20) + clean(meta.firmware, 20), 'REC # / TYPE / VERS');
      out += line(clean(meta.antennaSerial, 20) + antennaField(meta.antenna), 'ANT # / TYPE');
      out += line((this.position || [0, 0, 0]).map(v => pad(v.toFixed(4), 14)).join(''), 'APPROX POSITION XYZ');
      out += line([Number(meta.height || 0), 0, 0].map(v => pad(v.toFixed(4), 14)).join(''), 'ANTENNA: DELTA H/E/N');
      if (legacy) {
        out += line('     1     1', 'WAVELENGTH FACT L1/2');
        out += line(pad(legacyCodes.length, 6) + legacyCodes.map(v => pad(v, 6)).join(''), '# / TYPES OF OBSERV');
      } else {
        for (const sys of included) {
          const types = plan[sys];
          if (!types?.length) throw new Error('Observation column plan omits ' + sys);
          for (let i = 0; i < types.length; i += 13)
            out += line((i ? '      ' : sys + '  ' + pad(types.length, 3)) + types.slice(i, i + 13).map(v => ' ' + v).join(''), 'SYS / # / OBS TYPES');
        }
        out += line('DBHZ', 'SIGNAL STRENGTH UNIT');
      }
      out += line(timeHeader(this.firstCalendar), 'TIME OF FIRST OBS');
      out += line(timeHeader(this.lastCalendar), 'TIME OF LAST OBS');
      if (this.interval) out += line(pad(this.interval.toFixed(3), 10), 'INTERVAL');
      out += line('     0', 'RCV CLOCK OFFS APPL');
      if (!legacy) {
        for (const sys of included) for (const code of plan[sys].filter(code => code[0] === 'L'))
          out += line(sys + ' ' + code + '  0.00000', 'SYS / PHASE SHIFT');
        const slots = [...this.gloSlots].sort(([a], [b]) => a.localeCompare(b));
        for (let i = 0; i < slots.length; i += 8)
          out += line((i ? '   ' : pad(slots.length, 3)) + slots.slice(i, i + 8).map(([id, freq]) => ' ' + id + ' ' + pad(freq, 2)).join(''), 'GLONASS SLOT / FRQ #');
        if (slots.length) out += line(['C1C', 'C1P', 'C2C', 'C2P'].map(code => ' ' + code + pad('0.000', 9)).join(''), 'GLONASS COD/PHS/BIS');
      } else {
        out += line('L2C: prefer L2CL, else L2CM; no inter-signal phase shift', 'COMMENT');
        out += line('C2 is civil L2C pseudorange, not P2; S1/S2 are dB-Hz', 'COMMENT');
      }
      if (this.leapSeconds !== null) out += line(pad(this.leapSeconds, 6), 'LEAP SECONDS');
      out += line(legacy ? 'GPS L1/L2 only; original all-signal UBX retained separately' : 'Native RAWX time/code/phase; no resampling or clock rounding', 'COMMENT');
      if (this.clockAlign) out += line('Clock alignment: time, code and phase adjusted together', 'COMMENT');
      if (this.interval) out += line(this.interval + ' s selection (0.01 s tolerance); intervening slips retained', 'COMMENT');
      if (!legacy && this.stats.unsupportedSignals) out += line(this.stats.unsupportedSignals + ' unsupported signal records omitted; keep original UBX', 'COMMENT');
      if (meta.error) out += line('RECORDING NOTE: ' + meta.error, 'COMMENT');
      return out + line('', 'END OF HEADER');
    }
  }
  function ecef(lat, lon, height) {
    const phi = lat * Math.PI / 180, lam = lon * Math.PI / 180, e2 = 6.6943799901413165e-3;
    const n = 6378137 / Math.sqrt(1 - e2 * Math.sin(phi) ** 2);
    return [(n + height) * Math.cos(phi) * Math.cos(lam), (n + height) * Math.cos(phi) * Math.sin(lam),
      (n * (1 - e2) + height) * Math.sin(phi)];
  }
  root.OpusRinex = {Converter, calendar, codes, ecef};
  if (typeof module !== 'undefined') module.exports = root.OpusRinex;
})(globalThis);
