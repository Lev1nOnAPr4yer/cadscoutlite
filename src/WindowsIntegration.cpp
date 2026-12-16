#include "WindowsIntegration.h"

#include "Formats.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStandardPaths>
#include <iterator>
#include <set>
#include <string>
#include <vector>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <knownfolders.h>
#include <objbase.h>
#include <shlobj.h>
#include <shobjidl.h>

namespace WindowsIntegration {
namespace {

std::wstring exePath() {
    std::wstring buf(32768, L'\0');
    const DWORD n = GetModuleFileNameW(nullptr, buf.data(), DWORD(buf.size()));
    buf.resize(n);
    return buf;
}

std::wstring quoted(const std::wstring& s) { return L"\"" + s + L"\""; }

bool keyExists(const std::wstring& key) {
    HKEY h = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, key.c_str(), 0, KEY_READ, &h) != ERROR_SUCCESS) return false;
    RegCloseKey(h);
    return true;
}

// A string value under HKEY_CURRENT_USER; name nullptr = the key's default value. Missing: nothing.
bool readString(const std::wstring& key, const wchar_t* name, std::wstring& value) {
    DWORD bytes = 0;
    if (RegGetValueW(HKEY_CURRENT_USER, key.c_str(), name, RRF_RT_REG_SZ, nullptr, nullptr, &bytes) != ERROR_SUCCESS)
        return false;
    std::wstring buf(bytes / sizeof(wchar_t) + 1, L'\0');
    if (RegGetValueW(HKEY_CURRENT_USER, key.c_str(), name, RRF_RT_REG_SZ, nullptr, buf.data(), &bytes) != ERROR_SUCCESS)
        return false;
    buf.resize(wcslen(buf.c_str()));
    value = buf;
    return true;
}

// Writes the value only when it is missing or different. True when something was written.
bool writeString(const std::wstring& key, const wchar_t* name, const std::wstring& value) {
    std::wstring current;
    if (readString(key, name, current) && current == value) return false;
    HKEY h = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, key.c_str(), 0, nullptr, 0, KEY_SET_VALUE, nullptr, &h, nullptr) != ERROR_SUCCESS)
        return false;
    RegSetValueExW(h, name, 0, REG_SZ, reinterpret_cast<const BYTE*>(value.c_str()), DWORD((value.size() + 1) * sizeof(wchar_t)));
    RegCloseKey(h);
    return true;
}

bool removeKey(const std::wstring& key) {
    if (!keyExists(key)) return false;
    return RegDeleteTreeW(HKEY_CURRENT_USER, key.c_str()) == ERROR_SUCCESS;
}

bool removeValue(const std::wstring& key, const std::wstring& name) {
    return RegDeleteKeyValueW(HKEY_CURRENT_USER, key.c_str(), name.c_str()) == ERROR_SUCCESS;
}

// Names (and string data) of the values of a key.
std::vector<std::pair<std::wstring, std::wstring>> values(const std::wstring& key) {
    std::vector<std::pair<std::wstring, std::wstring>> out;
    HKEY h = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, key.c_str(), 0, KEY_READ, &h) != ERROR_SUCCESS) return out;
    for (DWORD i = 0;; ++i) {
        wchar_t name[512];
        DWORD nameLength = DWORD(std::size(name));
        BYTE data[2048] = {};
        DWORD dataBytes = sizeof(data) - sizeof(wchar_t);
        DWORD type = 0;
        const LONG r = RegEnumValueW(h, i, name, &nameLength, nullptr, &type, data, &dataBytes);
        if (r == ERROR_NO_MORE_ITEMS) break;
        if (r != ERROR_SUCCESS) continue;  // too long for the buffers: not one of ours
        out.emplace_back(std::wstring(name, nameLength),
                         type == REG_SZ || type == REG_EXPAND_SZ ? std::wstring(reinterpret_cast<const wchar_t*>(data)) : std::wstring());
    }
    RegCloseKey(h);
    return out;
}

std::wstring fileNameOf(const std::wstring& path) { return path.substr(path.find_last_of(L"\\/") + 1); }

// The program a shell command starts: "C:\x\app.exe" "%1" -> C:\x\app.exe
std::wstring programOf(const std::wstring& command) {
    size_t start = command.find_first_not_of(L' ');
    if (start == std::wstring::npos) return {};
    if (command[start] == L'"') {
        const size_t end = command.find(L'"', start + 1);
        return command.substr(start + 1, end == std::wstring::npos ? std::wstring::npos : end - start - 1);
    }
    const size_t end = command.find(L' ', start);
    return command.substr(start, end == std::wstring::npos ? std::wstring::npos : end - start);
}

