#include "FileContextMenu.h"
#include <commctrl.h>
#include <shellapi.h>
#include <sherrors.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <wrl/client.h>
#include <memory>
#include <type_traits>

namespace lume {
namespace {
using Microsoft::WRL::ComPtr;
using Result=FileMenuResult;
constexpr UINT firstCommand=1,lastCommand=0x7fff;

// 外壳菜单会运行自己的消息循环。用户选择命令以前，原路径可能已指向另一项。
struct FileIdentity {
    DWORD volume{},high{},low{},kind{};
    FILETIME created{};

    bool Read(const std::wstring& path) {
        const auto file=CreateFileW(path.c_str(),0,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,
            nullptr,OPEN_EXISTING,FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
        if (file==INVALID_HANDLE_VALUE) return false;
        BY_HANDLE_FILE_INFORMATION info{};
        const auto ok=GetFileInformationByHandle(file,&info);
        CloseHandle(file);
        if (!ok) return false;
        volume=info.dwVolumeSerialNumber;
        high=info.nFileIndexHigh;
        low=info.nFileIndexLow;
        kind=info.dwFileAttributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT);
        created=info.ftCreationTime;
        return true;
    }
    bool Matches(const std::wstring& path) const {
        FileIdentity other;
        return other.Read(path) && volume==other.volume && high==other.high && low==other.low &&
               kind==other.kind && !CompareFileTime(&created,&other.created);
    }
};

// 相对子项借用完整标识列表的内存。按菜单、父目录、标识列表的顺序释放。
struct ShellItemMenu {
    std::unique_ptr<std::remove_pointer_t<PIDLIST_ABSOLUTE>,decltype(&CoTaskMemFree)> item{nullptr,CoTaskMemFree};
    ComPtr<IShellFolder> parent;
    ComPtr<IContextMenu> context;

    bool Bind(HWND owner,const std::wstring& path) {
        PIDLIST_ABSOLUTE raw{};
        const auto parsed=SHParseDisplayName(path.c_str(),nullptr,&raw,0,nullptr);
        item.reset(raw);
        if (FAILED(parsed) || !item) return false;
        PCUITEMID_CHILD child{};
        if (FAILED(SHBindToParent(item.get(),IID_PPV_ARGS(parent.GetAddressOf()),&child)) ||
            !parent || !child || !child->mkid.cb) return false;
        return SUCCEEDED(parent->GetUIObjectOf(owner,1,&child,IID_IContextMenu,nullptr,
            reinterpret_cast<void**>(context.GetAddressOf()))) && context;
    }
};

// 只在弹出期间接管本次菜单的消息。控件的自绘消息仍由宿主窗口处理。
struct MenuRelay {
    HWND owner{};
    ComPtr<IContextMenu3> third;
    ComPtr<IContextMenu2> second;
    bool shown{};

    bool Attach(HWND host,IContextMenu* context) {
        if (FAILED(context->QueryInterface(IID_PPV_ARGS(third.GetAddressOf()))))
            context->QueryInterface(IID_PPV_ARGS(second.GetAddressOf()));
        DWORD_PTR existing{};
        if (GetWindowSubclass(host,Relay,1,&existing) ||
            !SetWindowSubclass(host,Relay,1,reinterpret_cast<DWORD_PTR>(this))) return false;
        owner=host;
        return true;
    }
    void Detach() {
        if (owner) RemoveWindowSubclass(owner,Relay,1);
        owner=nullptr;
    }
    ~MenuRelay() {Detach();}

