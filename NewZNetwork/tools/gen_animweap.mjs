import { loadDb } from './gamedb_read.mjs';
import fs from 'node:fs';
const H = (process.argv[2] || "C:/games/FEAR_Online/FEAR_Online/Game/");
const L = loadDb(H + 'database/Loki.gamedb'), A = loadDb(H + 'database_anim/Anim.gamedb');
const sc = (db) => db.cats.findIndex(c => c.name === '_Structures');
const attr = (db, r, hash) => db.attrs(r).find(a => a.hash === hash);
const sval = (db, r, hash) => { const a = attr(db, r, hash); return a ? db.str(db.val(r, a.idx)) : null; };
// WEAP prop -> prefix from Player_Upper mpAim records
const w2p = new Map(); const sA = sc(A);
for (const c of A.cats) { if (!c.name.startsWith('Player_Upper/Animations/')) continue;
  for (const r of c.recs) { const w = sval(A, r, 0xb1b0854); if (!w || !w.startsWith('WEAP_')) continue; const a = attr(A, r, 0x6e938d4); if (!a) continue; const v = A.val(r, a.idx); if (v === 0xFFFFFFFF) continue; const sr = A.cats[sA].recs[v & 65535]; const an = sval(A, sr, 0x87b8ee23) || '';
    const m = /^MP_(.+)_Aim$/i.exec(an); if (m && /^mpAim$/i.test(r.name) && /Stand\/NoAction\/AnyMovement$/.test(c.name)) { if (!w2p.has(w.toLowerCase())) w2p.set(w.toLowerCase(), m[1]); } } }
console.log('props', w2p.size, [...w2p].map(([k, v]) => k + '=' + v).join(' '));
const out = []; const miss = [];
const wc = L.cats.find(c => c.name === 'Arsenal/Weapons'); const mc = L.cats.find(c => c.name === 'Arsenal/Weapons/Multiplayer');
wc.recs.forEach((r, i) => { const m = mc.recs.find(x => x.name === r.name); if (!m) return; const w = sval(L, m, 0xb24b6af9); const p = w2p.get((w || "").toLowerCase()); if (p) out.push([i, r.name, p]); else miss.push(r.name + ':' + w); });
console.log('mapped', out.length, 'miss', miss.join(' '));
fs.writeFileSync('weap_prefix.json', JSON.stringify(out));
console.log(out.map(o => o.join(':')).join(' '));
let c = ''; let line = '    ';
for (const [i, n, p] of out) { const e = `{"${n.toLowerCase()}","${p}"}, `; if (line.length + e.length > 170) { c += line.trimEnd() + '\n'; line = '    '; } line += e; }
c += line.trimEnd() + '\n'; fs.writeFileSync('../fo_animweap.inc', c); console.log('entries', out.length);
