import os, struct, zlib, subprocess, shutil

# 路径均相对于仓库根目录，避免硬编码本机盘符
REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
WORK = os.path.join(REPO, 'installer')
SRC = os.environ.get('LANCHAT_PAYLOAD_DIR', os.path.join(REPO, 'payload'))
OUT = os.environ.get('LANCHAT_SETUP_OUT', os.path.join(REPO, 'LANChat-Setup.exe'))
BASE = os.path.join(WORK, 'installer_base.exe')
RES = os.path.join(WORK, 'app_res.o')

# MinGW 工具链可通过 MINGW_BIN 环境变量覆盖；默认从 PATH 查找
MINGW_BIN = os.environ.get('MINGW_BIN', '')
ZLIB_INC = os.environ.get('ZLIB_INC', os.path.join(MINGW_BIN, 'i686-w64-mingw32', 'include'))
ZLIB_LIB = os.environ.get('ZLIB_LIB', os.path.join(MINGW_BIN, 'i686-w64-mingw32', 'lib'))
gpp = os.path.join(MINGW_BIN, 'g++.exe') if MINGW_BIN else 'g++'
windres = os.path.join(MINGW_BIN, 'windres.exe') if MINGW_BIN else 'windres'

# 1. 编译资源（asInvoker manifest）
subprocess.check_call([windres, '-i', os.path.join(WORK, 'app.rc'),
                       '-o', RES], cwd=WORK)

# 2. 编译纯 Win32 安装器（静态链接 CRT 与 zlib，无 Qt 依赖）
cmd = [gpp, '-municode', '-mwindows', '-O2', '-Os', '-s',
       '-static', '-static-libgcc', '-static-libstdc++',
       '-I' + ZLIB_INC,
       os.path.join(WORK, 'installer.cpp'), RES,
       '-L' + ZLIB_LIB,
       '-lz', '-lcomctl32', '-lshell32', '-lole32', '-luuid',
       '-lshlwapi', '-luser32', '-lkernel32', '-ladvapi32',
       '-o', BASE]
subprocess.check_call(cmd, cwd=WORK)

# 3. 生成 payload：逐文件 zlib 压缩，条目 = [nameLen][name][compLen][origLen][deflate]
entries = []
for root, dirs, files in os.walk(SRC):
    for name in files:
        path = os.path.join(root, name)
        rel = os.path.relpath(path, SRC).replace('\\', '/')
        with open(path, 'rb') as f:
            raw = f.read()
        comp = zlib.compress(raw, 9)
        entries.append((rel, comp, len(raw)))
entries.sort(key=lambda e: e[0])

blob = struct.pack('<I', len(entries))
for rel, comp, orig_len in entries:
    name = rel.encode('utf-8')
    blob += struct.pack('<I', len(name)) + name
    blob += struct.pack('<II', len(comp), orig_len) + comp

footer = struct.pack('<8sQII', b'LANCHPAY', len(blob), zlib.crc32(blob) & 0xffffffff, 1)
assert len(footer) == 24, len(footer)

with open(BASE, 'rb') as f:
    base_exe = f.read()

with open(OUT, 'wb') as f:
    f.write(base_exe)
    f.write(blob)
    f.write(footer)

print('base exe   : %d bytes' % len(base_exe))
print('payload    : %d bytes (%d files, raw %.1f MB)' % (
    len(blob), len(entries), sum(e[2] for e in entries) / 1048576.0))
print('final exe  : %s (%d bytes)' % (OUT, os.path.getsize(OUT)))
