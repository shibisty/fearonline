import fs from 'node:fs';
export function loadDb(path) {
  const u = new Uint8Array(fs.readFileSync(path)); const dv = new DataView(u.buffer, u.byteOffset, u.byteLength);
  const bl = dv.getUint32(8, true), ncat = dv.getUint32(12, true), nattr = dv.getUint32(24, true), B = 28;
  const str = (o) => { if (o >= bl) return null; let e = B + o; while (e < B + bl && u[e]) e++; return Buffer.from(u.subarray(B + o, e)).toString('latin1'); };
  const attrAt = B + bl; let p = attrAt + nattr * 8 + 4; const cats = [];
  for (let c = 0; c < ncat; c++) {
    const name = str(dv.getUint32(p, true)) ?? '', nr = dv.getUint32(p + 4, true); p += 12; const recs = [];
    for (let r = 0; r < nr; r++) { const nv = dv.getUint32(p + 4, true), na = dv.getUint32(p + 8, true), ast = dv.getUint32(p + 12, true); recs.push({ name: str(dv.getUint32(p, true)), na, ast, vals: p + 20, nv, w4: dv.getUint32(p + 16, true) }); p += 20 + nv * 4; }
    cats.push({ name, recs });
  }
  const attrs = (r) => Array.from({ length: r.na }, (_, i) => { const a = attrAt + (r.ast + i) * 8; return { hash: dv.getUint32(a, true), type: u[a + 4] & 15, count: u[a + 5], idx: dv.getUint16(a + 6, true) }; });
  const val = (r, i) => dv.getUint32(r.vals + i * 4, true);
  const fval = (r, i) => dv.getFloat32(r.vals + i * 4, true);
  return { cats, attrs, val, fval, str };
}
export function dumpRec(db, r, depth = 0, maxDepth = 2) {
  const out = []; const sc = db.cats.findIndex(c => c.name === '_Structures');
  for (const a of db.attrs(r)) {
    const vs = [];
    for (let i = 0; i < a.count; i++) {
      const v = db.val(r, a.idx + i);
      if (a.type === 3 || a.type === 4) vs.push(JSON.stringify(db.str(v)));
      else if (a.type === 9) { if (v === 0xFFFFFFFF) vs.push('null'); else if ((v >>> 16) === sc && depth < maxDepth) vs.push('{' + dumpRec(db, db.cats[sc].recs[v & 65535], depth + 1, maxDepth).join('; ') + '}'); else vs.push('ref ' + (db.cats[v >>> 16]?.name) + '/' + (db.cats[v >>> 16]?.recs[v & 65535]?.name)); }
      else if (a.type === 2) vs.push(db.fval(r, a.idx + i).toFixed(3)); else vs.push(String(v | 0));
    }
    out.push('  '.repeat(depth) + 'h' + a.hash.toString(16) + ' t' + a.type + ' = ' + vs.join(', '));
  }
  return out;
}