std::wstring extKey(const QString& ext) { return L"Software\\Classes\\." + ext.toStdWString(); }
std::wstring fileExtsKey(const QString& ext) {
    return L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\FileExts\\." + ext.toStdWString();
}

// File-type ProgIds of the current user that open a file with a program named like ours (CADscout.exe), for example
// "stp_auto_file", which Windows makes when "Open with > Choose another app" picks the exe.
std::set<std::wstring> ourProgIds(const QString& ext, const std::wstring& exe) {
    std::set<std::wstring> candidates;
    std::wstring def;
    if (readString(extKey(ext), nullptr, def) && !def.empty()) candidates.insert(def);
    for (const auto& [name, data] : values(extKey(ext) + L"\\OpenWithProgids")) candidates.insert(name);
    for (const auto& [name, data] : values(fileExtsKey(ext) + L"\\OpenWithProgids")) candidates.insert(name);
    std::set<std::wstring> ours;
    for (const std::wstring& id : candidates) {
        if (id.empty() || _wcsnicmp(id.c_str(), L"Applications\\", 13) == 0 || _wcsnicmp(id.c_str(), L"AppX", 4) == 0) continue;
        std::wstring command;
        if (!readString(L"Software\\Classes\\" + id + L"\\shell\\open\\command", nullptr, command)) continue;
        if (_wcsicmp(fileNameOf(programOf(command)).c_str(), fileNameOf(exe).c_str()) == 0) ours.insert(id);
    }
    return ours;
}

void dropFromOpenWith(const QString& ext, const std::wstring& id) {
    removeValue(extKey(ext) + L"\\OpenWithProgids", id);
    removeValue(fileExtsKey(ext) + L"\\OpenWithProgids", id);
}

// An older copy of the exe (another folder, or 0.4 before the program registered itself): its file-type entries now start
// this exe, and they leave the "Open with" list, where the program's own entry already stands.
bool repointOldEntries(const std::wstring& exe) {
    bool changed = false;
    for (const QString& ext : modelExtensions()) {
        for (const std::wstring& id : ourProgIds(ext, exe)) {
            changed |= writeString(L"Software\\Classes\\" + id + L"\\shell\\open\\command", nullptr, quoted(exe) + L" \"%1\"");
            dropFromOpenWith(ext, id);
        }
    }
    return changed;
}

// "View with CADscout" for every model file type. SystemFileAssociations adds the entry whatever program opens the type.
bool updateExplorerMenu(bool on, const std::wstring& exe) {
    bool changed = false;
    for (const QString& ext : modelExtensions()) {
        const std::wstring key =
            L"Software\\Classes\\SystemFileAssociations\\." + ext.toStdWString() + L"\\shell\\CADscout";
        if (!on) {
            changed |= removeKey(key);
            continue;
        }
        changed |= writeString(key, nullptr, L"View with CADscout");
        changed |= writeString(key, L"Icon", quoted(exe) + L",0");
        changed |= writeString(key, L"MultiSelectModel", L"Single");  // one file at a time, one window
        changed |= writeString(key + L"\\command", nullptr, quoted(exe) + L" \"%1\"");
    }
    return changed;
}

// Windows' own entry for the program (used by "Open with" and by a file type the user set to always open with it).
bool updateApplicationEntry(const std::wstring& exe) {
    const std::wstring file = exe.substr(exe.find_last_of(L"\\/") + 1);
    const std::wstring key = L"Software\\Classes\\Applications\\" + file;
    bool changed = false;
    changed |= writeString(key, L"FriendlyAppName", L"CADscout");
    changed |= writeString(key + L"\\DefaultIcon", nullptr, quoted(exe) + L",0");
    changed |= writeString(key + L"\\shell\\open\\command", nullptr, quoted(exe) + L" \"%1\"");
    for (const QString& ext : modelExtensions())
        changed |= writeString(key + L"\\SupportedTypes", (L"." + ext.toStdWString()).c_str(), L"");
    return changed;
}

std::wstring startMenuLink() {
    PWSTR folder = nullptr;
    std::wstring path;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Programs, 0, nullptr, &folder))) path = std::wstring(folder) + L"\\CADscout.lnk";
    CoTaskMemFree(folder);
    return path;
}

