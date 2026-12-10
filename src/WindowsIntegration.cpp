#include "WindowsIntegration.h"

#include "Formats.h"

#include <iterator>
#include <string>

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
    changed |= writeString(key, L"FriendlyAppName", L"CADscout Lite");
    changed |= writeString(key + L"\\DefaultIcon", nullptr, quoted(exe) + L",0");
    changed |= writeString(key + L"\\shell\\open\\command", nullptr, quoted(exe) + L" \"%1\"");
    for (const QString& ext : modelExtensions())
        changed |= writeString(key + L"\\SupportedTypes", (L"." + ext.toStdWString()).c_str(), L"");
    return changed;
}

std::wstring startMenuLink() {
    PWSTR folder = nullptr;
    std::wstring path;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Programs, 0, nullptr, &folder))) path = std::wstring(folder) + L"\\CADscout Lite.lnk";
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

void apply(bool explorerMenu, bool startMenu) {
    const std::wstring exe = exePath();
    if (exe.empty()) return;
    bool changed = updateExplorerMenu(explorerMenu, exe);
    changed |= updateApplicationEntry(exe);
    if (changed) SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);  // Explorer re-reads the menus
    updateStartMenu(startMenu, exe);
}

}  // namespace WindowsIntegration
