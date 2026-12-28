// Checks that the /hf page's designBq() (data/www/hf.html) draws the filters
// the TAS57xx driver designs: reads hf_designs' lines on stdin.
'use strict';
const fs = require('fs');
const html = fs.readFileSync(process.argv[2], 'utf8');
const at = html.indexOf('function designBq(');
const script = html.slice(html.lastIndexOf('<script', at), html.indexOf('</script>', at));
const grab = (re) => { const m = script.match(re); if (!m) throw new Error('missing ' + re); return m[0]; };
const fn = (name) => {
  const start = script.indexOf('function ' + name + '(');
  if (start < 0) throw new Error('missing ' + name);
  let depth = 0, i = script.indexOf('{', start);
  for (; i < script.length; i++) {
    if (script[i] === '{') depth++;
    else if (script[i] === '}' && --depth === 0) break;
  }
  return script.slice(start, i + 1);
};
const src = [grab(/var T_BYPASS=[^;]*;/), grab(/var GAIN_MIN=[^;]*;/),
  grab(/var SUBQ=[^;]*;/), grab(/var S_CHEB=[^;]*;/),
  ...['peakC', 'peakBeta', 'octHz', 'chebyBq', 'designBq'].map(fn),
  'module.exports=designBq;'].join('\n');
const m = { exports: null };
new Function('module', src)(m);
const designBq = m.exports;
const db = (c, f, fs) => {
  const w = 2 * Math.PI * f / fs;
  const nr = c.b0 + c.b1 * Math.cos(w) + c.b2 * Math.cos(2 * w);
  const ni = -c.b1 * Math.sin(w) - c.b2 * Math.sin(2 * w);
  const dr = 1 + c.a1 * Math.cos(w) + c.a2 * Math.cos(2 * w);
  const di = -c.a1 * Math.sin(w) - c.a2 * Math.sin(2 * w);
  return 10 * Math.log10((nr * nr + ni * ni) / (dr * dr + di * di));
};
let n = 0, worst = 0, worstCase = '';
for (const line of fs.readFileSync(0, 'utf8').split('\n')) {
  if (!line) continue;
  const d = JSON.parse(line);
  const fw = { b0: d.c[0], b1: d.c[1], b2: d.c[2], a1: d.c[3], a2: d.c[4] };
  const ui = designBq({ type: d.type, sub: d.sub, freq: d.freq, q: d.q, gain: d.gain }, d.fs);
  for (let k = 0; k < 200; k++) {
    const f = 10 * Math.pow(Math.min(20000, 0.45 * d.fs) / 10, k / 199);
    const a = db(fw, f, d.fs), b = db(ui, f, d.fs);
    if (a < -100 && b < -100) continue;
    const e = Math.abs(a - b);
    if (e > worst) { worst = e; worstCase = JSON.stringify(d); }
  }
  n++;
}
console.log(`${n} designs: page vs driver, worst ${worst.toExponential(2)} dB` +
            (worst > 1e-4 ? ' at ' + worstCase : ''));
process.exit(worst > 1e-4 ? 1 : 0);