// The Start menu shortcut (Windows search lists the shortcuts of the Start menu as apps).
void updateStartMenu(bool on, const std::wstring& exe) {
    const std::wstring link = startMenuLink();
    if (link.empty()) return;
    const bool exists = GetFileAttributesW(link.c_str()) != INVALID_FILE_ATTRIBUTES;
    if (!on) {
        if (exists) DeleteFileW(link.c_str());
        return;
    }
    const HRESULT init = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    IShellLinkW* shell = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_IShellLinkW,
                                   reinterpret_cast<void**>(&shell)))) {
        IPersistFile* file = nullptr;
        if (SUCCEEDED(shell->QueryInterface(IID_IPersistFile, reinterpret_cast<void**>(&file)))) {
            bool upToDate = false;
            if (exists && SUCCEEDED(file->Load(link.c_str(), STGM_READ))) {
                wchar_t target[MAX_PATH * 4] = {};
                upToDate = SUCCEEDED(shell->GetPath(target, int(std::size(target)), nullptr, SLGP_RAWPATH)) &&
                           _wcsicmp(target, exe.c_str()) == 0;
            }
            if (!upToDate) {
                const std::wstring dir = exe.substr(0, exe.find_last_of(L"\\/"));
                shell->SetPath(exe.c_str());
                shell->SetWorkingDirectory(dir.c_str());
                shell->SetArguments(L"");
                shell->SetDescription(L"CAD & 3D print file viewer");
                shell->SetIconLocation(exe.c_str(), 0);
                file->Save(link.c_str(), TRUE);
            }
            file->Release();
        }
        shell->Release();
    }
    if (SUCCEEDED(init)) CoUninitialize();
}

}  // namespace

bool localFile(const QString& path) {
    const std::wstring name = QDir::toNativeSeparators(QFileInfo(path).absoluteFilePath()).toStdWString();
    if (name.size() < 3 || name[1] != L':' || GetDriveTypeW(name.substr(0, 3).c_str()) != DRIVE_FIXED) return false;
    const DWORD flags = GetFileAttributesW(name.c_str());
    // Synced files can be reparse points even when completely local. Avoid recalling placeholders.
    return flags != INVALID_FILE_ATTRIBUTES && !(flags & (FILE_ATTRIBUTE_OFFLINE | FILE_ATTRIBUTE_DIRECTORY |
                                                          FILE_ATTRIBUTE_RECALL_ON_OPEN | FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS))
           && !QFileInfo(path).isSymLink();
}

void apply(bool explorerMenu, bool startMenu) {
    const std::wstring exe = exePath();
    if (exe.empty()) return;
    bool changed = updateExplorerMenu(explorerMenu, exe);
    changed |= updateApplicationEntry(exe);
    changed |= repointOldEntries(exe);
    if (changed) SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);  // Explorer re-reads the menus
    updateStartMenu(startMenu, exe);
}

QString programFolder() { return QDir::toNativeSeparators(QFileInfo(QString::fromStdWString(exePath())).absolutePath()); }

