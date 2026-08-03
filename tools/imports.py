import struct, sys, os, glob

def imports(path):
    d = open(path, 'rb').read()
    pe = struct.unpack_from('<I', d, 0x3c)[0]
    assert d[pe:pe+4] == b'PE\0\0', 'not PE'
    nsec = struct.unpack_from('<H', d, pe+6)[0]
    optsz = struct.unpack_from('<H', d, pe+20)[0]
    opt = pe + 24
    magic = struct.unpack_from('<H', d, opt)[0]
    plus = magic == 0x20b
    ddoff = opt + (112 if plus else 96)
    imp_rva, imp_sz = struct.unpack_from('<II', d, ddoff + 8)
    secs = []
    so = opt + optsz
    for i in range(nsec):
        b = so + 40*i
        va = struct.unpack_from('<I', d, b+12)[0]
        vs = struct.unpack_from('<I', d, b+8)[0]
        rs = struct.unpack_from('<I', d, b+16)[0]
        pr = struct.unpack_from('<I', d, b+20)[0]
        secs.append((va, max(vs, rs), pr))
    def r2o(rva):
        for va, vs, pr in secs:
            if va <= rva < va + vs:
                return pr + (rva - va)
        return None
    out = []
    o = r2o(imp_rva)
    if o is None:
        return out
    while True:
        ent = d[o:o+20]
        if len(ent) < 20 or ent == b'\0'*20:
            break
        name_rva = struct.unpack_from('<I', ent, 12)[0]
        if name_rva == 0:
            break
        no = r2o(name_rva)
        end = d.index(b'\0', no)
        out.append(d[no:end].decode('ascii', 'replace'))
        o += 20
    return out

SYS = {'kernel32','user32','gdi32','advapi32','shell32','ole32','oleaut32','msvcrt','ws2_32',
       'comdlg32','winspool','shlwapi','opengl32','glu32','crypt32','version','dbghelp',
       'bcrypt','ntdll','rpcrt4','imm32','setupapi','psapi','userenv','wtsapi32','uxtheme',
       'dwmapi','iphlpapi','secur32','winmm','comctl32','d3d11','dxgi','opencl'}

for p in sys.argv[1:]:
    for f in glob.glob(p, recursive=True):
        try:
            imps = imports(f)
        except Exception as e:
            print(f'{f}: ERROR {e}'); continue
        ext = [i for i in imps if os.path.splitext(i)[0].lower().split('-')[0] not in SYS
               and not i.lower().startswith(('api-ms-','vcruntime','ucrtbase','msvcp','concrt','ext-ms-'))]
        print(f'--- {os.path.basename(os.path.dirname(os.path.dirname(os.path.dirname(f))))}/{os.path.basename(f)}')
        print('   external:', ext if ext else '(none - self contained)')
