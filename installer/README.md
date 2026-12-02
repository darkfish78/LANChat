# 单文件安装器

纯 Win32 API 编写的自解压安装器，不依赖 Qt。静态链接 zlib 与 CRT，运行时只需 Windows 系统 DLL。

## 文件说明

| 文件 | 用途 |
| --- | --- |
| `installer.cpp` | 安装器主体：解压 payload、写注册表卸载项、创建快捷方式、卸载逻辑 |
| `app.rc` / `app.manifest` | 资源脚本与 `asInvoker` 执行级别清单（避免双击时自动提权） |
| `build.py` | 编译安装器骨架，并把 payload 压缩后追加到 exe 尾部生成单文件安装包 |
| `pack.py` | 仅重新打包 payload（复用已编译的 `installer_base.exe`），用于快速迭代 |

## 构建步骤

1. 准备 payload 目录，放入程序 exe 与全部运行库/插件。默认路径为仓库根目录下的 `payload/`；也可用环境变量 `LANCHAT_PAYLOAD_DIR` 指定其他目录。
2. 配置 MinGW 工具链（需含 zlib 头文件与库）：
   ```bash
   set MINGW_BIN=C:\path\to\mingw\bin
   python installer/build.py
   ```
   若工具链在 `PATH` 中且 zlib 可通过默认参数定位，可直接 `python installer/build.py`。
3. 生成物默认输出到仓库根目录 `LANChat-Setup.exe`，可用 `LANCHAT_SETUP_OUT` 覆盖。

仅修改 payload 内容、不改动安装器源码时，用 `python installer/pack.py` 可跳过编译直接重新打包。

## payload 格式

exe 尾部格式为 `[压缩 blob][24 字节 footer]`：

- blob：`[u32 条目数]` + 每条 `[u32 名长][utf8 名称][u32 压缩长][u32 原始长][zlib 数据]`
- footer：`magic('LANCHPAY') + u64 blob 长度 + u32 CRC32 + u32 版本`

安装器启动时校验 footer magic 与 CRC，解压到目标目录。同时会从自身剥离出无 payload 的 `Uninstall.exe` 供卸载使用。

## 用法

- 图形安装：双击 `LANChat-Setup.exe`
- 静默安装：`LANChat-Setup.exe /S /D=<目标目录>`
- 卸载：控制面板选择「LANChat 局域网聊天」，或运行安装目录中的 `Uninstall.exe /U`（保留用户聊天记录与接收文件）
