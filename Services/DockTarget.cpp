#include "DockTarget.h"
#include "TaskbarMenu.h"

#include <appmodel.h>
#include <shellapi.h>
#include <shlobj.h>
#include <wrl/client.h>
#include <iterator>
#include <string_view>
#include <vector>

namespace lume {
namespace {
using Microsoft::WRL::ComPtr;
using View = std::wstring_view;
constexpr size_t maxName = 150, maxPath = 2048;
constexpr int iconSize = 160;

bool Equal(View a, View b) {
    if (a.empty() || a.size() != b.size() || a.size() > maxPath) return false;
    const auto length = static_cast<int>(a.size());
    return CompareStringOrdinal(a.data(), length, b.data(), length, TRUE) == CSTR_EQUAL;
}

bool SafeText(View text) {
    for (size_t i = 0; i < text.size(); ++i) {
        const auto c = text[i];
        if (c < 32 || (c >= 127 && c <= 159) || (c >= 0x2028 && c <= 0x202e) ||
            (c >= 0x2066 && c <= 0x2069) || IS_LOW_SURROGATE(c)) return false;
        if (IS_HIGH_SURROGATE(c) && (++i == text.size() || !IS_LOW_SURROGATE(text[i]))) return false;
    }
    return true;
}

bool Device(View part) {
    auto stem = part.substr(0, part.find(L'.'));
    while (!stem.empty() && stem.back() == L' ') stem.remove_suffix(1);
    if (stem.size() == 3)
        return Equal(stem,L"CON") || Equal(stem,L"PRN") || Equal(stem,L"AUX") || Equal(stem,L"NUL");
    if (stem.size() == 4 && (Equal(stem.substr(0,3),L"COM") || Equal(stem.substr(0,3),L"LPT")))
        return View(L"0123456789¹²³").find(stem.back()) != View::npos;
    return Equal(stem,L"CONIN$") || Equal(stem,L"CONOUT$");
}

bool Executable(View path) {
    if (path.size() < 8 || path.size() > maxPath || path.substr(1,2) != L":\\" ||
        !((path[0] >= 'A' && path[0] <= 'Z') || (path[0] >= 'a' && path[0] <= 'z')) ||
        !Equal(path.substr(path.size()-4),L".exe") || path.find_first_of(L":/\"<>|?*",3) != View::npos ||
        !SafeText(path)) return false;
    path.remove_prefix(3);
    for (;;) {
        const auto slash = path.find(L'\\');
        const auto part = path.substr(0,slash);
        if (part.empty() || part.size() > 255 || part.back() == L'.' || part.back() == L' ' ||
            Device(part)) return false;
        if (slash == View::npos) return part.size() > 4;
        path.remove_prefix(slash+1);
    }
}

bool PackageId(const std::wstring& id) {
    // 系统解析函数仅检查字符串语法，不枚举已安装的包。
    if (id.empty() || id.size() > 256 || id.find_first_not_of(
        L"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-._!") != id.npos) return false;
    const auto split = id.find(L'!');
    if (split == id.npos || split+1 == id.size() || id[split+1] == L'.' || id.back() == L'.' ||
        id.find(L"..",split+1) != id.npos) return false;
    wchar_t family[PACKAGE_FAMILY_NAME_MAX_LENGTH+1], app[PACKAGE_RELATIVE_APPLICATION_ID_MAX_LENGTH+1];
    UINT32 a = static_cast<UINT32>(std::size(family)), b = static_cast<UINT32>(std::size(app));
    return ParseApplicationUserModelId(id.c_str(), &a, family, &b, app) == ERROR_SUCCESS;
}

// 只在真正读取图标或打开程序时检查磁盘。从盘符逐级确认，避免跟随目录联接、
// 符号链接、应用执行别名或按需下载的占位文件。
bool LocalFile(std::wstring path) {
    const wchar_t drive[]{path[0], L':', L'\\', 0};
    const UINT type = GetDriveTypeW(drive);
    if (type != DRIVE_FIXED && type != DRIVE_REMOVABLE && type != DRIVE_RAMDISK) return false;
    constexpr DWORD skip = FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_OFFLINE |
        FILE_ATTRIBUTE_RECALL_ON_OPEN | FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS;
    for (size_t i = 3; i <= path.size(); ++i) {
        if (i < path.size() && path[i] != L'\\') continue;
        if (i < path.size()) path[i] = 0;
        const DWORD attr = GetFileAttributesW(path.c_str());
        if (attr == INVALID_FILE_ATTRIBUTES || (attr & skip)) return false;
        if (i == path.size()) return !(attr & FILE_ATTRIBUTE_DIRECTORY);
        if (!(attr & FILE_ATTRIBUTE_DIRECTORY)) return false;
        path[i] = L'\\';
    }
    return false;
}

struct Apartment {
    // Shell 图标与激活接口需要 STA；若调用线程已以 MTA 初始化，仍可继续使用现有套间。
    HRESULT status = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    ~Apartment() { if (SUCCEEDED(status)) CoUninitialize(); }
    explicit operator bool() const { return SUCCEEDED(status) || status == RPC_E_CHANGED_MODE; }
};

HICON PackageIcon(const std::wstring& id) {
    Apartment apartment;
    ComPtr<IShellItemImageFactory> images;
    if (!apartment || FAILED(SHCreateItemInKnownFolder(FOLDERID_AppsFolder, 0, id.c_str(),
                                                      IID_PPV_ARGS(&images)))) return nullptr;
    HBITMAP color{};
    if (FAILED(images->GetImage({iconSize,iconSize}, SIIGBF_ICONONLY, &color)) || !color) return nullptr;
    BITMAP bitmap{};
    HICON result{};
    if (GetObjectW(color,sizeof(bitmap),&bitmap) == sizeof(bitmap) && bitmap.bmWidth > 0 &&
        bitmap.bmHeight > 0 && bitmap.bmWidth <= 256 && bitmap.bmHeight <= 256) {
        // 使用图像本身的透明度。若资源没有透明通道，也不能让未初始化的掩码遮掉像素。
        const std::vector<WORD> mask(static_cast<size_t>((bitmap.bmWidth+15)/16)*bitmap.bmHeight, 0);
        ICONINFO info{};
        info.fIcon = TRUE;
        info.hbmColor = color;
        info.hbmMask = CreateBitmap(bitmap.bmWidth, bitmap.bmHeight, 1, 1, mask.data());
        if (info.hbmMask) {
            result = CreateIconIndirect(&info);
            DeleteObject(info.hbmMask);
        }
    }
    DeleteObject(color);
    return result;
}
} // namespace

DockTarget DockTarget::From(const WindowItem& item) {
    DockTarget result;
    if (!item.appId.empty()) {
        if (!PackageId(item.appId)) return {};
        result.appId = item.appId;
    }
    if (Executable(item.exePath)) result.path = item.exePath;
    if (!result.Valid()) return {};

    // 元数据缺失时窗口服务用标题作临时显示名。固定时不要保存文档标题。
    View label = item.appName;
    if (label.empty() || label == item.title || !SafeText(label)) {
        if (!result.path.empty()) {
            const auto start = result.path.rfind(L'\\') + 1;
            label = View(result.path).substr(start,result.path.size()-start-4);
        } else label = View(result.appId).substr(0,result.appId.find(L'_'));
    }
    result.name = label.substr(0,maxName);
    if (!result.name.empty() && IS_HIGH_SURROGATE(result.name.back())) result.name.pop_back();
    return result;
}

bool DockTarget::Valid() const {
    if (name.size() > maxName || !SafeText(name) || (!path.empty() && !Executable(path))) return false;
    if (!appId.empty()) return PackageId(appId);
    // 托管的子窗口尚未就绪时，不能把系统宿主固定成独立应用。
    return !path.empty() && !Equal(View(path).substr(path.rfind(L'\\')+1),L"ApplicationFrameHost.exe");
}

bool DockTarget::Matches(const WindowItem& item) const {
    const bool same = appId.empty() && item.appId.empty() ? Equal(path,item.exePath) : Equal(appId,item.appId);
    return same && Valid();
}

bool DockTarget::Same(const DockTarget& other) const {
    const bool same = appId.empty() && other.appId.empty() ? Equal(path,other.path) : Equal(appId,other.appId);
    return same && Valid() && other.Valid();
}

HICON DockTarget::LoadIcon() const {
    if (!Valid()) return nullptr;
    if (!appId.empty()) return PackageIcon(appId);
    if (!LocalFile(path)) return nullptr;
    HICON icon{};
    return PrivateExtractIconsW(path.c_str(), 0, iconSize, iconSize, &icon, nullptr, 1, 0) == 1 ? icon : nullptr;
}

const wchar_t* DockTarget::Argument(DockTask task) const {
    if (task==DockTask::Open) return L"";
    if (path.empty() || !appId.empty()) return nullptr;
    const auto exe=View(path).substr(path.rfind(L'\\')+1);
    const bool edge=Equal(exe,L"msedge.exe");
    if (task==DockTask::PrivateWindow) {
        if (edge) return L"-inprivate";
        if (Equal(exe,L"firefox.exe")) return L"-private-window";
        if (Equal(exe,L"chrome.exe") || Equal(exe,L"brave.exe") || Equal(exe,L"vivaldi.exe"))
            return L"--incognito";
    }
    if (task==DockTask::NewWindow && (edge || Equal(exe,L"chrome.exe") || Equal(exe,L"brave.exe") ||
        Equal(exe,L"vivaldi.exe") || Equal(exe,L"Code.exe") || Equal(exe,L"Cursor.exe")))
        return L"--new-window";
    return nullptr;
}

bool DockTarget::Launch(HWND owner,DockTask task) const {
    return Activate(owner,Argument(task),nullptr);
}

bool DockTarget::CanOpenDocuments() const {
    if (!Valid()) return false;
    // 命令解释器和脚本宿主会把普通文本当作指令。不给这类程序附加文件参数。
    if (!appId.empty()) {
        const auto family=View(appId).substr(0,appId.find(L'_'));
        for (const auto* pkg:{L"Microsoft.WindowsTerminal",L"Microsoft.WindowsTerminalPreview",
                              L"Microsoft.PowerShell",L"Microsoft.PowerShellPreview",
                              L"PythonSoftwareFoundation.Python"}) {
            const View prefix(pkg);
            if (family.size()>=prefix.size() && Equal(family.substr(0,prefix.size()),prefix)) return false;
        }
    }
    if (!path.empty()) {
        const auto file=View(path).substr(path.rfind(L'\\')+1);
        for (const auto* host:{L"cmd.exe",L"conhost.exe",L"powershell.exe",L"pwsh.exe",L"wt.exe",
                L"WindowsTerminal.exe",L"wscript.exe",L"cscript.exe",L"mshta.exe",L"rundll32.exe",
                L"wsl.exe",L"sh.exe",L"bash.exe",L"node.exe",L"deno.exe",L"bun.exe",L"python.exe",
                L"pythonw.exe",L"py.exe",L"php.exe",L"ruby.exe",L"perl.exe",L"Lume.exe"})
            if (Equal(file,host)) return false;
    }
    return true;
}

bool DockTarget::OpenDocument(HWND owner,const std::wstring& document) const {
    // 始终交给本次点击的应用，拒绝执行链接参数、脚本和非本地路径。
    if (!CanOpenDocuments() || !IsTaskbarDocument(document) || document.find(L'"')!=document.npos) return false;
    return Activate(owner,L"",&document);
}

bool DockTarget::Activate(HWND owner,const wchar_t* argument,const std::wstring* document) const {
    if (!argument || !Valid()) return false;
    if (!appId.empty()) {
        Apartment apartment;
        ComPtr<IApplicationActivationManager> manager;
        if (!apartment || FAILED(CoCreateInstance(CLSID_ApplicationActivationManager, nullptr, CLSCTX_LOCAL_SERVER,
                                                  IID_PPV_ARGS(&manager)))) return false;
        DWORD pid{};
        if (owner && GetWindowThreadProcessId(owner,&pid) && pid == GetCurrentProcessId())
            CoAllowSetForegroundWindow(manager.Get(), nullptr);
        if (document) {
            ComPtr<IShellItem> file;
            ComPtr<IShellItemArray> files;
            if (FAILED(SHCreateItemFromParsingName(document->c_str(),nullptr,IID_PPV_ARGS(&file))) ||
                FAILED(SHCreateShellItemArrayFromShellItem(file.Get(),IID_PPV_ARGS(&files)))) return false;
            return manager->ActivateForFile(appId.c_str(),files.Get(),L"open",&pid)==S_OK;
        }
        return manager->ActivateApplication(appId.c_str(), nullptr, AO_NOERRORUI, &pid) == S_OK;
    }
    if (!LocalFile(path)) return false;
    // 只附加由程序内置的任务参数，绝不从窗口标题或布局文件拼接命令。
    auto command = L"\"" + path + L"\"";
    if (document) command+=L" \""+*document+L"\"";
    else if (*argument) {command+=L" ";command+=argument;}
    const auto directory = path.substr(0,path.rfind(L'\\')+1);
    STARTUPINFOW startup{sizeof(startup)};
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(path.c_str(), command.data(), nullptr, nullptr, FALSE, 0, nullptr,
                        directory.c_str(), &startup, &process)) {
        if (GetLastError()==ERROR_ELEVATION_REQUIRED && !document) {
            SHELLEXECUTEINFOW sei{sizeof(sei)};
            sei.hwnd=owner;
            sei.lpVerb=L"open";
            sei.lpFile=path.c_str();
            sei.lpParameters=*argument?argument:nullptr;
            sei.lpDirectory=directory.c_str();
            sei.nShow=SW_SHOWNORMAL;
            return ShellExecuteExW(&sei)!=FALSE;
        }
        return false;
    }
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return true;
}

} // namespace lume
