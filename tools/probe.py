"""OFXバンドルを実際にLoadLibraryして OfxGetNumberOfPlugins / OfxGetPlugin を叩く簡易プローブ。
YMM4のスキャナと同等の「読み込めるか」検証をホスト無しで行う。"""
import ctypes, glob, os, sys
from ctypes import wintypes

k32 = ctypes.WinDLL('kernel32', use_last_error=True)
k32.LoadLibraryExW.restype = wintypes.HMODULE
k32.LoadLibraryExW.argtypes = [wintypes.LPCWSTR, wintypes.HANDLE, wintypes.DWORD]
k32.GetProcAddress.restype = ctypes.c_void_p
k32.GetProcAddress.argtypes = [wintypes.HMODULE, ctypes.c_char_p]
LOAD_WITH_ALTERED_SEARCH_PATH = 0x00000008


class OfxPlugin(ctypes.Structure):
    _fields_ = [
        ('pluginApi', ctypes.c_char_p),
        ('apiVersion', ctypes.c_int),
        ('pluginIdentifier', ctypes.c_char_p),
        ('pluginVersionMajor', ctypes.c_uint),
        ('pluginVersionMinor', ctypes.c_uint),
        ('setHost', ctypes.c_void_p),
        ('mainEntry', ctypes.c_void_p),
    ]


root = sys.argv[1] if len(sys.argv) > 1 else r'C:\Program Files\Common Files\OFX\Plugins'
total = 0
for ofx in sorted(glob.glob(os.path.join(root, '*.ofx.bundle', 'Contents', 'Win64', '*.ofx'))):
    name = os.path.relpath(ofx, root).split(os.sep)[0]
    h = k32.LoadLibraryExW(ofx, None, LOAD_WITH_ALTERED_SEARCH_PATH)
    if not h:
        print(f'{name:38s} LOAD FAILED  win32Error={ctypes.get_last_error()}')
        continue
    p = k32.GetProcAddress(h, b'OfxGetNumberOfPlugins')
    g = k32.GetProcAddress(h, b'OfxGetPlugin')
    if not p or not g:
        print(f'{name:38s} エクスポート欠落 (OfxGetNumberOfPlugins/OfxGetPlugin)')
        continue
    n = ctypes.CFUNCTYPE(ctypes.c_int)(p)()
    getp = ctypes.CFUNCTYPE(ctypes.POINTER(OfxPlugin), ctypes.c_int)(g)
    ids = []
    for i in range(n):
        pl = getp(i)
        if pl:
            c = pl.contents
            ids.append((c.pluginIdentifier.decode('utf8', 'replace'),
                        c.pluginApi.decode('utf8', 'replace'), c.apiVersion))
    total += n
    apis = sorted({(a, v) for _, a, v in ids})
    print(f'{name:38s} OK  plugins={n:4d}  api={apis}')
    for pid, _, _ in ids[:6]:
        print(f'{"":40s}- {pid}')
    if n > 6:
        print(f'{"":40s}... 他 {n-6} 個')
print(f'\n合計 {total} プラグイン')
