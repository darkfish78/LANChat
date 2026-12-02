// LANChat 单文件安装器：纯 Win32 + 静态 zlib，不依赖 Qt DLL
// 布局：[安装器代码][payload blob][footer(24B)]
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <commctrl.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <objbase.h>
#include <stdio.h>
#include <string>
#include <vector>
#include <zlib.h>

#pragma GCC diagnostic ignored "-Wunused-result"

static const char kMagic[8] = {'L', 'A', 'N', 'C', 'H', 'P', 'A', 'Y'};
struct Footer {
    char magic[8];
    unsigned long long payloadSize;
    unsigned int payloadCrc;
    unsigned int version;
};
#define FOOTER_SIZE 24

struct Entry {
    std::wstring path;   // 相对路径，'/' 分隔
    std::vector<unsigned char> data;
};

static const wchar_t *kUninstKey =
    L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\LANChat";

// ---------- 通用工具 ----------
static std::wstring utf8ToWide(const std::string &s)
{
    if (s.empty()) return std::wstring();
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), NULL, 0);
    std::wstring out((size_t)n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), &out[0], n);
    return out;
}

static std::wstring envPath(const wchar_t *name)
{
    DWORD n = GetEnvironmentVariableW(name, NULL, 0);
    if (!n) return std::wstring();
    std::wstring s((size_t)n, L'\0');
    GetEnvironmentVariableW(name, &s[0], n);
    s.resize(n ? n - 1 : 0);
    return s;
}

static std::wstring modulePath()
{
    wchar_t buf[MAX_PATH * 2];
    DWORD n = GetModuleFileNameW(NULL, buf, MAX_PATH * 2);
    return std::wstring(buf, n);
}

static bool readWholeFile(const std::wstring &path, std::vector<unsigned char> &out)
{
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, NULL,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER li;
    if (!GetFileSizeEx(h, &li) || li.QuadPart < 0 || li.QuadPart > (1LL << 32)) {
        CloseHandle(h);
        return false;
    }
    out.resize((size_t)li.QuadPart);
    DWORD got = 0;
    bool ok = out.empty() || ReadFile(h, &out[0], (DWORD)out.size(), &got, NULL);
    if (ok && got == out.size()) ok = true; else ok = false;
    CloseHandle(h);
    return ok;
}

static bool writeWholeFile(const std::wstring &path, const void *data, size_t len)
{
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, NULL,
                           CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    bool ok = (!len || WriteFile(h, data, (DWORD)len, &written, NULL));
    if (ok && written == len) ok = true; else ok = false;
    CloseHandle(h);
    return ok;
}

static std::wstring dirName(const std::wstring &p)
{
    size_t pos = p.find_last_of(L"\\/");
    return pos == std::wstring::npos ? std::wstring() : p.substr(0, pos);
}

static bool ensureDir(const std::wstring &dir)
{
    int rc = SHCreateDirectoryExW(NULL, dir.c_str(), NULL);
    return rc == ERROR_SUCCESS || rc == ERROR_ALREADY_EXISTS;
}

// ---------- payload 解析与解压 ----------
static bool loadPayload(const std::vector<unsigned char> &file,
                        std::vector<unsigned char> &blob,
                        size_t &codeSize, std::wstring *error)
{
    if (file.size() < FOOTER_SIZE) {
        if (error) *error = L"安装包损坏：缺少尾部信息";
        return false;
    }
    Footer f;
    memcpy(&f, &file[file.size() - FOOTER_SIZE], FOOTER_SIZE);
    if (memcmp(f.magic, kMagic, 8) != 0 || f.version != 1) {
        if (error) *error = L"安装包损坏：标识不匹配";
        return false;
    }
    if (f.payloadSize > file.size() - FOOTER_SIZE) {
        if (error) *error = L"安装包损坏：数据长度异常";
        return false;
    }
    codeSize = file.size() - FOOTER_SIZE - (size_t)f.payloadSize;
    const unsigned char *p = &file[codeSize];
    blob.assign(p, p + (size_t)f.payloadSize);
    if (crc32(0, &blob[0], (uInt)blob.size()) != f.payloadCrc) {
        if (error) *error = L"安装包损坏：校验失败";
        return false;
    }
    return true;
}

