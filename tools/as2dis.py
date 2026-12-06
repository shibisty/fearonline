#!/usr/bin/env python3
"""Minimal AS2 (SWF/GFX) disassembler: dump the function(s) that reference a given constant."""
import struct, sys

NAMES = {0x04:'NextFrame',0x05:'PrevFrame',0x06:'Play',0x07:'Stop',0x0a:'Add',0x0b:'Subtract',0x0c:'Multiply',0x0d:'Divide',
 0x0e:'Equals',0x0f:'Less',0x10:'And',0x11:'Or',0x12:'Not',0x13:'StringEquals',0x14:'StringLength',0x15:'StringExtract',0x17:'Pop',
 0x18:'ToInteger',0x1c:'GetVariable',0x1d:'SetVariable',0x20:'SetTarget2',0x21:'StringAdd',0x22:'GetProperty',0x23:'SetProperty',
 0x24:'CloneSprite',0x25:'RemoveSprite',0x26:'Trace',0x27:'StartDrag',0x28:'EndDrag',0x29:'StringLess',0x2a:'Throw',0x2b:'CastOp',
 0x2c:'ImplementsOp',0x30:'RandomNumber',0x31:'MBStringLength',0x32:'CharToAscii',0x33:'AsciiToChar',0x34:'GetTime',0x35:'MBStringExtract',
 0x36:'MBCharToAscii',0x37:'MBAsciiToChar',0x3a:'Delete',0x3b:'Delete2',0x3c:'DefineLocal',0x3d:'CallFunction',0x3e:'Return',0x3f:'Modulo',
 0x40:'NewObject',0x41:'DefineLocal2',0x42:'InitArray',0x43:'InitObject',0x44:'TypeOf',0x45:'TargetPath',0x46:'Enumerate',0x47:'Add2',
 0x48:'Less2',0x49:'Equals2',0x4a:'ToNumber',0x4b:'ToString',0x4c:'PushDuplicate',0x4d:'StackSwap',0x4e:'GetMember',0x4f:'SetMember',
 0x50:'Increment',0x51:'Decrement',0x52:'CallMethod',0x53:'NewMethod',0x54:'InstanceOf',0x55:'Enumerate2',0x60:'BitAnd',0x61:'BitOr',
 0x62:'BitXor',0x63:'BitLShift',0x64:'BitRShift',0x65:'BitURShift',0x66:'StrictEquals',0x67:'Greater',0x68:'StringGreater',0x69:'Extends',
 0x81:'GotoFrame',0x83:'GetURL',0x87:'StoreRegister',0x88:'ConstantPool',0x8a:'WaitForFrame',0x8b:'SetTarget',0x8c:'GotoLabel',
 0x8d:'WaitForFrame2',0x8e:'DefineFunction2',0x8f:'Try',0x94:'With',0x96:'Push',0x99:'Jump',0x9a:'GetURL2',0x9b:'DefineFunction',
 0x9d:'If',0x9e:'Call',0x9f:'GotoFrame2'}

def cstr(b, p):
    e = b.index(b'\0', p); return b[p:e].decode('latin1'), e + 1

