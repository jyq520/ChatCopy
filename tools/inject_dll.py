"""Inject a test DLL into the running Guild Wars 2 process.

Run elevated. The test DLL auto-installs its hooks after a short delay.
Usage: python inject_dll.py <absolute-dll-path>
Exit code is 0 when LoadLibraryW was dispatched and the remote thread finished.
"""
import ctypes
import ctypes.wintypes as wt
import os
import re
import subprocess
import sys
import time

k = ctypes.WinDLL("kernel32", use_last_error=True)
k.OpenProcess.argtypes = [wt.DWORD, wt.BOOL, wt.DWORD]
k.OpenProcess.restype = wt.HANDLE
k.VirtualAllocEx.argtypes = [wt.HANDLE, ctypes.c_void_p, ctypes.c_size_t, wt.DWORD, wt.DWORD]
k.VirtualAllocEx.restype = ctypes.c_void_p
k.WriteProcessMemory.argtypes = [wt.HANDLE, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_size_t, ctypes.POINTER(ctypes.c_size_t)]
k.CreateRemoteThread.argtypes = [wt.HANDLE, ctypes.c_void_p, ctypes.c_size_t, ctypes.c_void_p, ctypes.c_void_p, wt.DWORD, ctypes.c_void_p]
k.CreateRemoteThread.restype = wt.HANDLE
k.WaitForSingleObject.argtypes = [wt.HANDLE, wt.DWORD]
k.GetExitCodeThread.argtypes = [wt.HANDLE, ctypes.POINTER(wt.DWORD)]
k.CloseHandle.argtypes = [wt.HANDLE]

dll = os.path.abspath(sys.argv[1])
if not os.path.isfile(dll):
    print("DLL not found:", dll)
    sys.exit(2)
out = subprocess.check_output(["tasklist", "/FI", "IMAGENAME eq Gw2-64.exe", "/FO", "CSV", "/NH"], text=True, errors="ignore")
m = re.search(r'Gw2-64\.exe","(\d+)', out)
if not m:
    print("Gw2-64.exe not running")
    sys.exit(2)
pid = int(m.group(1))
h = k.OpenProcess(0x1F0FFF, False, pid)
if not h:
    print("OpenProcess failed:", ctypes.get_last_error())
    sys.exit(2)
data = (dll + "\0").encode("utf-16le")
remote = k.VirtualAllocEx(h, None, len(data), 0x3000, 0x04)
if not remote:
    print("VirtualAllocEx failed:", ctypes.get_last_error())
    sys.exit(2)
written = ctypes.c_size_t(0)
if not k.WriteProcessMemory(h, remote, data, len(data), ctypes.byref(written)) or written.value != len(data):
    print("WriteProcessMemory failed:", ctypes.get_last_error())
    sys.exit(2)
load_library = ctypes.cast(k.LoadLibraryW, ctypes.c_void_p).value
th = k.CreateRemoteThread(h, None, 0, load_library, remote, 0, None)
if not th:
    print("CreateRemoteThread failed:", ctypes.get_last_error())
    sys.exit(2)
wr = k.WaitForSingleObject(th, 15000)
code = wt.DWORD(0)
k.GetExitCodeThread(th, ctypes.byref(code))
print("injected pid=%d dll=%s wait=%d LoadLibraryW_exit=%s" % (pid, dll, wr, hex(code.value)))
k.CloseHandle(th)
k.CloseHandle(h)
time.sleep(1.5)
log = os.path.join(os.path.dirname(dll), "capture.jsonl")
print("capture log exists:", os.path.exists(log), "size:", os.path.getsize(log) if os.path.exists(log) else 0)