    static LRESULT CALLBACK Relay(HWND host,UINT message,WPARAM w,LPARAM l,UINT_PTR,DWORD_PTR data) {
        auto& self=*reinterpret_cast<MenuRelay*>(data);
        switch (message) {
        case WM_NCDESTROY:
            self.Detach();
            if (self.shown) EndMenu();
            break;
        case WM_ENTERMENULOOP:
            self.shown=true;
            break;
        case WM_INITMENUPOPUP:
            if (HIWORD(l)) break;
            self.shown=true;
            [[fallthrough]];
        case WM_DRAWITEM:
        case WM_MEASUREITEM:
        case WM_MENUCHAR: {
            if (message==WM_DRAWITEM && (w || !l || reinterpret_cast<DRAWITEMSTRUCT*>(l)->CtlType!=ODT_MENU)) break;
            if (message==WM_MEASUREITEM && (w || !l || reinterpret_cast<MEASUREITEMSTRUCT*>(l)->CtlType!=ODT_MENU)) break;
            LRESULT result=(message==WM_DRAWITEM || message==WM_MEASUREITEM)?TRUE:0;
            if (self.third) {
                const auto hr=self.third->HandleMenuMsg2(message,w,l,&result);
                if (hr==S_OK) return result;
                if (hr==E_NOTIMPL && message!=WM_MENUCHAR && self.third->HandleMenuMsg(message,w,l)==S_OK) return result;
            }
            if (self.second && message!=WM_MENUCHAR && self.second->HandleMenuMsg(message,w,l)==S_OK) return result;
            break;
        }
        }
        return DefSubclassProc(host,message,w,l);
    }
};

bool RenameCommand(IContextMenu* context,UINT offset) {
    // 使用规范动词，不比较本地化的显示文字。部分旧外壳扩展只返回窄字符。
    wchar_t verb[128]{};
    if (context->GetCommandString(offset,GCS_VERBW,nullptr,reinterpret_cast<char*>(verb),127)==S_OK && *verb)
        return !lstrcmpiW(verb,L"rename");
    // 预留双倍窄字符缓冲，防止有缺陷的外壳扩展向 GCS_VERBA 写入宽字符造成栈溢出。
    char narrow[256]{};
    return context->GetCommandString(offset,GCS_VERBA,nullptr,narrow,127)==S_OK && !lstrcmpiA(narrow,"rename");
}

FileMenuResult Choose(HWND owner,const std::wstring& path,const FileIdentity& original,
                      POINT screen,IContextMenu* context,bool extended) {
    std::unique_ptr<std::remove_pointer_t<HMENU>,decltype(&DestroyMenu)> menu(CreatePopupMenu(),DestroyMenu);
    if (!menu) return Result::Unavailable;
    const auto flags=CMF_ITEMMENU|CMF_CANRENAME|(extended?CMF_EXTENDEDVERBS:0);
    const auto queried=context->QueryContextMenu(menu.get(),0,firstCommand,lastCommand,flags);
    if (FAILED(queried) || !HRESULT_CODE(queried) || GetMenuItemCount(menu.get())<=0) return Result::Unavailable;
    if (!IsWindow(owner)) return Result::Canceled;
    UINT command{};
    {
        MenuRelay relay;
        if (!relay.Attach(owner,context)) return Result::Unavailable;
        command=TrackPopupMenuEx(menu.get(),TPM_RETURNCMD|TPM_RIGHTBUTTON|TPM_LEFTALIGN,screen.x,screen.y,owner,nullptr);
        if (!relay.owner) return Result::Canceled;
        if (!command) return relay.shown?Result::Canceled:Result::Unavailable;
    }
    if (command<firstCommand || command>lastCommand ||
        command-firstCommand>=static_cast<UINT>(HRESULT_CODE(queried))) return Result::Failed;
    const auto offset=command-firstCommand;
    std::wstring dir;
    if (const auto slash=path.find_last_of(L'\\');slash!=path.npos)
        dir=path.substr(0,slash==2 && path[1]==L':'?3:slash);
    CMINVOKECOMMANDINFOEX info{};
    info.cbSize=sizeof(info);
    info.fMask=CMIC_MASK_UNICODE|CMIC_MASK_PTINVOKE;
    // 展开扩展命令时的按键可能已松开。尤其删除操作只使用实际选择命令时的状态。
    if (GetKeyState(VK_SHIFT)&0x8000) info.fMask|=CMIC_MASK_SHIFT_DOWN;
    if (GetKeyState(VK_CONTROL)&0x8000) info.fMask|=CMIC_MASK_CONTROL_DOWN;
    info.hwnd=owner;
    info.lpVerb=MAKEINTRESOURCEA(offset);
    info.lpVerbW=MAKEINTRESOURCEW(offset);
    if (!dir.empty()) info.lpDirectoryW=dir.c_str();
    info.nShow=SW_SHOWNORMAL;
    info.ptInvoke=screen;
    const bool rename=RenameCommand(context,offset);
    if (!IsWindow(owner)) return Result::Canceled;
    if (!original.Matches(path)) return Result::Failed;
    if (rename) return Result::Rename;
    const auto hr=context->InvokeCommand(reinterpret_cast<CMINVOKECOMMANDINFO*>(&info));
    if (hr==HRESULT_FROM_WIN32(ERROR_CANCELLED) || hr==HRESULT_FROM_WIN32(ERROR_OPERATION_ABORTED) ||
        hr==COPYENGINE_E_USER_CANCELLED || hr==COPYENGINE_E_CANCELLED || hr==E_ABORT) return Result::Canceled;
    return SUCCEEDED(hr)?Result::Invoked:Result::Failed;
}
} // namespace

FileMenuResult ShowFileContextMenu(HWND owner,const std::wstring& path,POINT screen) noexcept {
    if (!owner || GetWindowThreadProcessId(owner,nullptr)!=GetCurrentThreadId() ||
        path.empty() || path.find(L'\0')!=path.npos || PathIsRelativeW(path.c_str())) return Result::Unavailable;
    const bool extended=(GetKeyState(VK_SHIFT)&0x8000)!=0;
    try {
        // 复制路径以免弹出期间发生的文件刷新使调用方的引用失效。
        const std::wstring target=path;
        FileIdentity identity;
        if (!identity.Read(target)) return Result::Unavailable;
        ShellItemMenu shell;
        if (!shell.Bind(owner,target)) return Result::Unavailable;
        return Choose(owner,target,identity,screen,shell.context.Get(),extended);
    } catch (...) {
        return Result::Failed;
    }
}
} // namespace lume
