#include "Services/FileContextMenu.h"
#include <commctrl.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <wrl/client.h>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <source_location>
#include <stdexcept>

namespace {
namespace fs=std::filesystem;
using Result=lume::FileMenuResult;
constexpr POINT position{240,120};

void Check(bool ok,std::source_location where=std::source_location::current()) {
    if (!ok) throw std::runtime_error("文件右键菜单测试失败，第 "+std::to_string(where.line())+" 行");
}

struct Example {
    fs::path folder=fs::temp_directory_path()/(L"微光 菜单-"+std::to_wstring(GetCurrentProcessId())+
        L"-"+std::to_wstring(GetTickCount64()));
    fs::path file=folder/L"中文 & 空格.txt",saved=folder/L"原项.txt";
    static void Create(const fs::path& path) {
        const auto handle=CreateFileW(path.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
        Check(handle!=INVALID_HANDLE_VALUE);
        CloseHandle(handle);
    }
    Example() {Check(fs::create_directory(folder));}
    ~Example() {
        std::error_code ec;
        for (const auto* item:{&file,&saved,&folder}) fs::remove(*item,ec);
    }
};

struct Window {
    HWND handle=CreateWindowExW(WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE,L"STATIC",L"",WS_POPUP,0,0,1,1,
                                nullptr,nullptr,nullptr,nullptr);
    Window() {Check(handle!=nullptr);}
    ~Window() {if (IsWindow(handle)) DestroyWindow(handle);}
};

// 真实外壳菜单只在独立桌面中弹出和取消，不选择任何系统操作。
struct Popup {
    bool visible{},entered{};
    int count{},ticks{};
    static LRESULT CALLBACK Inspect(HWND host,UINT msg,WPARAM w,LPARAM l,UINT_PTR,DWORD_PTR data) {
        auto& p=*reinterpret_cast<Popup*>(data);
        if (msg==WM_ENTERMENULOOP) p.entered=true;
        if (msg==WM_INITMENU) p.count=GetMenuItemCount(reinterpret_cast<HMENU>(w));
        if (msg==WM_TIMER && w==82 && p.entered) {
            HWND popup{};
            while ((popup=FindWindowExW(nullptr,popup,L"#32768",nullptr))) {
                if (GetWindowThreadProcessId(popup,nullptr)==GetCurrentThreadId() && IsWindowVisible(popup)) {
                    p.visible=true;
                    break;
                }
            }
            if (p.visible || ++p.ticks>=30) EndMenu();
        }
        return DefSubclassProc(host,msg,w,l);
    }
    void Cancel(HWND owner,const fs::path& path) {
        Check(SetWindowSubclass(owner,Inspect,82,reinterpret_cast<DWORD_PTR>(this))!=FALSE);
        Check(SetTimer(owner,82,20,nullptr)!=0);
        const auto result=lume::ShowFileContextMenu(owner,path.native(),position);
        KillTimer(owner,82);
        RemoveWindowSubclass(owner,Inspect,82);
        Check(entered && visible && count>0 && result==Result::Canceled);
    }
};

// 模拟外壳处理器中的子菜单与自绘项目，不注册系统扩展，不触发真实文件命令。
struct Handler final:IContextMenu3 {
    ULONG refs{1};
    int version{3};
    unsigned calls{},messages{},offset{},mask{},queryFlags{};
    bool rename{},legacy{};
    HRESULT invocation{S_OK};
    HWND owner{};
    POINT location{};
    HMENU root{},sub{};
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id,void** out) override {
        *out=nullptr;
        if (id!=IID_IUnknown && id!=IID_IContextMenu && id!=IID_IContextMenu2 &&
            !(version==3 && id==IID_IContextMenu3)) return E_NOINTERFACE;
        *out=static_cast<IContextMenu3*>(this);
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override {return ++refs;}
    ULONG STDMETHODCALLTYPE Release() override {return --refs;}
    HRESULT STDMETHODCALLTYPE QueryContextMenu(HMENU menu,UINT,UINT first,UINT,UINT flags) override {
        queryFlags=flags;
        root=menu;
        sub=CreatePopupMenu();
        Check(sub && AppendMenuW(menu,MF_STRING,first,L"命令") &&
              AppendMenuW(menu,MF_POPUP,reinterpret_cast<UINT_PTR>(sub),L"扩展") &&
              AppendMenuW(sub,MF_OWNERDRAW,first+2,nullptr));
        return MAKE_HRESULT(SEVERITY_SUCCESS,0,3);
    }
    HRESULT STDMETHODCALLTYPE InvokeCommand(CMINVOKECOMMANDINFO* command) override {
        const auto* info=reinterpret_cast<CMINVOKECOMMANDINFOEX*>(command);
        Check(info->cbSize==sizeof(*info) && IS_INTRESOURCE(info->lpVerb) && IS_INTRESOURCE(info->lpVerbW));
        Check(LOWORD(info->lpVerb)==LOWORD(info->lpVerbW) && info->nShow==SW_SHOWNORMAL);
        ++calls;
        offset=LOWORD(info->lpVerb);
        owner=info->hwnd;
        mask=info->fMask;
        location=info->ptInvoke;
        return invocation;
    }
    HRESULT STDMETHODCALLTYPE GetCommandString(UINT_PTR,UINT type,UINT*,LPSTR name,UINT n) override {
        if (!rename) return E_NOTIMPL;
        if (type==GCS_VERBW && !legacy) lstrcpynW(reinterpret_cast<LPWSTR>(name),L"Rename",n);
        else if (type==GCS_VERBA) lstrcpynA(name,"rename",n);
        else return E_NOTIMPL;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE HandleMenuMsg(UINT msg,WPARAM,LPARAM) override {
        if (version==2) ++messages;
        return msg==WM_MENUCHAR?E_NOTIMPL:S_OK;
    }
    HRESULT STDMETHODCALLTYPE HandleMenuMsg2(UINT msg,WPARAM,LPARAM,LRESULT* result) override {
        ++messages;
        if (msg==WM_MENUCHAR) *result=MAKELRESULT(2,MNC_SELECT);
        return S_OK;
    }
};

struct Selection {
    UINT command{3};
    bool shift{},control{},destroy{};
    Example* replace{};
} selection;

SHORT TestKey(int key) {
    return (key==VK_SHIFT?selection.shift:key==VK_CONTROL && selection.control)?SHORT(-32768):0;
}

BOOL TestPopup(HMENU menu,UINT flags,int x,int y,HWND owner,LPTPMPARAMS) {
    Check(GetMenuItemCount(menu)==2 && (flags&TPM_RETURNCMD) && (flags&TPM_RIGHTBUTTON));
    Check(x==position.x && y==position.y);
    const auto sub=GetSubMenu(menu,1);
    Check(sub && GetMenuItemCount(sub)==1);
    SendMessageW(owner,WM_ENTERMENULOOP,TRUE,0);
    SendMessageW(owner,WM_INITMENUPOPUP,reinterpret_cast<WPARAM>(sub),MAKELPARAM(1,FALSE));
    MEASUREITEMSTRUCT measure{ODT_MENU};
    DRAWITEMSTRUCT draw{ODT_MENU};
    Check(SendMessageW(owner,WM_MEASUREITEM,0,reinterpret_cast<LPARAM>(&measure)));
    Check(SendMessageW(owner,WM_DRAWITEM,0,reinterpret_cast<LPARAM>(&draw)));
    draw.CtlType=ODT_BUTTON;
    SendMessageW(owner,WM_DRAWITEM,42,reinterpret_cast<LPARAM>(&draw));
    const auto key=SendMessageW(owner,WM_MENUCHAR,MAKEWPARAM(L'X',MF_POPUP),reinterpret_cast<LPARAM>(sub));
    Check(key==MAKELRESULT(2,MNC_SELECT) || key==0);
    if (selection.replace) {
        const auto& example=*selection.replace;
        Check(MoveFileW(example.file.c_str(),example.saved.c_str()));
        Example::Create(example.file);
    }
    if (selection.destroy) DestroyWindow(owner);
    return selection.command;
}
} // namespace

// 保留实际外壳入口供上面的实窗测试调用。命令分派测试只替换弹出和读取按键两个边界。
#define ShowFileContextMenu TestFileContextMenu
#define TrackPopupMenuEx TestPopup
#define GetKeyState TestKey
#include "Services/FileContextMenu.cpp"
#undef GetKeyState
#undef TrackPopupMenuEx
#undef ShowFileContextMenu

namespace {
void NativeCommands(HWND owner,const fs::path& path) {
    // 通过本机外壳验证规范动词。只询问是否提供命令，不运行真实文件操作。
    lume::ShellItemMenu shell;
    Check(shell.Bind(owner,path.native()));
    std::unique_ptr<HMENU__,decltype(&DestroyMenu)> menu(CreatePopupMenu(),DestroyMenu);
    Check(menu && SUCCEEDED(shell.context->QueryContextMenu(menu.get(),0,1,0x7fff,CMF_ITEMMENU|CMF_CANRENAME)));
    bool rename{},copy{},cut{},remove{},properties{};
    for (int i=0;i<GetMenuItemCount(menu.get());++i) {
        const auto id=GetMenuItemID(menu.get(),i);
        if (!id || id>0x7fff) continue;
        rename|=lume::RenameCommand(shell.context.Get(),id-1);
        wchar_t verb[128]{};
        if (shell.context->GetCommandString(id-1,GCS_VERBW,nullptr,reinterpret_cast<char*>(verb),127)!=S_OK) continue;
        copy|=!lstrcmpiW(verb,L"copy");
        cut|=!lstrcmpiW(verb,L"cut");
        remove|=!lstrcmpiW(verb,L"delete");
        properties|=!lstrcmpiW(verb,L"properties");
    }
    std::printf("本机外壳命令：重命名 %d，复制 %d，剪切 %d，删除 %d，属性 %d。\n",rename,copy,cut,remove,properties);
    Check(rename && copy);
}

void Simulate(Example& example) {
    Window owner;
    auto choose=[&](Handler& handler,bool extended=false) {
        lume::FileIdentity identity;
        Check(identity.Read(example.file.native()));
        const auto result=lume::Choose(owner.handle,example.file.native(),identity,position,&handler,extended);
        Check(handler.refs==1 && !IsMenu(handler.root) && !IsMenu(handler.sub));
        DWORD_PTR data{};
        Check(!GetWindowSubclass(owner.handle,lume::MenuRelay::Relay,1,&data));
        return result;
    };
    for (int version:{2,3}) {
        Handler handler;
        handler.version=version;
        selection={.command=3,.control=true};
        Check(choose(handler,true)==Result::Invoked);
        Check(handler.messages==(version==3?4u:3u) && handler.calls==1 && handler.offset==2);
        Check(handler.owner==owner.handle && handler.location.x==position.x && handler.location.y==position.y);
        Check((handler.queryFlags&CMF_EXTENDEDVERBS) && (handler.queryFlags&CMF_CANRENAME));
        Check((handler.mask&CMIC_MASK_UNICODE) && (handler.mask&CMIC_MASK_PTINVOKE));
        Check((handler.mask&CMIC_MASK_CONTROL_DOWN) && !(handler.mask&CMIC_MASK_SHIFT_DOWN));
        selection={.command=1,.shift=true};
        Check(choose(handler)==Result::Invoked && handler.offset==0 && handler.calls==2);
        Check(!(handler.queryFlags&CMF_EXTENDEDVERBS) && (handler.mask&CMIC_MASK_SHIFT_DOWN));
    }
    Handler handler;
    handler.rename=true;
    for (bool legacy:{false,true}) {
        handler.legacy=legacy;
        Check(choose(handler)==Result::Rename && !handler.calls);
    }
    handler.rename=false;
    selection={.command=0};
    Check(choose(handler)==Result::Canceled && !handler.calls);
    selection={.command=4};
    Check(choose(handler)==Result::Failed && !handler.calls);
    selection={};
    handler.invocation=E_FAIL;
    Check(choose(handler)==Result::Failed && handler.calls==1);
    handler.invocation=HRESULT_FROM_WIN32(ERROR_CANCELLED);
    Check(choose(handler)==Result::Canceled && handler.calls==2);
    handler.invocation=COPYENGINE_E_USER_CANCELLED;
    Check(choose(handler)==Result::Canceled && handler.calls==3);
    selection={.replace=&example};
    Check(choose(handler)==Result::Failed && handler.calls==3);
    selection={.destroy=true};
    Check(choose(handler)==Result::Canceled && handler.calls==3);
}
void Test() {
    Example example;
    Window owner;
    Check(lume::ShowFileContextMenu(owner.handle,example.file.native(),position)==Result::Unavailable);
    Example::Create(example.file);
    Check(lume::ShowFileContextMenu(nullptr,example.file.native(),position)==Result::Unavailable);
    Check(lume::ShowFileContextMenu(owner.handle,L"relative.txt",position)==Result::Unavailable);
    Check(lume::ShowFileContextMenu(owner.handle,example.file.native()+L'\0'+L"other",position)==Result::Unavailable);
    Popup{}.Cancel(owner.handle,example.file);
    Popup{}.Cancel(owner.handle,example.folder);
    NativeCommands(owner.handle,example.file);
    NativeCommands(owner.handle,example.folder);
    Simulate(example);
}
} // namespace

int main() {
    const auto original=GetThreadDesktop(GetCurrentThreadId());
    const auto name=L"Lume.Test.FileMenu."+std::to_wstring(GetCurrentProcessId());
    const auto desktop=CreateDesktopW(name.c_str(),nullptr,nullptr,0,GENERIC_ALL,nullptr);
    if (!desktop) return 77;
    if (!SetThreadDesktop(desktop)) {CloseDesktop(desktop);return 77;}
    int code=0;
    if (FAILED(OleInitialize(nullptr))) code=2;
    else {
        try {Test();}
        catch (const std::exception& e) {std::fprintf(stderr,"%s\n",e.what());code=1;}
        OleUninitialize();
    }
    SetThreadDesktop(original);
    CloseDesktop(desktop);
    if (!code) std::puts("文件与文件夹原生菜单、子菜单消息、命令分派和取消清理测试通过。");
    return code;
}
