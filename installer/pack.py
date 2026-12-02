import os, struct, zlib

# 路径均相对于仓库根目录，避免硬编码本机盘符
REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
WORK = os.path.join(REPO, 'installer')
SRC = os.environ.get('LANCHAT_PAYLOAD_DIR', os.path.join(REPO, 'payload'))
OUT = os.environ.get('LANCHAT_SETUP_OUT', os.path.join(REPO, 'LANChat-Setup.exe'))
BASE = os.path.join(WORK, 'installer_base.exe')

# payload: [u32 count][u32 nameLen][utf8 name][u32 compLen][u32 origLen][zlib data]...
entries = []
for root, dirs, files in os.walk(SRC):
    for name in files:
        path = os.path.join(root, name)
        rel = os.path.relpath(path, SRC).replace('\\', '/')
        with open(path, 'rb') as f:
            raw = f.read()
        entries.append((rel, zlib.compress(raw, 9), len(raw)))
entries.sort(key=lambda e: e[0])

blob = struct.pack('<I', len(entries))
for rel, comp, orig_len in entries:
    name = rel.encode('utf-8')
    blob += struct.pack('<I', len(name)) + name
    blob += struct.pack('<II', len(comp), orig_len) + comp

footer = struct.pack('<8sQII', b'LANCHPAY', len(blob),
                     zlib.crc32(blob) & 0xffffffff, 1)
assert len(footer) == 24

with open(BASE, 'rb') as f:
    base_exe = f.read()
with open(OUT, 'wb') as f:
    f.write(base_exe)
    f.write(blob)
    f.write(footer)

print('base exe  : %d bytes' % len(base_exe))
print('files     : %d' % len(entries))
print('raw size  : %.2f MB' % (sum(e[2] for e in entries) / 1048576.0))
print('payload   : %.2f MB' % (len(blob) / 1048576.0))
print('final exe : %s (%d bytes)' % (OUT, os.path.getsize(OUT)))
