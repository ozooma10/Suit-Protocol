const el = id => document.getElementById(id);
const wrist = [
  ['alongMm', 'Toward fingertips', 'mm'], ['acrossMm', 'Across palm', 'mm'],
  ['inwardMm', 'Toward helmet', 'mm'], ['rollDegrees', 'Roll', '°'], ['tiltDegrees', 'Tilt', '°'],
  ['twistDegrees', 'Twist', '°'], ['liftClearanceMm', 'Lift clearance', 'mm']
];
let side = 'leftHand', profile = null;
let canAlign = false, startingAlignment = null;
const carriedControls = ['X', 'Y', 'Z'].flatMap((axis, i) => [
  ['positionMm', 'Move ' + axis, 'mm', i], ['rotationDegrees', 'Rotate ' + axis, '°', i]
]);
let queue = Promise.resolve();
const req = async data => await osfui.request('grip', data, {timeoutMs: 12000});
function refresh() {
  if (!profile) return;
  el('mesh').textContent = profile.wornMeshes.join(' · ');
  el('left').classList.toggle('selected', side === 'leftHand');
  el('right').classList.toggle('selected', side === 'rightHand');
  el('preset').value = profile.baseGrip;
  const included = Boolean(profile.carriedAlignment);
  el('includeAlignment').checked = included;
  el('includeAlignment').disabled = !canAlign;
  el('carryInfo').textContent = canAlign ? 'Position and rotation in the helmet carrier’s local axes.' :
      'This item needs a supported standalone helmet with a carried model.';
  el('alignment').hidden = !included;
  el('resetAlignment').disabled = !included || !canAlign;
  el('carried').disabled = el('hip').disabled = !canAlign;
  if (included) controls('alignment', carriedControls);
  controls('wrist', wrist);
  const finger = el('finger').value.toLowerCase();
  controls('fingers', [
    ['CurlDegrees', 'Base curl'], ['BendDegrees', 'Middle bend'], ['SpreadDegrees', 'Spread']
  ].map(([s, l]) => [finger + s, l, '°']));
}
function controls(container, defs) {
  const parent = el(container);
  parent.replaceChildren();
  for (const [key, label, unit, axis] of defs) {
    const carried = axis !== undefined;
    const row = document.createElement('div');
    row.className = 'row';
    const title = document.createElement('label');
    title.textContent = label;
    title.htmlFor = 'n' + key + (axis ?? '');
    const field = document.createElement('div');
    field.className = 'value';
    const step = unit === 'mm' ? 0.5 : 1;
    const input = document.createElement('input');
    input.type = 'number';
    input.id = title.htmlFor;
    input.step = 'any';
    input.max = carried ? (unit === 'mm' ? 2000 : 180) : (unit === 'mm' ? 100 : 90);
    input.min = key === 'liftClearanceMm' ? 0 : -Number(input.max);
    input.value = carried ? profile.carriedAlignment[key][axis] : profile[side]?.[key] ?? 0;
    function commit() {
      if (!input.reportValidity()) return;
      if (carried) profile.carriedAlignment[key][axis] = Number(input.value);
      else {
        profile[side] ??= {};
        profile[side][key] = Number(input.value);
      }
      saveDraft();
    }
    input.onchange = commit;
    const minus = document.createElement('button'), plus = document.createElement('button');
    minus.textContent = '−';
    plus.textContent = '+';
    minus.ariaLabel = 'Decrease ' + label;
    plus.ariaLabel = 'Increase ' + label;
    function nudge(amount) {
      const next = Number(input.value) + amount;
      if (!Number.isFinite(next)) return;
      input.value =
          Math.min(Number(input.max), Math.max(Number(input.min), Number(next.toFixed(6))));
      commit();
    }
    minus.onclick = () => nudge(-step);
    plus.onclick = () => nudge(step);
    const units = document.createElement('span');
    units.textContent = unit;
    field.append(minus, input, plus, units);
    row.append(title, field);
    parent.append(row);
  }
}
function dispatch(action) {
  const work = queue.then(action);
  queue = work.catch(e => {el('status').textContent = e.message || String(e)});
  return queue;
}
function saveDraft() {
  const snapshot = structuredClone(profile);
  dispatch(async () => {
    await req({op: 'set', offsets: snapshot, baseGrip: snapshot.baseGrip});
    el('status').textContent = 'Preview updated';
  });
}
function run(op) {
  dispatch(async () => {
    const r = await req({op});
    if (r.startingAlignment) {
      startingAlignment = r.startingAlignment;
      canAlign = r.canAlign;
    }
    if (r.presets) {
      el('preset').replaceChildren(
          ...Object.entries(r.presets).map(([id, name]) => new Option(name, id)));
    }
    if (r.profile) {
      profile = r.profile;
      el('helmet').textContent = r.name;
      refresh();
    }
    el('status').textContent = r.path ? 'Saved to ' + r.path : ({
      begin: 'Holding at frame 62',
      reload: 'Installed profile loaded',
      play: 'Playing removal',
      seal: 'Helmet re-equipped',
      carried: 'Pausing the removal in hand at frame 72',
      hip: 'Showing the stowed helmet'
    }[op] || '');
  });
}
el('left').onclick = () => {
  side = 'leftHand';
  refresh()
};
el('right').onclick = () => {
  side = 'rightHand';
  refresh()
};
el('finger').onchange = refresh;
function selectPanel(carry) {
  el('handsPanel').hidden = carry;
  el('carryPanel').hidden = !carry;
  el('tabHands').classList.toggle('selected', !carry);
  el('tabCarry').classList.toggle('selected', carry);
}
el('tabHands').onclick = () => selectPanel(false);
el('tabCarry').onclick = () => selectPanel(true);
el('includeAlignment').onchange = () => {
  if (!profile || !canAlign) return;
  if (el('includeAlignment').checked) profile.carriedAlignment = structuredClone(startingAlignment);
  else delete profile.carriedAlignment;
  refresh();
  saveDraft();
};
el('resetAlignment').onclick = () => {
  profile.carriedAlignment = structuredClone(startingAlignment);
  refresh();
  saveDraft();
};
el('preset').onchange = () => {
  if (profile) {
    profile.baseGrip = el('preset').value;
    saveDraft();
  }
};
el('reset').onclick = () => {
  if (profile) {
    delete profile[side];
    refresh();
    saveDraft();
  }
};
for (const [id, op] of [
         ['inspect', 'begin'], ['play', 'play'], ['seal', 'seal'], ['reload', 'reload'],
         ['export', 'export'], ['carried', 'carried'], ['hip', 'hip']])
  el(id).onclick = () => run(op);
el('close').onclick = () => dispatch(async () => {
  try {
    await req({op: 'close'})
  } finally {
    await osfui.request('menu.close')
  }
});

run('begin');