static unsigned int rd32(const std::vector<unsigned char> &b, size_t &pos)
{
    unsigned int v = 0;
    if (pos + 4 <= b.size()) memcpy(&v, &b[pos], 4);
    pos += 4;
    return v;
}

static bool parseEntries(const std::vector<unsigned char> &blob,
                         std::vector<Entry> &entries, std::wstring *error)
{
    size_t pos = 0;
    unsigned int count = rd32(blob, pos);
    if (count > 10000) {
        if (error) *error = L"安装包损坏：文件数异常";
        return false;
    }
    for (unsigned int i = 0; i < count; ++i) {
        unsigned int nameLen = rd32(blob, pos);
        if (!nameLen || nameLen > 4096 || pos + nameLen > blob.size()) {
            if (error) *error = L"安装包损坏：文件名异常";
            return false;
        }
        std::string name((const char *)&blob[pos], nameLen);
        pos += nameLen;
        unsigned int compLen = rd32(blob, pos);
        unsigned int origLen = rd32(blob, pos);
        if (compLen > blob.size() - pos || origLen > (256u << 20)) {
            if (error) *error = L"安装包损坏：文件长度异常";
            return false;
        }
        Entry e;
        e.path = utf8ToWide(name);
        e.data.resize(origLen);
        uLongf destLen = origLen;
        int rc = uncompress(&e.data[0], &destLen, &blob[pos], compLen);
        if (rc != Z_OK || destLen != origLen) {
            if (error) *error = L"安装包损坏：解压失败";
            return false;
        }
        pos += compLen;
        entries.push_back(e);
    }
    return true;
}

static bool extractEntries(const std::wstring &dir, const std::vector<Entry> &entries,
                           HWND progress, std::wstring *error)
{
    for (size_t i = 0; i < entries.size(); ++i) {
        std::wstring rel = entries[i].path;
        for (size_t k = 0; k < rel.size(); ++k) {
            if (rel[k] == L'/') rel[k] = L'\\';
        }
        std::wstring target = dir + L"\\" + rel;
        if (!ensureDir(dirName(target))) {
            if (error) *error = L"无法创建目录：" + dirName(target);
            return false;
        }
        if (!writeWholeFile(target, &entries[i].data[0], entries[i].data.size())) {
            if (error) *error = L"无法写入文件：" + rel;
            return false;
        }
        if (progress) {
            SendMessageW(progress, PBM_SETPOS,
                         (WPARAM)(i * 100 / entries.size()), 0);
        }
    }
    if (progress) SendMessageW(progress, PBM_SETPOS, 100, 0);
    return true;
}

// ---------- 卸载器 / 快捷方式 / 注册表 ----------
static bool makeUninstaller(const std::vector<unsigned char> &self, size_t codeSize,
                            const std::wstring &dir, std::wstring *error)
{
    std::wstring path = dir + L"\\Uninstall.exe";
    if (codeSize < 1024 || codeSize > self.size()) {
        if (error) *error = L"无法生成卸载器";
        return false;
    }
    return writeWholeFile(path, &self[0], codeSize);
}

static bool createShortcut(const std::wstring &link, const std::wstring &target,
                           const std::wstring &workDir, const std::wstring &desc)
{
    CoInitialize(NULL);
    IShellLinkW *linkObj = NULL;
    HRESULT hr = CoCreateInstance(CLSID_ShellLink, NULL, CLSCTX_INPROC_SERVER,
                                  IID_IShellLinkW, (void **)&linkObj);
    if (FAILED(hr)) { CoUninitialize(); return false; }
    linkObj->SetPath(target.c_str());
    linkObj->SetWorkingDirectory(workDir.c_str());
    linkObj->SetDescription(desc.c_str());
    IPersistFile *persist = NULL;
    hr = linkObj->QueryInterface(IID_IPersistFile, (void **)&persist);
    if (SUCCEEDED(hr)) {
        persist->Save(link.c_str(), TRUE);
        persist->Release();
    }
    linkObj->Release();
    CoUninitialize();
    return SUCCEEDED(hr);
}

