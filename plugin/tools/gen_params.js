// node plugin/tools/gen_params.js → plugin/params.json (the host parameter list the C++ plugin builds at startup)
const fs = require('fs'), vm = require('vm'), path = require('path'), R = path.join(__dirname, '..', '..');
const ctx = { console, Math, JSON, Object, Array }; vm.createContext(ctx);
for (const f of ['synthdefs.js', 'biquad.js', 'ampdefs.js', 'hostparams.js']) vm.runInContext(fs.readFileSync(path.join(R, f), 'utf8'), ctx);
const out = vm.runInContext('JSON.stringify({ params: hostParams(), pedals: hostPedalDefs() }, null, 1)', ctx);
fs.writeFileSync(path.join(R, 'plugin', 'params.json'), out); console.log('params.json:', JSON.parse(out).params.length, 'parameters');