def dis(code, base, pool, out, depth=0, needle=None):
    """Disassemble a code block; returns True if needle constant referenced."""
    p = 0; found = False; lines = []
    while p < len(code):
        op = code[p]; p += 1
        if op == 0: break
        ln = 0
        if op >= 0x80:
            ln = struct.unpack('<H', code[p:p+2])[0]; p += 2
        data = code[p:p+ln]; p += ln
        addr = base + p - ln - (3 if op >= 0x80 else 1)
        ind = '  ' * depth
        if op == 0x88:
            n = struct.unpack('<H', data[:2])[0]; q = 2; pool = []
            for _ in range(n):
                s, q = cstr(data, q); pool.append(s)
            lines.append(f'{ind}{addr:06x} ConstantPool[{n}]')
        elif op == 0x96:
            q = 0; vals = []
            while q < len(data):
                t = data[q]; q += 1
                if t == 0: s, q = cstr(data, q); vals.append(repr(s))
                elif t == 1: vals.append('%g' % struct.unpack('<f', data[q:q+4])[0]); q += 4
                elif t == 2: vals.append('null')
                elif t == 3: vals.append('undefined')
                elif t == 4: vals.append('r%d' % data[q]); q += 1
                elif t == 5: vals.append('true' if data[q] else 'false'); q += 1
                elif t == 6: vals.append('%g' % struct.unpack('<d', data[q+4:q+8] + data[q:q+4])[0]); q += 8
                elif t == 7: vals.append(str(struct.unpack('<i', data[q:q+4])[0])); q += 4
                elif t == 8:
                    i = data[q]; q += 1; s = pool[i] if i < len(pool) else '?'; vals.append(repr(s))
                    if needle and s == needle: found = True
                elif t == 9:
                    i = struct.unpack('<H', data[q:q+2])[0]; q += 2; s = pool[i] if i < len(pool) else '?'; vals.append(repr(s))
                    if needle and s == needle: found = True
                else: vals.append('?t%d' % t); break
            lines.append(f'{ind}{addr:06x} Push {", ".join(vals)}')
        elif op in (0x8e, 0x9b):
            q = 0
            name, q = cstr(data, q)
            if op == 0x8e:
                nparams = struct.unpack('<H', data[q:q+2])[0]; q += 2
                regs = data[q]; q += 1
                flags = struct.unpack('<H', data[q:q+2])[0]; q += 2
                params = []
                for _ in range(nparams):
                    r = data[q]; q += 1; s, q = cstr(data, q); params.append(f'r{r}={s}')
            else:
                nparams = struct.unpack('<H', data[q:q+2])[0]; q += 2
                params = []
                for _ in range(nparams):
                    s, q = cstr(data, q); params.append(s)
                flags = 0
            csize = struct.unpack('<H', data[q:q+2])[0]; q += 2
            body = code[p:p+csize]; p += csize
            lines.append(f'{ind}{addr:06x} DefineFunction{"2" if op==0x8e else ""} {name!r}({", ".join(params)}) flags=0x{flags:x} size={csize}')
            sub = []
            f2 = dis(body, base + p - csize, pool, sub, depth + 1, needle)
            if f2:
                found = True
                lines.extend(sub)
            else:
                lines.append(f'{ind}  ... (body {csize} bytes, no reference)')
        elif op == 0x87:
            lines.append(f'{ind}{addr:06x} StoreRegister r{data[0]}')
        elif op in (0x99, 0x9d):
            off = struct.unpack('<h', data[:2])[0]
            lines.append(f'{ind}{addr:06x} {NAMES[op]} -> {base + p + off:06x}')
        elif op == 0x94:
            sz = struct.unpack('<H', data[:2])[0]
            lines.append(f'{ind}{addr:06x} With size={sz}')
        else:
            lines.append(f'{ind}{addr:06x} {NAMES.get(op, "op%02x" % op)}{" " + data.hex() if data else ""}')
    if depth == 0 or found:
        out.extend(lines)
    return found

def main():
    path, needle = sys.argv[1], sys.argv[2]
    d = open(path, 'rb').read()
    pos = 8
    nbits = d[pos] >> 3; pos += (5 + 4 * nbits + 7) // 8; pos += 4
    while pos < len(d):
        cl = struct.unpack('<H', d[pos:pos+2])[0]; pos += 2
        code = cl >> 6; ln = cl & 0x3f
        if ln == 0x3f: ln = struct.unpack('<I', d[pos:pos+4])[0]; pos += 4
        body = d[pos:pos+ln]; start = pos; pos += ln
        if code in (12, 59):
            off = 2 if code == 59 else 0
            if needle.encode() not in body: continue
            out = []
            found = dis(body[off:], start + off, [], out, 0, needle)
            if found:
                print(f'=== tag {code} at {start:#x} ({ln} bytes) ===')
                print('\n'.join(out))

main()
