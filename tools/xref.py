"""Lists the instructions of HERCULES.EXE that use an address (immediate or memory operand).

Usage: python tools/xref.py [--en] <hex address> [...]
"""
import sys
import capstone
sys.path.insert(0, __import__('os').path.dirname(__file__))
import disasm  # noqa: E402

en = '--en' in sys.argv
args = [a for a in sys.argv[1:] if a != '--en']
if en:
    disasm.EXE = disasm.EXE.with_name('HERCULES_EN.EXE')
d, base, secs = disasm.load()
name, vsize, vaddr, rsize, raw = secs[0]
code = d[raw:raw + rsize]
md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_32)
md.skipdata = True
targets = [int(a, 16) for a in args]
pats = {t: t.to_bytes(4, 'little') for t in targets}
for t, pat in pats.items():
    pos = code.find(pat)
    while pos >= 0:
        # disassemble from a little before, find the instruction holding these bytes
        for start in range(max(0, pos - 8), pos + 1):
            for ins in md.disasm(code[start:pos + 12], base + vaddr + start):
                off = ins.address - (base + vaddr)
                if off <= pos < off + ins.size and off + ins.size >= pos + 4:
                    print(f'{t:08x}  {ins.address:08x}  {ins.mnemonic} {ins.op_str}')
                    break
            else:
                continue
            break
        pos = code.find(pat, pos + 1)
