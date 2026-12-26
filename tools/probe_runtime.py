"""Read hook-target bytes from the live Gw2-64.exe process (run elevated)."""
import ctypes
import ctypes.wintypes as wt
import re
import struct
import subprocess
import sys

k = ctypes.WinDLL("kernel32", use_last_error=True)
k.OpenProcess.argtypes = [wt.DWORD, wt.BOOL, wt.DWORD]
k.OpenProcess.restype = wt.HANDLE
k.ReadProcessMemory.argtypes = [wt.HANDLE, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_size_t, ctypes.POINTER(ctypes.c_size_t)]
k.CloseHandle.argtypes = [wt.HANDLE]
out = subprocess.check_output(["tasklist", "/FI", "IMAGENAME eq Gw2-64.exe", "/FO", "CSV", "/NH"], text=True, errors="ignore")
m = re.search(r'Gw2-64\.exe","(\d+)', out)
if not m:
    print("game not running")
    sys.exit(1)
pid = int(m.group(1))
h = k.OpenProcess(0x0410, False, pid)
print("pid", pid, "handle", h, "err", ctypes.get_last_error())
ntdll = ctypes.WinDLL("ntdll")

class PBI(ctypes.Structure):
    _fields_ = [("Reserved1", ctypes.c_void_p), ("PebBaseAddress", ctypes.c_void_p), ("Reserved2", ctypes.c_void_p * 2), ("UniqueProcessId", ctypes.c_void_p), ("Reserved3", ctypes.c_void_p)]

pbi = PBI()
ret = ctypes.c_ulong(0)
ntdll.NtQueryInformationProcess.argtypes = [wt.HANDLE, ctypes.c_ulong, ctypes.c_void_p, ctypes.c_ulong, ctypes.POINTER(ctypes.c_ulong)]
ntdll.NtQueryInformationProcess(h, 0, ctypes.byref(pbi), ctypes.sizeof(pbi), ctypes.byref(ret))
def read(addr, n):
    b = ctypes.create_string_buffer(n)
    got = ctypes.c_size_t()
    ok = k.ReadProcessMemory(h, ctypes.c_void_p(addr), b, n, ctypes.byref(got))
    if not ok or got.value != n:
        raise OSError("read failed", hex(addr), ctypes.get_last_error(), got.value)
    return b.raw
peb = struct.unpack("<Q", read(pbi.PebBaseAddress + 0x10, 8))[0]
print("base", hex(peb))
for name, rva in [("chat_text_callback+5", 0x108D205), ("decode", 0x10F2960),
                  ("append", 0x12C3AB0), ("npc", 0x440150)]:
    b = read(peb + rva, 96)
    print(name, hex(peb + rva))
    for i in range(0, len(b), 16):
        print(" %04x: %s" % (i, b[i:i+16].hex(" ")))
