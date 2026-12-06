/* Saved base position controls. The ESP32 validates and commits the setting. */
(() => {
  'use strict';
  const $ = id => document.getElementById(id);
  const form = $('position-form');
  let loaded = false, dirty = false, saving = false, polling = false, generation = 0, last = null;
  const mode = () => form.elements.mode.value;
  function layout() {
    const fixed = mode() === 'fixed', ecef = $('format').value === 'ecef';
    $('fixed-fields').hidden = !fixed;
    $('fixed-fields').disabled = !fixed;
    $('survey-fields').hidden = fixed;
    $('ecef-fields').hidden = !ecef;
    $('ecef-fields').disabled = !fixed || !ecef;
    $('geodetic-fields').hidden = ecef;
    $('geodetic-fields').disabled = !fixed || ecef;
    $('save').textContent = saving ? 'Saving…' : fixed ? 'Save and use antenna position' : 'Save and start survey-in';
  }
  function populate(data) {
    form.elements.mode.value = data.mode;
    for (const key of ['x', 'y', 'z', 'latitude', 'longitude', 'height', 'accuracy']) $(key).value = data[key];
    loaded = true;
    layout();
  }
  function render(data) {
    last = data;
    const fixed = data.mode === 'fixed';
    $('saved-mode').textContent = `${data.saved ? 'Saved' : 'Default'}: ${fixed ? 'Specified antenna position' : 'Survey-in'}`;
    $('saved-detail').textContent = data.storage_error ? 'Settings could not be verified. Corrections are paused; save your chosen mode again.' :
      data.recording ? 'OPUS recording is active. Stop it before changing position settings.' :
      !data.applied ? `Waiting for receiver: ${data.receiver_status}` :
      fixed ? `Receiver configured. Saved ECEF: ${data.x}, ${data.y}, ${data.z} m. Restored on every power-up.` :
      `Receiver configured for ${data.ready ? 'this boot’s completed survey position' : 'a new survey-in'}. A new survey-in starts after power-up.`;
    $('position-fields').disabled = saving || data.recording;
    if (!loaded || !dirty) populate(data);
    $('save').disabled = saving || data.recording;
  }
  async function refresh() {
    if (saving || polling) return;
    polling = true;
    const startedGeneration = generation;
    try {
      const response = await fetch('/api/base-position', {cache: 'no-store', signal: AbortSignal.timeout(12000)});
      if (!response.ok) throw Error(`HTTP ${response.status}`);
      const data = await response.json();
      if (!saving && startedGeneration === generation) render(data);
    } catch (error) {
      if (!saving && startedGeneration === generation) {
        $('saved-detail').textContent = `Cannot read the base settings: ${error.message}. Reconnecting…`;
        $('position-fields').disabled = true;
      }
    } finally { polling = false; }
  }
  form.addEventListener('input', () => { dirty = true; layout(); });
  form.addEventListener('change', () => { dirty = true; layout(); });
  form.addEventListener('submit', async event => {
    event.preventDefault();
    if (!loaded || saving || last?.recording || !form.reportValidity()) return;
    // Construct before disabling controls, which excludes them from FormData.
    const body = new URLSearchParams(new FormData(form));
    saving = true;
    ++generation;
    $('position-fields').disabled = true;
    $('result').textContent = 'Saving the startup mode and applying it to the receiver…';
    $('result').className = '';
    layout();
    try {
      const response = await fetch('/api/base-position', {method: 'POST', body, signal: AbortSignal.timeout(20000)});
      const data = await response.json();
      if (!response.ok) throw Error(data.error || `HTTP ${response.status}`);
      dirty = false;
      populate(data);
      render(data);
      $('result').textContent = 'Saved in ESP32 nonvolatile storage. Checking receiver status above…';
      $('result').className = 'ok';
    } catch (error) {
      $('result').textContent = `${error.message} Check the saved setting above before retrying.`;
      $('result').className = 'bad';
    } finally {
      saving = false;
      layout();
      await refresh();
    }
  });
  layout();
  refresh();
  setInterval(refresh, 3000);
})();
