"""Annotated Thumb/ARM disassembly of the decrypted BK7231N Tuya app (load base 0x10000).
usage: python dis.py APP.bin START END [arm]   (addresses are CPU addresses)"""
import re, struct, sys
import capstone as cs

B = 0x10000
d = open(sys.argv[1], 'rb').read()
start, end = int(sys.argv[2], 16), int(sys.argv[3], 16)
mode = cs.CS_MODE_ARM if len(sys.argv) > 4 else cs.CS_MODE_THUMB
md = cs.Cs(cs.CS_ARCH_ARM, mode)
md.skipdata = True  # keep going over literal pools

def s_at(a):
    o = a - B
    if not 0 <= o < len(d): return None
    m = re.match(rb'[\n\r]*[ -~]{4,}', d[o:o + 120])
    return m.group().decode(errors='replace').strip() if m else None

for ins in md.disasm(d[start - B:end - B], start):
    note = ''
    m = re.search(r'\[pc, #(0x[0-9a-f]+|\d+)\]', ins.op_str)
    if ins.mnemonic.startswith('ldr') and m:
        lit = ((ins.address + (4 if mode == cs.CS_MODE_THUMB else 8)) & ~3) + int(m.group(1), 0)
        if 0 <= lit - B < len(d) - 4:
            v = struct.unpack_from('<I', d, lit - B)[0]
            s = s_at(v)
            note = f'; ={v:#x}' + (f' "{s[:70]}"' if s else '')
    print(f'{ins.address:08x}  {ins.mnemonic:8s} {ins.op_str}{note}')