static bool createShortcuts(const std::wstring &dir)
{
    std::wstring exe = dir + L"\\LANChat.exe";
    std::wstring desktop = envPath(L"USERPROFILE") + L"\\Desktop\\LANChat.lnk";
    std::wstring startMenu = envPath(L"APPDATA")
        + L"\\Microsoft\\Windows\\Start Menu\\Programs\\LANChat";
    ensureDir(startMenu);
    bool a = createShortcut(desktop, exe, dir, L"LANChat 局域网聊天");
    bool b = createShortcut(startMenu + L"\\LANChat.lnk", exe, dir, L"LANChat 局域网聊天");
    return a && b;
}

static bool writeUninstallRegistry(const std::wstring &dir)
{
    HKEY key = NULL;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kUninstKey, 0, NULL, 0,
                        KEY_SET_VALUE, NULL, &key, NULL) != ERROR_SUCCESS) {
        return false;
    }
    std::wstring uninst = L"\"" + dir + L"\\Uninstall.exe\" /U";
    std::wstring icon = dir + L"\\LANChat.exe,0";
    RegSetValueExW(key, L"DisplayName", 0, REG_SZ,
                   (const BYTE *)L"LANChat 局域网聊天",
                   (DWORD)((wcslen(L"LANChat 局域网聊天") + 1) * sizeof(wchar_t)));
    RegSetValueExW(key, L"DisplayIcon", 0, REG_SZ, (const BYTE *)icon.c_str(),
                   (DWORD)((icon.size() + 1) * sizeof(wchar_t)));
    RegSetValueExW(key, L"UninstallString", 0, REG_SZ, (const BYTE *)uninst.c_str(),
                   (DWORD)((uninst.size() + 1) * sizeof(wchar_t)));
    RegSetValueExW(key, L"QuietUninstallString", 0, REG_SZ, (const BYTE *)uninst.c_str(),
                   (DWORD)((uninst.size() + 1) * sizeof(wchar_t)));
    RegSetValueExW(key, L"Publisher", 0, REG_SZ, (const BYTE *)L"LANChat",
                   (DWORD)((wcslen(L"LANChat") + 1) * sizeof(wchar_t)));
    RegSetValueExW(key, L"DisplayVersion", 0, REG_SZ, (const BYTE *)L"1.0",
                   (DWORD)((wcslen(L"1.0") + 1) * sizeof(wchar_t)));
    RegCloseKey(key);
    return true;
}

static std::wstring readRegistryDir()
{
    HKEY key = NULL;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kUninstKey, 0, KEY_QUERY_VALUE, &key)
        != ERROR_SUCCESS) {
        return std::wstring();
    }
    wchar_t buf[2048];
    DWORD len = sizeof(buf);
    DWORD type = 0;
    std::wstring result;
    if (RegQueryValueExW(key, L"UninstallString", NULL, &type,
                         (BYTE *)buf, &len) == ERROR_SUCCESS && type == REG_SZ) {
        std::wstring s(buf, len / sizeof(wchar_t));
        size_t q1 = s.find(L'"');
        if (q1 != std::wstring::npos) {
            size_t q2 = s.find(L'"', q1 + 1);
            if (q2 != std::wstring::npos) result = s.substr(q1 + 1, q2 - q1 - 1);
        }
        if (!result.empty()) result = dirName(result);
    }
    RegCloseKey(key);
    return result;
}

