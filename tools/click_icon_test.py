import ctypes, ctypes.wintypes as wt, time, sys, os, json
from PIL import ImageGrab
sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))
import _gw2_input as gi

u = gi.u
k = ctypes.WinDLL('kernel32')
u.OpenClipboard.argtypes = [ctypes.c_void_p]; u.CloseClipboard.argtypes = []
u.GetClipboardData.restype = ctypes.c_void_p; u.GetClipboardData.argtypes = [ctypes.c_uint]
k.GlobalLock.restype = ctypes.c_void_p; k.GlobalLock.argtypes = [ctypes.c_void_p]
k.GlobalUnlock.argtypes = [ctypes.c_void_p]

def getclip():
    for _ in range(30):
        if u.OpenClipboard(None): break
        time.sleep(0.02)
    else: return ''
    try:
        h = u.GetClipboardData(13)
        if not h: return ''
        p = k.GlobalLock(h)
        if not p: return ''
        try: return ctypes.wstring_at(p)
        finally: k.GlobalUnlock(h)
    finally:
        u.CloseClipboard()

gw = u.FindWindowW('ArenaNet_Gr_Window_Class', None)
u.ShowWindow(gw, 9)
u.keybd_event(0x12, 0, 0, 0); u.keybd_event(0x12, 0, 2, 0); time.sleep(0.1)
u.SetForegroundWindow(gw)
time.sleep(1.8)
print('fg', u.GetForegroundWindow() == gw, flush=True)
im = ImageGrab.grab()
w, h = im.size
px = im.load()
ys = []
for y in range(max(0, h - 420), h):
    hit = 0
    for x in range(1, 20):
        r, g, b = px[x, y][:3]
        if r > 200 and g > 150 and b < 140 and r - b > 80:
            hit += 1
    if hit >= 1:
        ys.append(y)
clusters = []
for y in ys:
    if not clusters or y > clusters[-1][-1] + 2:
        clusters.append([y])
    else:
        clusters[-1].append(y)
clusters = [c for c in clusters if len(c) >= 8]
print('icon y clusters', [(c[0], c[-1]) for c in clusters], flush=True)
if not clusters:
    open('_icon_clip.txt', 'w', encoding='utf-8').write('<no icon>')
    raise SystemExit(1)
# pick the bottom-most icon cluster that is fully above the input bar
target = clusters[-1]
y0, y1 = target[0], target[-1]
cx = 9
cy = (y0 + y1) // 2
print('click', cx, cy, flush=True)
gi.click(cx, cy)
time.sleep(1.8)
shot = ImageGrab.grab()
shot.save('_icon_click_auto.png')
clip_after = getclip()
open('_icon_clip.txt', 'w', encoding='utf-8').write(clip_after)
print('clip_len', len(clip_after), ascii(clip_after[:200]), flush=True)
