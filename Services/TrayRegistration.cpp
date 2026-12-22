#include "TrayRegistration.h"
#include "ShellOwnership.h"
#include "TrayService.h"
#include <shellapi.h>
#include <cstddef>

namespace lume {
namespace {
// 通知区兼容协议中的句柄是 32 位，不能把传输结构直接解释成本进程的通知结构。
// 只取被点击图标的标识、回调与版本，不访问气泡内容、文本和图片。
struct Wire {
    DWORD signature,operation,size,window,number,flags,message;
    BYTE reserved[780];
    UINT version;
    BYTE padding[132];
    GUID guid;
    DWORD balloon;
};
static_assert(offsetof(Wire,version)==808 && sizeof(Wire)==964);

DWORD owner(HWND window) {
    DWORD process{};
    return window && GetWindowThreadProcessId(window,&process)?process:0;
}

bool live(const TrayRegistration& target) {
    if (!target.Available() || owner(target.window)!=target.process || target.process==GetCurrentProcessId() ||
        target.process==owner(GetShellWindow())) return false;
    NOTIFYICONIDENTIFIER key{sizeof(key),target.window,target.number,target.guid};
    RECT rect{};
    return Shell_NotifyIconGetRect(&key,&rect)==S_OK && !IsRectEmpty(&rect);
}

constexpr wchar_t trayClass[]=L"Shell_TrayWnd";
struct Request {
    const TrayRegistration& target;
    HWND system;
    DWORD shell;
    UINT message{},version{},number{};
    bool invalid{},reset{};

    bool Receive(const COPYDATASTRUCT* data) {
        if (!data || data->dwData!=1 || data->cbData<sizeof(Wire) || !data->lpData) return false;
        const auto& icon=*static_cast<const Wire*>(data->lpData);
        if (icon.signature!=0x34753423 || icon.size!=sizeof(Wire)-8 ||
            icon.window!=HandleToULong(target.window) || owner(target.window)!=target.process) return false;
        if (target.guid==GUID{}) {
            if ((icon.flags&NIF_GUID) || icon.number!=target.number) return false;
        } else if (!(icon.flags&NIF_GUID) || icon.guid!=target.guid) return false;
        switch (icon.operation) {
            case NIM_ADD:
                // 此项目已经在系统中。新通知区只接受该图标本次明确声明的回调。
                if (!(icon.flags&NIF_MESSAGE) || icon.message<WM_USER || icon.message>0xffff || message) {
                    invalid=true;
                    return true;
                }
                message=icon.message;
                number=icon.number;
                return true;
            case NIM_SETVERSION:
                if (!message || (target.guid==GUID{} && icon.number!=number) ||
                    (icon.version!=0 && icon.version!=NOTIFYICON_VERSION &&
                     icon.version!=NOTIFYICON_VERSION_4)) { invalid=true;return true; }
                version=icon.version;
                return true;
            case NIM_MODIFY:
                if (!message || ((icon.flags&NIF_MESSAGE) && icon.message!=message)) invalid=true;
                return true;
            case NIM_DELETE:
                // 有的通知宿主先清理再重新声明。两步都只作用于本次查询，
                // 不得让清理步骤移除系统通知区中仍然有效的原始图标。
                if (reset || message) invalid=true;
                reset=true;
                return true;
        }
        return false;
    }

    static LRESULT CALLBACK Procedure(HWND host,UINT msg,WPARAM w,LPARAM l) {
        if (msg==WM_NCCREATE) {
            const auto create=reinterpret_cast<const CREATESTRUCTW*>(l);
            SetWindowLongPtrW(host,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(create->lpCreateParams));
        }
        auto* self=reinterpret_cast<Request*>(GetWindowLongPtrW(host,GWLP_USERDATA));
        if (self && msg==WM_COPYDATA && (InSendMessageEx(nullptr)&ISMEX_SEND)) {
            if (HWND(w)==self->target.window && self->Receive(reinterpret_cast<const COPYDATASTRUCT*>(l))) return TRUE;
            // 系统应用栏及其他图标的请求仍由原来的系统通知区处理。
            DWORD_PTR result{};
            if (self->shell && self->shell==owner(self->system))
                SendMessageTimeoutW(self->system,msg,w,l,SMTO_ABORTIFHUNG|SMTO_ERRORONEXIT,120,&result);
            return static_cast<LRESULT>(result);
        }
        if (msg==WM_CLOSE) return 0;
        return DefWindowProcW(host,msg,w,l);
    }

