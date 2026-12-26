import ctypes, ctypes.wintypes as wt, struct, subprocess, re, sys
k=ctypes.WinDLL('kernel32', use_last_error=True)
k.OpenProcess.restype=wt.HANDLE; k.OpenProcess.argtypes=[wt.DWORD,wt.BOOL,wt.DWORD]
k.ReadProcessMemory.argtypes=[wt.HANDLE,ctypes.c_void_p,ctypes.c_void_p,ctypes.c_size_t,ctypes.POINTER(ctypes.c_size_t)]
k.CloseHandle.argtypes=[wt.HANDLE]
out=subprocess.check_output(['tasklist','/FI','IMAGENAME eq Gw2-64.exe','/FO','CSV','/NH'],text=True,errors='ignore')
m=re.search(r'Gw2-64\.exe","(\d+)"',out); pid=int(m.group(1)); print('pid',pid,flush=True)
h=k.OpenProcess(0x0410,False,pid)
def rd(addr,n):
    b=ctypes.create_string_buffer(n); got=ctypes.c_size_t()
    if not k.ReadProcessMemory(h,ctypes.c_void_p(addr),b,n,ctypes.byref(got)) or got.value!=n: raise OSError(ctypes.get_last_error())
    return b.raw
# module base from PE header via main module base? use EnumProcessModules unavailable; read PEB? get via toolhelp
ntdll=ctypes.WinDLL('ntdll')
class PBI(ctypes.Structure):
    _fields_=[('Reserved1',ctypes.c_void_p),('PebBaseAddress',ctypes.c_void_p),('Reserved2',ctypes.c_void_p*2),('UniqueProcessId',ctypes.c_void_p),('Reserved3',ctypes.c_void_p)]
pbi=PBI(); ret=ctypes.c_ulong(0)
ntdll.NtQueryInformationProcess.argtypes=[wt.HANDLE,ctypes.c_ulong,ctypes.c_void_p,ctypes.c_ulong,ctypes.POINTER(ctypes.c_ulong)]
ntdll.NtQueryInformationProcess(ctypes.c_void_p(h),0,ctypes.byref(pbi),ctypes.sizeof(pbi),ctypes.byref(ret))
peb=pbi.PebBaseAddress; base=struct.unpack('<Q',rd(peb+0x10,8))[0]
print('base',hex(base),flush=True)
if not base: sys.exit(1)
dos=rd(base,0x40); pe=struct.unpack_from('<I',dos,0x3c)[0]; nt=rd(base+pe,0x108)
nsec=struct.unpack_from('<H',nt,6)[0]; optsize=struct.unpack_from('<H',nt,20)[0]; sec=base+pe+24+optsize
text=None; secs=[]
for i in range(nsec):
    s=rd(sec+i*40,40); name=s[:8].split(b'\0')[0].decode(errors='ignore'); vs,va,rawsz,rawptr=struct.unpack_from('<IIII',s,8)
    if name=='.text': text=(base+va,vs)
    secs.append((name,va,vs))
print('text',hex(text[0]),hex(text[1]),flush=True)
code=rd(text[0],text[1])
def pat(s):
    ps=s.strip().split(); return [None if x=='?' or x=='-1' else int(x,16) for x in ps]
P={
'append':'48 89 5c 24 10 48 89 6c 24 18 48 89 74 24 20 57 41 54 41 55 41 56 41 57 48 83 ec 30 48 8b d9 45',
'decode':'48 89 6c 24 10 48 89 74 24 18 57 48 83 ec 20 49 8b e8 48 8b f2 48 8b f9 48 85 c9 75 19 41 b8 d7',
'npc':'48 89 5c 24 10 48 89 6c 24 18 48 89 74 24 20 57 41 56 41 57 48 83 ec 40 48 8b 05 -1 -1 -1 -1 48 33 c4 48 89 44 24 38 48 8b f9 b9 7d c2 00 00 e8 -1 -1 -1 -1'}
def find(p):
    L=len(p); hits=[]
    # fast first 4 bytes search
    first=p[0]
    for i in range(len(code)-L):
        if code[i]!=first: continue
        ok=True
        for j,v in enumerate(p):
            if v is not None and code[i+j]!=v: ok=False; break
        if ok: hits.append(i)
    return hits
for name,s in P.items():
    hs=find(pat(s)); print(name,'hits',len(hs),[hex(text[0]+x) for x in hs[:5]],'rva',[hex(x) for x in hs[:5]],flush=True)
