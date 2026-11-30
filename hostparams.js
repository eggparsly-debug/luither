// ───────────────────────── DAW automation: the parameters the plugin exposes to the host ─────────────────────────
// One list, used by the page (to keep the host in sync) and by the C++ plugin (plugin/params.json is generated from it).
// IDs are permanent: a project's automation lanes are tied to them, so never rename or reuse one.
const HOST_GROUP = { src: 'Pickup', osc: 'Osc', f1: 'Filter 1', f2: 'Filter 2', mfx: 'Mod FX', ps: 'Pitch shift', gate: 'Gate', amp: 'Synth amp',
  lfo1: 'LFO 1', lfo2: 'LFO 2', env1: 'Env 1', env2: 'Env 2', fol: 'Follower', tempo: 'Synth' };
// builder controls that the engine can change on the fly: [path, name, min, max, step]
const HOST_BUILDER = [
  ['ex.pos', 'Pluck/bow position', .02, .5, 0], ['ex.pickStiff', 'Pick stiffness', 0, 1, 0], ['ex.fingerSoft', 'Finger softness', 0, 1, 0], ['ex.hammerHard', 'Hammer hardness', 0, 1, 0],
  ['ex.pressure', 'Bow pressure', 0, 1, 0], ['ex.speed', 'Bow speed', 0, 1, 0], ['ex.attack', 'Exciter attack', .005, 2, 0], ['ex.release', 'Exciter release', .01, 2, 0],
  ['ex.ebow', 'E-bow strength', 0, 1, 0], ['ex.wind', 'Wind speed', 0, 1, 0], ['ex.gust', 'Wind gustiness', 0, 1, 0], ['ex.humanize', 'Humanize', 0, 1, 0],
  ['ex.vibDepth', 'Vibrato depth', 0, 60, 0], ['ex.vibRate', 'Vibrato rate', 2, 9, 0], ['ex.vibDelay', 'Vibrato fade-in', 0, 2, 0], ['ex.drone', 'Drone level', 0, 1, 0],
  ['ex.fretNoise', 'Fret-hand noise', 0, 1, 0], ['ex.slideTime', 'Slide speed', .03, .5, 0],
  ['nk.buzz', 'Fret buzz', 0, 1, 0], ['nk.jawari', 'Jawari', 0, 1, 0], ['nk.glide', 'Legato glide', .001, .5, 0], ['nk.pbRange', 'Pitch-bend range', 0, 12, 1],
  ['nk.pressBend', 'Press-bend range', 0, 4, .5], ['nk.mute', 'Key-up mute time', .03, 2, 0], ['nk.coupling', 'Bridge coupling', 0, 1, 0], ['nk.sympC', 'Sympathetic coupling', 0, 1, 0],
  ['pk.mag', 'Magnetic pickup', 0, 1.5, 0], ['pk.magPos', 'Magnetic position', .02, .5, 0], ['pk.piezo', 'Piezo pickup', 0, 1.5, 0], ['pk.mic', 'Microphone', 0, 1.5, 0], ['pk.master', 'Output level', 0, 3, 0],
];
const HOST_PEDAL_SLOTS = 8, HOST_PEDAL_KNOBS = 7;
function hostParams() {
  const L = [], add = (id, name, path, min, max, def, o = {}) => L.push({ id, name, path, min, max, def, log: !!o.log, step: o.step || 0, bool: !!o.bool });
  for (let i = 1; i <= 8; i++) add('m' + i, 'Macro ' + i, 'syn.macro' + i, 0, 1, 0);
  for (const k in SP) { if (SPHYS[k] || k.startsWith('macro')) continue; const g = HOST_GROUP[k.split('_')[0]] || 'Synth';
    add('syn_' + k, g + ' ' + SP[k][0], 'syn.' + k, SP[k][1], SP[k][2], SP[k][3], { log: SP[k][4] }); }
  for (const [path, name, min, max, step] of HOST_BUILDER) add(path.replace('.', '_'), name, path, min, max, min, { step });
  add('amp_on', 'Amp on', 'amp.on', 0, 1, 0, { bool: true, step: 1 });
  for (const k in AHP) add('amp_' + k, 'Amp ' + AHP[k][0], 'amp.head.' + k, AHP[k][1], AHP[k][2], AHP[k][3], { step: AHP[k][4] || 0, log: k === 'tight' });
  add('amp_out', 'Amp output', 'amp.out', -24, 12, 0); add('cab_pos', 'Cab mic position', 'amp.cab.pos', 0, 1, .3); add('cab_dist', 'Cab mic distance', 'amp.cab.dist', 0, 1, .3);
  // pedals: by slot (left to right across the pre then post boards); knob k is the pedal's k-th knob, 0–100% of its range
  for (let s = 1; s <= HOST_PEDAL_SLOTS; s++) { add('ped' + s + '_on', 'Pedal ' + s + ' on', 'ped.' + s + '.on', 0, 1, 1, { bool: true, step: 1 });
    for (let k = 1; k <= HOST_PEDAL_KNOBS; k++) add('ped' + s + '_k' + k, 'Pedal ' + s + ' knob ' + k, 'ped.' + s + '.' + k, 0, 1, .5); }
  return L;
}
// pedal knob ranges, so the plugin can map 0–1 onto each pedal's own knobs
function hostPedalDefs() { const d = {}; for (const t in PEDALS) d[t] = PEDALS[t].params.map(q => ({ key: q[0], min: q[2], max: q[3], log: !!q[5], round: q[6] === 'bit' || q[6] === '×' })); return d; }

// read / write one parameter's real value in the instrument config
function hpPedal(slot) { const a = cfg.amp; if (!a) return null; const all = [...(a.pre || []), ...(a.post || [])]; return all[slot - 1] || null; }
function hpGet(P) {
  const s = P.path.split('.');
  if (s[0] === 'syn') return cfg.synth?.p?.[s[1]] ?? P.def;
  if (s[0] === 'amp') { const a = cfg.amp || {}; if (s[1] === 'on') return a.on ? 1 : 0; if (s[1] === 'out') return a.out || 0; return (a[s[1]] || {})[s[2]] ?? P.def; }
  if (s[0] === 'ped') { const d = hpPedal(+s[1]); if (!d) return null; if (s[2] === 'on') return d.on ? 1 : 0;
    const q = PEDALS[d.type]?.params[+s[2] - 1]; if (!q) return null; const v = d.p[q[0]] ?? q[4]; return q[5] ? Math.log(v / q[2]) / Math.log(q[3] / q[2]) : (v - q[2]) / (q[3] - q[2]); }
  return cfg[s[0]]?.[s[1]] ?? P.def;
}
function hpSet(P, v) {
  const s = P.path.split('.');
  if (s[0] === 'syn') { cfg.synth.p[s[1]] = v; return 'synth'; }
  if (s[0] === 'amp') { const a = cfg.amp; if (s[1] === 'on') a.on = v >= .5; else if (s[1] === 'out') a.out = v; else a[s[1]][s[2]] = s[2] === 'stages' ? Math.round(v) : v; return 'amp'; }
  if (s[0] === 'ped') { const d = hpPedal(+s[1]); if (!d) return null; if (s[2] === 'on') { d.on = v >= .5; return 'amp'; }
    const q = PEDALS[d.type]?.params[+s[2] - 1]; if (!q) return null; let x = q[5] ? q[2] * Math.pow(q[3] / q[2], v) : q[2] + (q[3] - q[2]) * v;
    if (q[6] === 'bit' || q[6] === '×') x = Math.round(x); d.p[q[0]] = x; return 'amp'; }
  cfg[s[0]][s[1]] = v; return s[0];
}