// 递归删除目录内容，保留目录本身；skipSelf=true 时跳过当前运行的 exe
static bool removeTree(const std::wstring &dir, bool skipSelf, const std::wstring &selfPath)
{
    std::wstring pattern = dir + L"\\*";
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(pattern.c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return true;
    bool ok = true;
    do {
        if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
        std::wstring full = dir + L"\\" + fd.cFileName;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            if (!removeTree(full, skipSelf, selfPath)) ok = false;
            RemoveDirectoryW(full.c_str());
        } else {
            if (skipSelf && _wcsicmp(full.c_str(), selfPath.c_str()) == 0) continue;
            if (!DeleteFileW(full.c_str())) ok = false;
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return ok;
}

static void writeAnsi(const std::wstring &path, const std::wstring &text)
{
    int n = WideCharToMultiByte(CP_ACP, 0, text.c_str(), (int)text.size(), NULL, 0, NULL, NULL);
    std::string ansi((size_t)n, '\0');
    WideCharToMultiByte(CP_ACP, 0, text.c_str(), (int)text.size(), &ansi[0], n, NULL, NULL);
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return;
    DWORD written = 0;
    WriteFile(h, ansi.data(), (DWORD)ansi.size(), &written, NULL);
    CloseHandle(h);
}

static void selfDeleteAndExit(const std::wstring &dir, const std::wstring &selfPath)
{
    wchar_t tmp[MAX_PATH];
    GetTempPathW(MAX_PATH, tmp);
    std::wstring bat = std::wstring(tmp) + L"lanchat_cleanup.bat";
    std::wstring script = L"@echo off\r\n:retry\r\ndel /f /q \"" + selfPath
        + L"\" >nul 2>&1\r\nif exist \"" + selfPath + L"\" goto retry\r\n"
        + L"rmdir /s /q \"" + dir + L"\" >nul 2>&1\r\n"
        + L"del /f /q \"%~f0\" >nul 2>&1\r\n";
    writeAnsi(bat, script);
    ShellExecuteW(NULL, L"open", bat.c_str(), NULL, NULL, SW_HIDE);
    ExitProcess(0);
}

static bool doUninstall(const std::wstring &dirArg, bool relaunched)
{
    std::wstring dir = dirArg.empty() ? readRegistryDir() : dirArg;
    if (dir.empty()) return false;
    std::wstring self = modulePath();

    // 若卸载器自身位于待删除目录内，复制到临时目录后重启，避免文件占用
    if (!relaunched && _wcsnicmp(self.c_str(), dir.c_str(), dir.size()) == 0) {
        wchar_t tmp[MAX_PATH];
        GetTempPathW(MAX_PATH, tmp);
        std::wstring copy = std::wstring(tmp) + L"LANChatUninst.exe";
        if (!CopyFileW(self.c_str(), copy.c_str(), FALSE)) return false;
        std::wstring cmd = L"\"" + copy + L"\" /U /R /D=\"" + dir + L"\"";
        STARTUPINFOW si;
        PROCESS_INFORMATION pi;
        memset(&si, 0, sizeof(si));
        si.cb = sizeof(si);
        std::vector<wchar_t> mutableCmd(cmd.begin(), cmd.end());
        mutableCmd.push_back(L'\0');
        if (!CreateProcessW(copy.c_str(), &mutableCmd[0], NULL, NULL, FALSE,
                            0, NULL, NULL, &si, &pi)) {
            return false;
        }
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        ExitProcess(0);
    }

    removeTree(dir, true, self);
    std::wstring desktop = envPath(L"USERPROFILE") + L"\\Desktop\\LANChat.lnk";
    std::wstring startMenu = envPath(L"APPDATA")
        + L"\\Microsoft\\Windows\\Start Menu\\Programs\\LANChat\\LANChat.lnk";
    DeleteFileW(desktop.c_str());
    DeleteFileW(startMenu.c_str());
    SHDeleteKeyW(HKEY_CURRENT_USER, kUninstKey);
    selfDeleteAndExit(dir, self);
    return true;
}

// ---------- 安装流程 ----------
static bool doInstall(const std::vector<unsigned char> &self, const std::wstring &dir,
                      HWND progress, std::wstring *error)
{
    std::vector<unsigned char> blob;
    size_t codeSize = 0;
    if (!loadPayload(self, blob, codeSize, error)) return false;
    std::vector<Entry> entries;
    if (!parseEntries(blob, entries, error)) return false;
    if (!ensureDir(dir)) {
        if (error) *error = L"无法创建安装目录：" + dir;
        return false;
    }
    if (!extractEntries(dir, entries, progress, error)) return false;
    if (!makeUninstaller(self, codeSize, dir, error)) return false;
    createShortcuts(dir);
    writeUninstallRegistry(dir);
    return true;
}

// ---------- 图形界面 ----------
#define IDC_DIR    1001
#define IDC_BROWSE 1002
#define IDC_INSTALL 1003
#define IDC_CANCEL 1004
#define IDC_PROGRESS 1005
#define IDC_STATUS 1006

static std::wstring g_installDir;

static void setStatus(HWND hwnd, const std::wstring &text)
{
    SetDlgItemTextW(hwnd, IDC_STATUS, text.c_str());
}

static BOOL CALLBACK enumChildFont(HWND child, LPARAM lParam)
{
    SendMessageW(child, WM_SETFONT, (WPARAM)lParam, TRUE);
    return TRUE;
}

static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    static std::vector<unsigned char> s_self;
    switch (msg) {
    case WM_CREATE: {
        g_installDir = envPath(L"LOCALAPPDATA") + L"\\LANChat";
        if (g_installDir.empty()) g_installDir = L"C:\\LANChat";
        HFONT font = (HFONT)GetStockObject(DEFAULT_GUI_FONT);
        CreateWindowExW(0, L"Static", L"LANChat 局域网聊天 · 安装程序",
                        WS_CHILD | WS_VISIBLE | SS_LEFT, 20, 18, 440, 26,
                        hwnd, NULL, NULL, NULL);
        CreateWindowExW(0, L"Static", L"选择安装目录，然后点击「安装」。",
                        WS_CHILD | WS_VISIBLE | SS_LEFT, 20, 50, 440, 22,
                        hwnd, NULL, NULL, NULL);
        CreateWindowExW(WS_EX_CLIENTEDGE, L"Edit", g_installDir.c_str(),
                        WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL, 82, 88, 300, 24,
                        hwnd, (HMENU)IDC_DIR, NULL, NULL);
        CreateWindowExW(0, L"Button", L"浏览…", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                        392, 88, 68, 24, hwnd, (HMENU)IDC_BROWSE, NULL, NULL);
        CreateWindowExW(0, L"Static", L"目录：", WS_CHILD | WS_VISIBLE | SS_LEFT,
                        20, 92, 58, 20, hwnd, NULL, NULL, NULL);
        CreateWindowExW(0, L"Static", L"", WS_CHILD | WS_VISIBLE | SS_LEFT,
                        20, 128, 440, 20, hwnd, (HMENU)IDC_STATUS, NULL, NULL);
        InitCommonControls();
        CreateWindowExW(0, PROGRESS_CLASS, L"", WS_CHILD | WS_VISIBLE | PBS_SMOOTH,
                        20, 156, 440, 20, hwnd, (HMENU)IDC_PROGRESS, NULL, NULL);
        CreateWindowExW(0, L"Button", L"取消", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                        208, 204, 120, 30, hwnd, (HMENU)IDC_CANCEL, NULL, NULL);
        CreateWindowExW(0, L"Button", L"安装", WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
                        340, 204, 120, 30, hwnd, (HMENU)IDC_INSTALL, NULL, NULL);
        EnumChildWindows(hwnd, enumChildFont, (LPARAM)font);
        SetDlgItemTextW(hwnd, IDC_STATUS, L"准备就绪。");
        EnableWindow(GetDlgItem(hwnd, IDC_DIR), TRUE);
        return 0;
    }
    case WM_COMMAND:
        switch (LOWORD(wParam)) {
        case IDC_BROWSE: {
            wchar_t selected[MAX_PATH] = {0};
            BROWSEINFOW bi;
            memset(&bi, 0, sizeof(bi));
            bi.hwndOwner = hwnd;
            bi.lpszTitle = L"选择安装目录";
            bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
            LPITEMIDLIST pidl = SHBrowseForFolderW(&bi);
            if (pidl && SHGetPathFromIDListW(pidl, selected)) {
                SetDlgItemTextW(hwnd, IDC_DIR, selected);
            }
            if (pidl) CoTaskMemFree(pidl);
            return 0;
        }
        case IDC_CANCEL:
            PostQuitMessage(0);
            return 0;
        case IDC_INSTALL: {
            wchar_t buf[MAX_PATH * 2];
            GetDlgItemTextW(hwnd, IDC_DIR, buf, MAX_PATH * 2);
            std::wstring dir(buf);
            if (dir.empty()) {
                MessageBoxW(hwnd, L"请先选择安装目录。", L"LANChat 安装",
                            MB_ICONWARNING);
                return 0;
            }
            EnableWindow(GetDlgItem(hwnd, IDC_INSTALL), FALSE);
            EnableWindow(GetDlgItem(hwnd, IDC_BROWSE), FALSE);
            EnableWindow(GetDlgItem(hwnd, IDC_DIR), FALSE);
            setStatus(hwnd, L"正在释放程序文件…");
            std::wstring error;
            if (s_self.empty() && !readWholeFile(modulePath(), s_self)) {
                error = L"无法读取安装包";
            }
            bool ok = error.empty() ? doInstall(s_self, dir,
                         GetDlgItem(hwnd, IDC_PROGRESS), &error) : false;
            if (ok) {
                setStatus(hwnd, L"安装完成。");
                MessageBoxW(hwnd,
                            (L"LANChat 已安装到：\n" + dir
                             + L"\n\n可从桌面或开始菜单启动，也可在「程序和功能」中卸载。").c_str(),
                            L"安装完成", MB_ICONINFORMATION);
                PostQuitMessage(0);
            } else {
                setStatus(hwnd, L"安装失败：" + error);
                MessageBoxW(hwnd, (L"安装失败：\n" + error).c_str(),
                            L"LANChat 安装", MB_ICONERROR);
                EnableWindow(GetDlgItem(hwnd, IDC_INSTALL), TRUE);
                EnableWindow(GetDlgItem(hwnd, IDC_BROWSE), TRUE);
                EnableWindow(GetDlgItem(hwnd, IDC_DIR), TRUE);
                SendMessageW(GetDlgItem(hwnd, IDC_PROGRESS), PBM_SETPOS, 0, 0);
            }
            return 0;
        }
        }
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

// ---------- 入口 ----------
static std::wstring argAfter(const std::wstring &cmd, const wchar_t *key)
{
    size_t pos = cmd.find(key);
    if (pos == std::wstring::npos) return std::wstring();
    std::wstring rest = cmd.substr(pos + wcslen(key));
    size_t start = 0;
    while (start < rest.size() && rest[start] == L' ') ++start;
    if (start < rest.size() && rest[start] == L'"') {
        ++start;
        size_t end = rest.find(L'"', start);
        if (end != std::wstring::npos) return rest.substr(start, end - start);
    }
    size_t end = rest.size();
    while (end > start && rest[end - 1] == L' ') --end;
    return rest.substr(start, end - start);
}

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, PWSTR, int)
{
    std::wstring cmd = GetCommandLineW();
    bool silent = cmd.find(L" /S") != std::wstring::npos
               || cmd.find(L"\t/S") != std::wstring::npos;
    bool uninstall = cmd.find(L" /U") != std::wstring::npos
                  || cmd.find(L"\t/U") != std::wstring::npos;
    bool relaunched = cmd.find(L" /R") != std::wstring::npos;
    std::wstring dir = argAfter(cmd, L"/D=");

    if (uninstall) {
        if (!doUninstall(dir, relaunched)) {
            MessageBoxW(NULL, L"未找到 LANChat 安装信息，或卸载失败。",
                        L"LANChat 卸载", MB_ICONWARNING);
        }
        return 1;
    }

    if (silent) {
        if (dir.empty()) dir = envPath(L"LOCALAPPDATA") + L"\\LANChat";
        std::wstring error;
        std::vector<unsigned char> self;
        if (!readWholeFile(modulePath(), self)) {
            error = L"无法读取安装包";
        } else if (!doInstall(self, dir, NULL, &error)) {
            // error 已填
        }
        if (!error.empty()) {
            FILE *log = _wfopen((envPath(L"TEMP") + L"\\LANChatSetup.log").c_str(), L"w");
            if (log) {
               fwprintf(log, L"install failed: %ls\n", error.c_str());
                fclose(log);
            }
            return 2;
        }
        return 0;
    }

    WNDCLASSEXW wc;
    memset(&wc, 0, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInstance;
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    wc.lpszClassName = L"LANChatSetupWindow";
    if (!RegisterClassExW(&wc)) return 3;

    int w = 490, h = 280;
    int x = (GetSystemMetrics(SM_CXSCREEN) - w) / 2;
    int y = (GetSystemMetrics(SM_CYSCREEN) - h) / 2;
    HWND hwnd = CreateWindowExW(WS_EX_DLGMODALFRAME, L"LANChatSetupWindow",
                                L"LANChat 一键安装", WS_OVERLAPPED | WS_CAPTION |
                                WS_SYSMENU | WS_MINIMIZEBOX, x, y, w, h,
                                NULL, NULL, hInstance, NULL);
    if (!hwnd) return 4;
    ShowWindow(hwnd, SW_SHOW);
    UpdateWindow(hwnd);
    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return 0;
}
