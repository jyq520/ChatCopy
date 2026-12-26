"""Call a no-argument exported function in a DLL already loaded inside Gw2-64.exe.
Run elevated. Usage: python call_export.py <module-name> <export-name>
"""
import ctypes
import ctypes.wintypes as wt
import os
import re
import struct
import subprocess
import sys

k = ctypes.WinDLL("kernel32", use_last_error=True)
k.OpenProcess.argtypes = [wt.DWORD, wt.BOOL, wt.DWORD]
k.OpenProcess.restype = wt.HANDLE
k.CreateToolhelp32Snapshot.argtypes = [wt.DWORD, wt.DWORD]
k.CreateToolhelp32Snapshot.restype = wt.HANDLE
k.CreateRemoteThread.argtypes = [wt.HANDLE, ctypes.c_void_p, ctypes.c_size_t, ctypes.c_void_p, ctypes.c_void_p, wt.DWORD, ctypes.c_void_p]
k.CreateRemoteThread.restype = wt.HANDLE
k.WaitForSingleObject.argtypes = [wt.HANDLE, wt.DWORD]
k.GetExitCodeThread.argtypes = [wt.HANDLE, ctypes.POINTER(wt.DWORD)]
k.CloseHandle.argtypes = [wt.HANDLE]

class MODULEENTRY32W(ctypes.Structure):
    _fields_ = [("dwSize", wt.DWORD), ("th32ModuleID", wt.DWORD), ("th32ProcessID", wt.DWORD),
                ("GlblcntUsage", wt.DWORD), ("ProccntUsage", wt.DWORD),
                ("modBaseAddr", ctypes.c_void_p), ("modBaseSize", wt.DWORD),
                ("hModule", wt.HMODULE), ("szModule", wt.WCHAR * 256),
                ("szExePath", wt.WCHAR * 260)]

k.Module32FirstW.argtypes = [wt.HANDLE, ctypes.POINTER(MODULEENTRY32W)]
k.Module32FirstW.restype = wt.BOOL
k.Module32NextW.argtypes = [wt.HANDLE, ctypes.POINTER(MODULEENTRY32W)]
k.Module32NextW.restype = wt.BOOL

module_name = sys.argv[1]
export_name = sys.argv[2]
arg_value = int(sys.argv[3], 0) if len(sys.argv) > 3 else None
out = subprocess.check_output(["tasklist", "/FI", "IMAGENAME eq Gw2-64.exe", "/FO", "CSV", "/NH"], text=True, errors="ignore")
pid = int(re.search(r'Gw2-64\.exe","(\d+)', out).group(1))
h = k.OpenProcess(0x1F0FFF, False, pid)
if not h:
    print("OpenProcess failed", ctypes.get_last_error()); sys.exit(2)
snap = k.CreateToolhelp32Snapshot(0x18, pid)
if not snap or snap == ctypes.c_void_p(-1).value:
    print("snapshot failed", ctypes.get_last_error()); sys.exit(2)
me = MODULEENTRY32W(); me.dwSize = ctypes.sizeof(me)
mod = None
if k.Module32FirstW(snap, ctypes.byref(me)):
    while True:
        if me.szModule.lower() == module_name.lower():
            mod = (me.modBaseAddr, me.szExePath); break
        if not k.Module32NextW(snap, ctypes.byref(me)): break
k.CloseHandle(snap)
if not mod:
    print("module not found", module_name); sys.exit(2)
data = open(mod[1], "rb").read()
pe = struct.unpack_from("<I", data, 0x3C)[0]
export_rva, export_size = struct.unpack_from("<II", data, pe + 24 + 112)[0:2]
# DataDirectory[0] is at optional header + 112
expdir_off = None
nsec = struct.unpack_from("<H", data, pe + 6)[0]
optsize = struct.unpack_from("<H", data, pe + 20)[0]
for i in range(nsec):
    o = pe + 24 + optsize + i * 40
    vs, va, rs, rp = struct.unpack_from("<IIII", data, o + 8)
    if va <= export_rva < va + max(vs, rs):
        expdir_off = rp + export_rva - va; break
nfuncs, nnames, funcs_rva, names_rva, ords_rva = struct.unpack_from("<IIIII", data, expdir_off + 20)
def rva_off(r):
    for i in range(nsec):
        o = pe + 24 + optsize + i * 40
        vs, va, rs, rp = struct.unpack_from("<IIII", data, o + 8)
        if va <= r < va + max(vs, rs): return rp + r - va
    raise ValueError("rva")
rva = None
for i in range(nnames):
    name_rva = struct.unpack_from("<I", data, rva_off(names_rva) + i * 4)[0]
    o = rva_off(name_rva)
    name = data[o:data.index(b"\0", o)].decode("ascii")
    if name == export_name:
        ordi = struct.unpack_from("<H", data, rva_off(ords_rva) + i * 2)[0]
        rva = struct.unpack_from("<I", data, rva_off(funcs_rva) + ordi * 4)[0]
        break
if rva is None:
    print("export not found", export_name); sys.exit(2)
remote_fn = mod[0] + rva
lp = ctypes.c_void_p(arg_value) if arg_value is not None else None
th = k.CreateRemoteThread(h, None, 0, remote_fn, lp, 0, None)
if not th:
    print("CreateRemoteThread failed", ctypes.get_last_error()); sys.exit(2)
k.WaitForSingleObject(th, 15000)
code = wt.DWORD(0); k.GetExitCodeThread(th, ctypes.byref(code))
print("called %s!%s at %#x -> %d" % (module_name, export_name, remote_fn, code.value))
k.CloseHandle(th); k.CloseHandle(h)
