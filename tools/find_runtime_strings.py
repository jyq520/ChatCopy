"""Search live Gw2-64.exe memory for UTF-16LE strings and show their context.
Run elevated. Usage: python find_runtime_strings.py "substring" [max_hits]
"""
import ctypes
import ctypes.wintypes as wt
import re
import struct
import subprocess
import sys
import time

k = ctypes.WinDLL("kernel32", use_last_error=True)
k.OpenProcess.argtypes = [wt.DWORD, wt.BOOL, wt.DWORD]
k.OpenProcess.restype = wt.HANDLE
k.VirtualQueryEx.argtypes = [wt.HANDLE, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_size_t]
k.VirtualQueryEx.restype = ctypes.c_size_t
k.ReadProcessMemory.argtypes = [wt.HANDLE, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_size_t, ctypes.POINTER(ctypes.c_size_t)]
k.CloseHandle.argtypes = [wt.HANDLE]

class MBI(ctypes.Structure):
    _fields_ = [("BaseAddress", ctypes.c_void_p), ("AllocationBase", ctypes.c_void_p),
                ("AllocationProtect", wt.DWORD), ("PartitionId", wt.WORD),
                ("RegionSize", ctypes.c_size_t), ("State", wt.DWORD),
                ("Protect", wt.DWORD), ("Type", wt.DWORD)]

needle = sys.argv[1].encode("utf-16le")
max_hits = int(sys.argv[2]) if len(sys.argv) > 2 else 30
out = subprocess.check_output(["tasklist", "/FI", "IMAGENAME eq Gw2-64.exe", "/FO", "CSV", "/NH"], text=True, errors="ignore")
m = re.search(r'Gw2-64\.exe","(\d+)', out)
pid = int(m.group(1))
h = k.OpenProcess(0x0410, False, pid)
def read(addr, n):
    b = ctypes.create_string_buffer(n); got = ctypes.c_size_t()
    if not k.ReadProcessMemory(h, ctypes.c_void_p(addr), b, n, ctypes.byref(got)):
        return None
    return b.raw[:got.value]

hits = []
t0 = time.time()
addr = 0
while True:
    mbi = MBI()
    r = k.VirtualQueryEx(h, ctypes.c_void_p(addr), ctypes.byref(mbi), ctypes.sizeof(mbi))
    if not r:
        break
    base = mbi.BaseAddress or 0
    size = mbi.RegionSize
    if mbi.State == 0x1000 and size > 0:
        prot = mbi.Protect & 0xFF
        if prot in (0x02, 0x04, 0x20, 0x08, 0x10, 0x40, 0x80) and not (mbi.Protect & 0x100):
            off = 0
            chunk = 16 * 1024 * 1024
            while off < size and len(hits) < max_hits * 20:
                sz = min(chunk, size - off)
                data = read(base + off, sz)
                if data:
                    pos = 0
                    while True:
                        i = data.find(needle, pos)
                        if i < 0: break
                        hits.append((base + off + i, mbi.Type, size, mbi.AllocationBase or 0, mbi.RegionSize))
                        pos = i + 2
                        if len(hits) >= max_hits * 20: break
                off += chunk
    addr = base + size
    if addr == 0: break

print("pid", pid, "hits", len(hits), "elapsed", round(time.time() - t0, 1))
seen = set()
shown = 0
for a, typ, rsize, abase, asize in hits:
    start = a - 160
    data = read(start, 2400)
    if not data: continue
    # Find NUL-delimited-ish display window around needle
    w = data.decode("utf-16le", errors="replace")
    idx = w.find(sys.argv[1])
    if idx < 0: continue
    lo = max(0, idx - 80)
    # previous NUL is a decent start if close
    prev_nul = w.rfind("\0", 0, idx)
    if prev_nul >= 0 and idx - prev_nul < 120:
        lo = prev_nul + 1
    s = w[lo:idx + 160].split("\0", 1)[0]
    key = (a, s[:50])
    if key in seen: continue
    seen.add(key)
    print(f"@{a:#x} alloc={abase:#x}+{asize:#x} type={typ:#x} region={rsize:#x} ctx={ascii(s[:240])}")
    shown += 1
    if shown >= max_hits: break
k.CloseHandle(h)