    bool Query() {
        // 仅在微光已接管任务栏时建立按需兼容窗口。仅通知目标窗口，绝不广播，
        // 不激活、不改变系统窗口层级。调用一返回就撤销临时窗口，再复核原有图标。
        if (!shell || owner(system)!=shell || !lume::shell::IsHidden(system) ||
            !GetPropW(system,L"Lume.ShellVisibility.Owner.2") || !live(target) || IsHungAppWindow(target.window))
            return false;
        const UINT created=RegisterWindowMessageW(L"TaskbarCreated");
        if (!created) return false;
        WNDCLASSW cls{};
        cls.hInstance=GetModuleHandleW(nullptr);
        cls.lpfnWndProc=Procedure;
        cls.lpszClassName=trayClass;
        const auto atom=RegisterClassW(&cls);
        if (!atom) return false;
        const auto host=CreateWindowExW(WS_EX_NOACTIVATE|WS_EX_TOOLWINDOW|WS_EX_TOPMOST|WS_EX_TRANSPARENT,
            MAKEINTATOM(atom),L"",WS_POPUP|WS_DISABLED,0,0,0,0,nullptr,nullptr,cls.hInstance,this);
        DWORD_PTR unused{};
        const bool ok=host && FindWindowW(trayClass,nullptr)==host && owner(target.window)==target.process &&
            SendMessageTimeoutW(target.window,created,0,0,SMTO_ABORTIFHUNG|SMTO_ERRORONEXIT,65,&unused);
        if (host) DestroyWindow(host);
        UnregisterClassW(MAKEINTATOM(atom),cls.hInstance);
        return ok && !invalid && message && message!=created && FindWindowW(trayClass,nullptr)==system &&
            live(target) && (version!=NOTIFYICON_VERSION_4 || number<=0xffff);
    }
};
} // namespace

void TrayRegistration::FindOwner(std::wstring_view path) {
    if (guid==GUID{} || path.empty() || window) return;
    // 唯一标识图标不暴露窗口编号。只接受该程序唯一的通知宿主，随后仍须匹配完整图标标识。
    HWND match{};
    DWORD processId{};
    for (const auto cls:{L"Electron_NotifyIconHostWindow",L"OwlElectron_NotifyIconHostWindow",
                         L"Chrome_StatusTrayWindow",L"Lark_StatusTrayWindow"}) {
        HWND candidate{};
        while ((candidate=FindWindowExW(nullptr,candidate,cls,nullptr))) {
            const auto pid=owner(candidate);
            if (!pid || pid==GetCurrentProcessId() || pid==owner(GetShellWindow())) continue;
            const auto proc=OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,FALSE,pid);
            if (!proc) continue;
            wchar_t file[1024]{};
            DWORD length=1024;
            const bool same=QueryFullProcessImageNameW(proc,0,file,&length) &&
                CompareStringOrdinal(file,length,path.data(),static_cast<int>(path.size()),TRUE)==CSTR_EQUAL;
            CloseHandle(proc);
            if (!same) continue;
            if (match) return;
            match=candidate;
            processId=pid;
        }
    }
    window=match;
    process=processId;
}

bool TrayRegistration::Dispatch(TrayGesture gesture,POINT point) const {
    Request attempt{*this,FindWindowW(trayClass,nullptr),owner(GetShellWindow())};
    if (!attempt.Query()) return false;
    auto post=[&](UINT code) {
        const bool modern=attempt.version==NOTIFYICON_VERSION_4;
        const WPARAM arg=modern?MAKEWPARAM(point.x,point.y):attempt.number;
        const LPARAM event=modern?MAKELPARAM(code,attempt.number):code;
        return owner(window)==process && !!PostMessageW(window,attempt.message,arg,event);
    };
    AllowSetForegroundWindow(process);
    // 双击前的第一下已由系统主操作处理。第二次按下是双击事件，随后仍需发出抬起。
    if (gesture==TrayGesture::DoubleClick || gesture==TrayGesture::Click) {
        if (!post(gesture==TrayGesture::Click?WM_LBUTTONDOWN:WM_LBUTTONDBLCLK)) return false;
        if (post(WM_LBUTTONUP) && gesture==TrayGesture::Click && attempt.version>=NOTIFYICON_VERSION)
            post(NIN_SELECT);
        return true;
    }
    if (gesture==TrayGesture::Context) {
        if (!post(WM_RBUTTONDOWN)) return false;
        if (post(WM_RBUTTONUP) && attempt.version>=NOTIFYICON_VERSION) post(WM_CONTEXTMENU);
        return true;
    }
    return false;
}
} // namespace lume
