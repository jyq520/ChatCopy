"""Offline PE analysis helper: locate call/lea references to hook target RVAs."""
import struct
import sys

path = sys.argv[1] if len(sys.argv) > 1 else r"C:\Game\jizhan2\Gw2-64.exe"
data = open(path, "rb").read()
pe = struct.unpack_from("<I", data, 0x3C)[0]
nsec = struct.unpack_from("<H", data, pe + 6)[0]
optsize = struct.unpack_from("<H", data, pe + 20)[0]
secs = []
for i in range(nsec):
    o = pe + 24 + optsize + i * 40
    name = data[o:o + 8].split(b"\0")[0].decode("ascii", "ignore")
    vs, va, rs, rp = struct.unpack_from("<IIII", data, o + 8)
    secs.append((name, va, vs, rp, rs))
text = next(s for s in secs if s[0] == ".text")
_, va, vs, rp, rs = text
b = data[rp:rp + vs]
targets = {"chat_text_callback": 0x108D200, "append": 0x12C3AB0,
           "decode": 0x10F2960, "npc": 0x440150}
for tn, t in targets.items():
    hits = []
    for i in range(len(b) - 5):
        if b[i] == 0xE8:
            rel = struct.unpack_from("<i", b, i + 1)[0]
            if va + i + 5 + rel == t:
                hits.append(0x140000000 + va + i)
    print(tn, hex(t), "calls", len(hits), [hex(x) for x in hits[:40]])
    refs = []
    for i in range(len(b) - 7):
        if b[i] in (0x48, 0x4C) and b[i + 1] == 0x8D and (b[i + 2] & 0xC7) == 0x05:
            rel = struct.unpack_from("<i", b, i + 3)[0]
            if va + i + 7 + rel == t:
                refs.append(0x140000000 + va + i)
    print(" lea refs", len(refs), [hex(x) for x in refs[:20]])