bool uninstall() {
    const std::wstring exe = exePath();
    const std::wstring exeName = fileNameOf(exe);

    // Explorer, Start menu and "Open with".
    updateExplorerMenu(false, exe);
    updateStartMenu(false, exe);
    const std::wstring appId = L"Applications\\" + exeName;
    for (const QString& ext : modelExtensions()) {
        std::set<std::wstring> ids = ourProgIds(ext, exe);
        for (const std::wstring& id : ids) {
            dropFromOpenWith(ext, id);
            std::wstring def;
            if (readString(extKey(ext), nullptr, def) && _wcsicmp(def.c_str(), id.c_str()) == 0) removeValue(extKey(ext), L"");
            removeKey(L"Software\\Classes\\" + id);
        }
        ids.insert(appId);
        // "Always open with CADscout": Windows asks again next time.
        for (const wchar_t* choice : {L"\\UserChoice", L"\\UserChoiceLatest"}) {
            std::wstring progId;
            if (readString(fileExtsKey(ext) + choice, L"ProgId", progId))
                for (const std::wstring& id : ids)
                    if (_wcsicmp(progId.c_str(), id.c_str()) == 0) removeKey(fileExtsKey(ext) + choice);
        }
        // The recently used programs of "Open with" (letters a, b, ... and their order in MRUList).
        const std::wstring list = fileExtsKey(ext) + L"\\OpenWithList";
        std::wstring order;
        readString(list, L"MRUList", order);
        for (const auto& [name, data] : values(list)) {
            if (name.size() != 1 || _wcsicmp(data.c_str(), exeName.c_str()) != 0) continue;
            removeValue(list, name);
            const size_t at = order.find(name[0]);
            if (at != std::wstring::npos) order.erase(at, 1);
            writeString(list, L"MRUList", order);
        }
    }
    removeKey(L"Software\\Classes\\" + appId);
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);

    // Settings (QSettings: HKCU\Software\<organization>\<application>), then the organization key if nothing else is in it.
    const std::wstring org = L"Software\\" + QCoreApplication::organizationName().toStdWString();
    removeKey(org + L"\\" + QCoreApplication::applicationName().toStdWString());
    RegDeleteKeyW(HKEY_CURRENT_USER, org.c_str());  // fails (and keeps it) while it still has other entries

    // Cache and temporary files.
    const QString data = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);  // ...\CADscout\CADscout
    QDir(data).removeRecursively();
    QDir().rmdir(QFileInfo(data).absolutePath());  // ...\CADscout, only when empty
    QDir(QDir::tempPath() + "/CADscout").removeRecursively();

    // The program's own files: a hidden PowerShell script waits until every CADscout window of this folder has closed.
    const QString dir = programFolder();
    if (!QFileInfo::exists(dir + "\\CADscout-files.txt")) return false;
    QString quotedDir = dir;
    quotedDir.replace("'", "''");
    const QString script = QDir::toNativeSeparators(QDir::tempPath() + QString("/CADscout-uninstall-%1.ps1")
                                                                           .arg(QCoreApplication::applicationPid()));
    const QString text = QString(
        "$ErrorActionPreference = 'SilentlyContinue'\r\n"
        "$dir = '%1'\r\n"
        "$deadline = (Get-Date).AddMinutes(2)\r\n"
        "while ((Get-Process | Where-Object { $_.Path -and $_.Path.StartsWith($dir + '\\', 'OrdinalIgnoreCase') }) -and "
        "(Get-Date) -lt $deadline) { Start-Sleep -Milliseconds 300 }\r\n"
        "Start-Sleep -Milliseconds 500\r\n"
        "$list = Join-Path $dir 'CADscout-files.txt'\r\n"
        "foreach ($f in Get-Content -LiteralPath $list -Encoding UTF8) { if ($f.Trim()) { Remove-Item -LiteralPath (Join-Path $dir $f.Trim()) -Force } }\r\n"
        "Remove-Item -LiteralPath $list -Force\r\n"
        "Get-ChildItem -LiteralPath $dir -Directory -Recurse | Sort-Object { $_.FullName.Length } -Descending | "
        "Where-Object { -not (Get-ChildItem -LiteralPath $_.FullName -Force) } | Remove-Item -Force\r\n"
        "if (-not (Get-ChildItem -LiteralPath $dir -Force)) { Remove-Item -LiteralPath $dir -Force }\r\n"
        "Remove-Item -LiteralPath $PSCommandPath -Force\r\n").arg(quotedDir);
    QFile f(script);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) return false;
    f.write("\xEF\xBB\xBF");  // UTF-8 with BOM, so Windows PowerShell reads non-English folder names correctly
    f.write(text.toUtf8());
    f.close();

    wchar_t windows[MAX_PATH] = {};
    GetSystemWindowsDirectoryW(windows, MAX_PATH);
    const std::wstring powershell = std::wstring(windows) + L"\\System32\\WindowsPowerShell\\v1.0\\powershell.exe";
    std::wstring command = quoted(powershell) + L" -NoProfile -ExecutionPolicy Bypass -WindowStyle Hidden -File " +
                           quoted(script.toStdWString());
    const std::wstring temp = QDir::toNativeSeparators(QDir::tempPath()).toStdWString();
    STARTUPINFOW si = {};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi = {};
    if (!CreateProcessW(powershell.c_str(), command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr,
                        temp.c_str(), &si, &pi))
        return false;
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
}

void allowSnapping(quintptr windowHandle) {
    HWND hwnd = reinterpret_cast<HWND>(windowHandle);
    if (!hwnd) return;
    const LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
    const LONG_PTR wanted = style | WS_THICKFRAME | WS_MAXIMIZEBOX | WS_MINIMIZEBOX | WS_SYSMENU;
    if (wanted == style) return;
    SetWindowLongPtrW(hwnd, GWL_STYLE, wanted);
    // Let Windows ask for the frame size again (Qt answers "none" for a frameless window).
    SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
                 SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
}

}  // namespace WindowsIntegration
