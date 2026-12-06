'use strict';
const $ = id => document.getElementById(id);
const metaKeys = ['marker', 'antenna', 'height', 'antennaSerial', 'observer', 'receiverSerial'];
const pendingKey = 'opus-sd-pending';
let state = null, connected = false, pending = null, sending = false, refreshing = false;
let selected = null, converting = false, reportData = null, lastFiles = '';
const seconds = value => {
  const n = Math.max(0, Math.floor(Number(value) || 0));
  return Math.floor(n / 3600) + ':' + String(Math.floor(n / 60) % 60).padStart(2, '0') + ':' + String(n % 60).padStart(2, '0');
};
const megabytes = value => ((Number(value) || 0) / 1e6).toFixed(2) + ' MB';
function utcLabel(value) {
  const match = String(value || '').match(/^(\d{4})(\d{2})(\d{2})[_T]?(\d{2})(\d{2})(\d{2})$/);
  return match ? match[1] + '-' + match[2] + '-' + match[3] + ' ' + match[4] + ':' + match[5] + ':' + match[6] + ' UTC' : value || 'Date unavailable';
}
function canFinish() { return !!(state?.recordingBusy || state?.active); }
function save(key, value) { try { value === null ? localStorage.removeItem(key) : localStorage.setItem(key, JSON.stringify(value)); } catch (_) {} }
function read(key) { try { return JSON.parse(localStorage.getItem(key)); } catch (_) { return null; } }
function metadata() { return Object.fromEntries(metaKeys.map(key => [key, $(key).value.trim()])); }
function setMetadata(meta) {
  for (const key of metaKeys) if (meta && (typeof meta[key] === 'string' || typeof meta[key] === 'number')) $(key).value = String(meta[key]).slice(0, key === 'marker' ? 60 : 20);
}
function validMetadata() { return $('antenna').reportValidity() && $('height').reportValidity(); }
function captureStatus(message) { $('status').textContent = message; }
function convertStatus(message) { $('convertStatus').textContent = message; }
function setPending(value) { pending = value; save(pendingKey, value); }
function buttons() {
  const busy = !!state?.busy, waiting = !!pending || sending;
  $('start').disabled = !connected || busy || waiting || !state?.timeReady || !state?.sd?.detected;
  $('start').textContent = state?.sd?.detected && !state.sd.ready ? 'Repair card and start' : 'Start recording';
  $('stop').disabled = !connected || !canFinish() || waiting;
  $('captureHours').disabled = busy || waiting;
  $('probe').disabled = !connected || busy || waiting;
  $('format').disabled = !connected || busy || waiting || !state?.sd?.detected;
  $('setup').disabled = converting;
  for (const id of ['input', 'reportInput', 'rinexVersion', 'interval', 'compression']) $(id).disabled = converting;
  $('rinex').textContent = 'Download RINEX ' + $('rinexVersion').value;
  $('rinex').disabled = $('report').disabled = converting || !selected;
  renderFiles();
}
async function request(path, body) {
  const controller = new AbortController(), timer = setTimeout(() => controller.abort(), 10000);
  try {
    const response = await fetch(path, {method: body ? 'POST' : 'GET', body: body ? new URLSearchParams(body) : undefined, cache: 'no-store', signal: controller.signal});
    const text = await response.text();
    if (!response.ok) { const error = new Error(text || 'HTTP ' + response.status); error.status = response.status; throw error; }
    if (!text) return {};
    try { return JSON.parse(text); } catch (error) { if (body) return {message: text}; throw error; }
  } finally { clearTimeout(timer); }
}
function downloadUrl(name) {
  const url = new URL(location.href);
  url.port = '81'; url.pathname = '/' + encodeURIComponent(name); url.search = ''; url.hash = '';
  return url.href;
}
function renderFiles() {
  const files = Array.isArray(state?.files) ? state.files : [];
  const signature = JSON.stringify([files, state?.busy, connected, sending, !!pending]);
  if (signature === lastFiles) return;
  lastFiles = signature;
  const container = $('files'); container.replaceChildren();
  if (!files.length) { container.textContent = state?.sd?.ready ? 'No surveys saved on this card yet.' : 'Recordings are unavailable until the SD card is ready.'; return; }
  for (const file of files) {
    const item = document.createElement('div'); item.className = 'recording';
    const title = document.createElement('strong'); title.textContent = file.name;
    const details = document.createElement('p');
    details.textContent = utcLabel(file.startedUtc) + ' · ' + seconds(file.durationSeconds) + ' · ' + megabytes(file.bytes) + ' · ' + (file.state || 'unknown');
    const links = document.createElement('div'); links.className = 'downloads';
    if (!state.busy && !sending && !pending && connected && ['complete', 'interrupted', 'error', 'stopped'].includes(file.state)) {
      for (const [name, label] of [[file.name, 'Download raw UBX'], [file.reportName, 'Download diagnostics']]) {
        if (!name || /[\\/\x00-\x1f]/.test(name)) continue;
        const link = document.createElement('a'); link.href = downloadUrl(name); link.textContent = label;
        link.download = name; links.append(link);
      }
      const remove = document.createElement('button'); remove.type = 'button'; remove.textContent = 'Delete recording…';
      remove.onclick = () => deleteRecording(file.name); links.append(remove);
    } else links.textContent = connected ? 'Downloads available when the base is idle.' : 'Reconnect to download.';
    item.append(title, details, links); container.append(item);
  }
}
function render() {
  const sd = state.sd || {};
  $('sdStatus').textContent = (sd.message || (sd.ready ? 'SD card ready.' : sd.detected ? 'SD card is not ready.' : 'No SD card detected.')) +
    (sd.detected && !sd.ready && !state.busy ? '\nStarting will attempt to repair the card and may erase ALL of its files. Download existing recordings first if available.' : '');
  $('sdStatus').className = sd.ready ? 'status' : 'status warn';
  const capacity = Number(sd.capacityMiB) || 0, free = Number(sd.freeMiB) || 0;
  const space = mib => mib < 1024 ? mib.toFixed(0) + ' MiB' : (mib / 1024).toFixed(2) + ' GiB';
  $('sdSpace').textContent = sd.mounted ? space(Math.max(0, capacity - free)) + ' used · ' + space(free) + ' free · ' + space(capacity) + ' total' +
    (sd.spaceEstimated ? ' (estimated during recording)' : '') : 'Used / free space unavailable until the SD card is mounted.';
  $('timeStatus').textContent = state.timeReady ? 'GNSS date and time are ready.' : 'Waiting for valid GNSS date and time before a recording can start.';
  $('duration').textContent = seconds(state.elapsedSeconds);
  $('bytes').textContent = megabytes(state.bytes);
  $('epochs').textContent = state.epochs || 0;
  $('buffer').textContent = (Number(state.bufferedBytes || 0) / 1024).toFixed(1) + ' KB';
  const losses = [];
  if (state.rejectedFrames) losses.push(state.rejectedFrames + ' damaged frames skipped');
  if (state.uartErrors) losses.push(state.uartErrors + ' UART receive errors');
  if (state.droppedFrames) losses.push(state.droppedFrames + ' messages skipped during SD backlogs (' + (state.droppedEpochs || 0) + ' RAWX epochs)');
  if (state.invalidMeasurements) losses.push(state.invalidMeasurements + ' invalid measurement epochs skipped');
  if (state.observationGaps) losses.push(state.observationGaps + ' observation gaps (longest ' + (Number(state.maxGapMs || 0) / 1000).toFixed(1) + ' seconds)');
  if (state.recoveries) losses.push(state.recoveries + ' receiver recovery attempts');
  if (state.writeRetries) losses.push(state.writeRetries + ' SD write retries');
  if (state.syncFailures) losses.push(state.syncFailures + ' SD sync failures');
  if (state.diagnosticFailures) losses.push(state.diagnosticFailures + ' diagnostic-file write failures');
  if (sd.repairPending) losses.push('card repair pending; download the available files before formatting');
  $('quality').textContent = losses.length ? 'Capture warning: ' + losses.join('; ') + '. Review observation gaps and retain the diagnostics.' : '';
  if (!pending) captureStatus((state.filename ? state.filename + '\n' : '') + (state.message || (state.active ? 'Recording on the SD card. You may disconnect the browser.' : 'Ready to record.')) +
    (state.active && state.durationSeconds ? '\nAutomatic finish after ' + seconds(state.durationSeconds) + '.' : ''));
  document.title = (state.active ? 'Recording on SD — ' : '') + 'Base OPUS Survey';
  renderFiles(); buttons();
}
// A request identity is retained before POST. Losing its response cannot create
// a second recording. Status reads, hidden tabs and unload events never stop it.
async function reconcilePending() {
  if (!pending || sending) return;
  if (pending.token !== state.token) {
    setPending(null); captureStatus('The base restarted. Check its recording list and diagnostics; the previous request was not replayed.'); return;
  }
  if (pending.action === 'start' && state.session === pending.session) { setPending(null); render(); return; }
  if (pending.action === 'stop' && (state.session !== pending.session || !canFinish())) { setPending(null); render(); return; }
  if (pending.action === 'start' && state.busy) {
    setPending(null); captureStatus('The base is already busy. Its current recording is shown above.'); return;
  }
  if (pending.action === 'start' && Date.now() - pending.created > 60000) {
    setPending(null); captureStatus('The start request expired without a matching recording. Review the card and receiver status, then start again.'); return;
  }
  if (Date.now() >= (pending.retryAt || 0)) await sendPending();
}
async function sendPending() {
  if (!pending || sending || !connected) return;
  sending = true; const attempt = pending;
  attempt.retryAt = Date.now() + 5000; save(pendingKey, attempt); buttons();
  try {
    await request('/api/survey/' + attempt.action, {token: state.token, session: attempt.session, ...(attempt.action === 'start' ? {hours: attempt.hours, ...attempt.meta} : {})});
    captureStatus(attempt.action === 'start' ? 'Start accepted. Waiting for the base to confirm recording…' : 'Finish accepted. The base is saving buffered data and restoring the receiver…');
  } catch (error) {
    if (error.status && error.status >= 400 && error.status < 500) {
      setPending(null); captureStatus('Request rejected: ' + error.message);
    } else captureStatus('The ' + attempt.action + ' response was not confirmed. Rechecking the same recording; no new session will be created. ' + error.message);
  } finally { sending = false; buttons(); }
}
async function refresh() {
  if (refreshing) return;
  refreshing = true;
  try {
    state = await request('/api/survey/status');
    connected = true; render(); await reconcilePending();
  } catch (error) {
    connected = false;
    captureStatus('Cannot read base status. An existing SD recording runs independently and may still be recording. Reconnect to check it. ' + error.message);
    $('sdStatus').textContent = 'SD status unavailable while disconnected.';
    $('sdSpace').textContent = 'Used / free space unavailable while disconnected.';
    renderFiles(); buttons();
  } finally { refreshing = false; }
}
async function start() {
  if ($('start').disabled || sending || pending || !validMetadata()) return;
  const hours = Number($('captureHours').value);
  if (!$('captureHours').reportValidity() || !Number.isFinite(hours) || hours < 0.1 || hours > 48 || Math.abs(hours * 10 - Math.round(hours * 10)) > 1e-7) {
    captureStatus('Choose 0.1–48.0 hours in steps of 0.1 (for example, 1.5).'); return;
  }
  const session = [...crypto.getRandomValues(new Uint8Array(16))].map(value => value.toString(16).padStart(2, '0')).join('');
  const meta = metadata(); save('opus-sd-meta', meta); save('opus-sd-hours', hours.toFixed(1));
  setPending({action: 'start', token: state.token, session, hours: hours.toFixed(1), meta, created: Date.now()});
  await sendPending(); await refresh();
}
async function stop() {
  if ($('stop').disabled || pending || !canFinish()) return;
  setPending({action: 'stop', token: state.token, session: state.session, created: Date.now()});
  await sendPending(); await refresh();
}
async function deleteRecording(name) {
  if (sending || pending || !connected || state?.busy || !state?.files?.some(file => file.name === name)) return;
  if (!confirm('Permanently delete ' + name + ' and its diagnostics from the SD card? Download anything you want to keep first.')) return;
  sending = true; buttons();
  try {
    await request('/api/survey/delete', {token: state.token, cid: state.sd?.cid || '', filename: name, confirm: name});
    captureStatus('Deletion requested. Waiting for the recording list to update…');
  } catch (error) { captureStatus('Deletion was not confirmed: ' + error.message + '. Check the recording list before trying again.'); }
  finally { sending = false; await refresh(); buttons(); }
}
async function maintain(action) {
  if (sending || pending || !connected || state?.busy || $(action).disabled) return;
  if (action === 'format' && !confirm('Erase ALL files on this SD card and format it as FAT32? Download any recordings you want to keep first.')) return;
  sending = true; buttons();
  try {
    await request('/api/sd', {action, token: state.token, cid: state.sd?.cid || state.cid || '', confirm: action === 'format' ? 'ERASE' : ''});
    captureStatus('SD ' + action + ' requested. Waiting for the result…');
  } catch (error) { captureStatus('SD request was not confirmed: ' + error.message + '. Check the status before trying again.'); }
  finally { sending = false; await refresh(); buttons(); }
}
async function walkFile(file, visit) {
  for (let offset = 0; offset < file.size; offset += 65536) {
    const bytes = await file.slice(offset, offset + 65536).arrayBuffer();
    visit(bytes);
    if (!(offset % 1048576)) convertStatus('Reading ' + Math.min(100, Math.round((offset + bytes.byteLength) / file.size * 100)) + '% of ' + file.name + '…');
  }
}
function rawWarnings(stats, trailingBytes = 0) {
  return [stats.invalidFrames && stats.invalidFrames + ' damaged UBX frames skipped',
    stats.invalidEpochs && stats.invalidEpochs + ' invalid epochs skipped', stats.skippedBytes && stats.skippedBytes + ' bytes skipped while recovering framing',
    trailingBytes && trailingBytes + ' incomplete final bytes omitted'].filter(Boolean);
}
function showConversion(stats, trailingBytes = 0) {
  const notes = [seconds((stats.last || 0) - (stats.first || 0)) + ' observation span', (stats.epochs || 0) + ' epochs', (stats.dualSatellites || 0) + ' current GPS L1/L2 satellites'];
  if ((stats.last || 0) - (stats.first || 0) < 7200) notes.push('Less than 2 hours: collect longer for OPUS static.');
  if (stats.gaps) notes.push(stats.gaps + ' observation gaps detected.');
  const warnings = rawWarnings(stats, trailingBytes);
  if (warnings.length) notes.push('Recovered data warning: ' + warnings.join('; ') + '. Valid observations can be exported. Review gaps and retain the raw file and reports.');
  if (stats.signals) notes.push('Recorded signals: ' + Object.entries(stats.signals).map(([sys, signals]) => sys + ' ' + signals.join('/')).join(' · ') + '.');
  $('convertQuality').textContent = notes.join(' ');
}
async function importUbx() {
  const file = $('input').files[0]; if (!file || converting) return;
  converting = true; selected = null; buttons();
  try {
    const version = $('rinexVersion').value, interval = Number($('interval').value);
    const converter = new OpusRinex.Converter({version, interval});
    await walkFile(file, bytes => converter.push(bytes));
    if (!converter.stats.epochs) throw new Error('No usable observation epochs found in this file.');
    selected = {file, scan: converter, version, interval, stats: {...converter.stats}, trailingBytes: converter.pending.length};
    showConversion(converter.stats, converter.pending.length);
    convertStatus('Selected ' + file.name + ' (' + megabytes(file.size) + '). Confirm antenna details, then download RINEX.');
  } catch (error) { convertStatus('Could not read UBX: ' + error.message); }
  finally { converting = false; buttons(); }
}
async function importReport() {
  const file = $('reportInput').files[0]; if (!file || converting) return;
  try {
    if (file.size > 1048576) throw new Error('The metadata report must be smaller than 1 MiB.');
    const report = JSON.parse(await file.text());
    const meta = report.metadata || report.meta || (report.antenna ? report : null);
    if (!meta || typeof meta !== 'object' || !meta.antenna) throw new Error('This report has no saved antenna metadata.');
    reportData = report; setMetadata(meta); save('opus-sd-meta', metadata());
    convertStatus('Antenna details loaded from ' + file.name + '. Check that this report belongs to the selected UBX.');
  } catch (error) { convertStatus('Could not load report: ' + error.message); }
}
function download(blob, filename) {
  const url = URL.createObjectURL(blob), link = document.createElement('a');
  link.href = url; link.download = filename; link.click();
  setTimeout(() => URL.revokeObjectURL(url), 60000);
}
async function exportFile(kind) {
  if (!selected || converting || !validMetadata()) return;
  const file = selected.file, meta = metadata(), version = $('rinexVersion').value, interval = Number($('interval').value);
  converting = true; buttons(); save('opus-sd-meta', meta);
  try {
    let converter = selected.scan;
    if (selected.version !== version || selected.interval !== interval) {
      converter = new OpusRinex.Converter({version, interval});
      await walkFile(file, bytes => converter.push(bytes));
      Object.assign(selected, {scan: converter, version, interval});
    }
    const stem = file.name.replace(/\.[^.]*$/, '');
    if (kind === 'rinex') {
      if (version === '2.11' && !converter.exportStats.dualEpochs) throw new Error('No full-cycle GPS L1/L2 pairs found in the selected output epochs. Try original epochs or keep the UBX and conversion report for diagnosis.');
      if (!converter.exportStats.epochs) throw new Error('No usable observations at the selected interval. Try original epochs.');
      const types = converter.observationTypes, writer = new OpusRinex.Converter({version, interval, compact: true, types});
      const encoder = new TextEncoder(); let offset = 0;
      const warnings = rawWarnings(converter.stats, converter.pending.length);
      const stream = new ReadableStream({
        start(controller) { controller.enqueue(encoder.encode(converter.header({...meta, error: warnings.length ? 'Recovered data: ' + warnings.join('; ') : ''}, types))); },
        async pull(controller) {
          while (offset < file.size) {
            const bytes = await file.slice(offset, offset + 65536).arrayBuffer(); offset += bytes.byteLength;
            const body = writer.push(bytes);
            convertStatus('Converting ' + Math.round(offset / file.size * 100) + '% of ' + file.name + '…');
            if (body) { controller.enqueue(encoder.encode(body)); return; }
          }
          controller.close();
        }
      });
      const gzip = $('compression').value === 'gzip' && typeof CompressionStream !== 'undefined';
      const output = await new Response(gzip ? stream.pipeThrough(new CompressionStream('gzip')) : stream).blob();
      download(output, converter.filename(meta.marker, stem) + (gzip ? '.gz' : ''));
    } else download(new Blob([JSON.stringify({filename: file.name, bytes: file.size, metadata: meta, stats: converter.stats, trailingBytes: converter.pending.length,
      outputStats: converter.exportStats, approximateEcef: converter.position, captureReport: reportData, version, intervalSeconds: interval, clockAligned: converter.clockAlign, convertedUtc: new Date().toISOString()}, null, 2)], {type: 'application/json'}), stem + '_conversion.json');
    showConversion(converter.stats, converter.pending.length);
    convertStatus('Download prepared: ' + converter.exportStats.epochs + ' output epochs. ' + (rawWarnings(converter.stats, converter.pending.length).length ? 'Some damaged data was omitted; inspect the warnings below. ' : '') + 'Keep the original UBX and capture diagnostics with your RINEX file.');
  } catch (error) { convertStatus('Conversion failed: ' + error.message); }
  finally { converting = false; buttons(); }
}
setMetadata(read('opus-sd-meta') || read('opus-download-meta')?.meta);
const savedHours = read('opus-sd-hours'); if (savedHours) $('captureHours').value = savedHours;
const savedPending = read(pendingKey);
if (savedPending && ['start', 'stop'].includes(savedPending.action) && /^[0-9a-f]{32}$/.test(savedPending.session) && typeof savedPending.token === 'string') pending = savedPending;
$('start').onclick = start; $('stop').onclick = stop;
for (const action of ['probe', 'format']) $(action).onclick = () => maintain(action);
$('input').onchange = importUbx; $('reportInput').onchange = importReport;
$('rinexVersion').onchange = buttons;
for (const kind of ['rinex', 'report']) $(kind).onclick = () => exportFile(kind);
if (typeof CompressionStream === 'undefined') {
  $('compression').value = 'plain'; $('compression').options[0].disabled = true;
  $('compression').options[0].textContent = 'Gzip unavailable in this browser';
}
document.addEventListener('visibilitychange', () => { if (document.visibilityState === 'visible') refresh(); });
window.addEventListener('online', refresh);
buttons(); refresh(); setInterval(refresh, 2000);
