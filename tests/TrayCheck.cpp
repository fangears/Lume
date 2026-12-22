#include "src/App.h"
#include "Services/ShellOwnership.h"

#include <objbase.h>
#include <shellapi.h>
#include <algorithm>
#include <array>
#include <cstdio>
#include <cwchar>
#include <string>
#include <thread>

namespace lume {
// 隐藏的测试顶栏只放入刚刚核验的自建图标。通过产品的按下、抬起与手势分发路径提交操作。
struct PanelTest {
    App app;
    TrayService& Service() {return app.trayService_;}
    bool Gesture(const TrayItem& item,TrayGesture gesture) {
        auto& bar=app.bar_;
        if (!bar.hwnd) {
            if (!app.Create(bar,L"Lume.TrayCheck.PrivateBar",L"")) return false;
            app.dpi_=96;
            app.model_.trayItems={item};
            bar.layout=app.model_.MenuBar();
        }
        const auto entry=std::ranges::find(bar.layout.buttons,Action::Tray,&Button::action);
        if (entry==bar.layout.buttons.end() || entry->index!=0 || item.id!=app.model_.trayItems.front().id) return false;
        const auto r=entry->box;
        const auto pos=MAKELPARAM(r.x+r.w/2,r.y+r.h/2);
        const bool right=gesture==TrayGesture::Context;
        const auto down=right?WM_RBUTTONDOWN:gesture==TrayGesture::DoubleClick?WM_LBUTTONDBLCLK:WM_LBUTTONDOWN;
        const auto& counter=right?app.trayContexts_:gesture==TrayGesture::DoubleClick?app.trayDoubles_:app.trayClicks_;
        const auto prior=counter;
        app.Dispatch(bar,down,right?MK_RBUTTON:MK_LBUTTON,pos);
        app.Dispatch(bar,right?WM_RBUTTONUP:WM_LBUTTONUP,0,pos);
        return counter==prior+1 && !app.trayMisses_ && !app.shell_.Peeking() && !IsWindowVisible(bar.hwnd);
    }
};
} // namespace lume

namespace {
using namespace lume;

// 仅用于手工运行的端到端自检。子进程只注册自己的临时图标，不展开折叠面板。
// 父进程必须同时核对随机窗口类、子进程、图标编号、程序路径和唯一提示。
constexpr UINT callbackMessage=WM_APP+97,iconNumber=0x5a11,changed=WM_APP+98;
constexpr int skipped=77;
constexpr UINT replaceIcon=WM_APP+99;
enum class Scenario : unsigned { Normal, GuidIcon, Ignore, Late, Replaced, Quit };
constexpr GUID testGuid{0x7426e8a2,0xff39,0x40cc,{0x8e,0x7b,0xe5,0x57,0x8d,0x75,0x94,0x12}};
std::wstring className(Scenario scenario,const std::wstring& token) {
    if (scenario==Scenario::GuidIcon) return L"OwlElectron_NotifyIconHostWindow";
    return L"Lume.TrayCheck.Icon."+token;
}
enum Signal { Ready, Primary, Context, Twice, Finish, SignalCount };
struct Events {
    std::array<HANDLE,SignalCount> value{};
    ~Events() { for (auto h:value) if (h) CloseHandle(h); }
    bool Open(const std::wstring& token,bool create) {
        for (size_t i=0;i<value.size();++i) {
            const auto key=L"Local\\Lume.TrayCheck."+token+L"."+std::to_wstring(i);
            value[i]=create ? CreateEventW(nullptr,FALSE,FALSE,key.c_str()) :
                OpenEventW(i==Finish?SYNCHRONIZE:EVENT_MODIFY_STATE,FALSE,key.c_str());
            if (!value[i] || (create && GetLastError()==ERROR_ALREADY_EXISTS)) return false;
        }
        return true;
    }
};

// 在测试应用自己的线程及独立桌面上展开原生菜单，不切到用户桌面，不移动指针。
// 只在真实菜单窗口可见且项目落在该窗口内时记一次成功。
struct TestMenu {
    HMENU menu{};
    bool visible{};
    unsigned ticks{};
    static void CALLBACK Observe(HWND host,UINT,UINT_PTR,DWORD) {
        auto& test=*reinterpret_cast<TestMenu*>(GetWindowLongPtrW(host,GWLP_USERDATA));
        HWND popup{};
        while ((popup=FindWindowExW(nullptr,popup,L"#32768",nullptr))) {
            RECT frame{},item{};
            if (GetWindowThreadProcessId(popup,nullptr)==GetCurrentThreadId() && IsWindowVisible(popup) &&
                GetWindowRect(popup,&frame) && GetMenuItemRect(nullptr,test.menu,0,&item) &&
                !IsRectEmpty(&item) && PtInRect(&frame,{(item.left+item.right)/2,(item.top+item.bottom)/2})) {
                test.visible=true;
                break;
            }
        }
        if (test.visible || ++test.ticks>=12) EndMenu();
    }
    void Show() {
        const auto previous=GetThreadDesktop(GetCurrentThreadId());
        const auto name=L"Lume.Menu.Test."+std::to_wstring(GetCurrentProcessId());
        const auto desktop=CreateDesktopW(name.c_str(),nullptr,nullptr,0,GENERIC_ALL,nullptr);
        if (!desktop) return;
        if (SetThreadDesktop(desktop)) {
            const auto host=CreateWindowExW(WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE,L"STATIC",L"",WS_POPUP,
                0,0,1,1,nullptr,nullptr,nullptr,nullptr);
            menu=CreatePopupMenu();
            if (host && menu && AppendMenuW(menu,MF_STRING,71,L"临时自检") && GetMenuItemID(menu,0)==71) {
                SetWindowLongPtrW(host,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(this));
                if (SetTimer(host,1,20,Observe)) {
                    TrackPopupMenuEx(menu,TPM_NONOTIFY|TPM_RETURNCMD|TPM_NOANIMATION,300,40,host,nullptr);
                    KillTimer(host,1);
                }
            }
            if (menu) DestroyMenu(menu);
            if (host) DestroyWindow(host);
            SetThreadDesktop(previous);
        }
        CloseDesktop(desktop);
    }
};

struct Probe {
    Events events;
    Scenario scenario{};
    NOTIFYICONDATAW icon{sizeof(icon)};
    const UINT created=RegisterWindowMessageW(L"TaskbarCreated");
    bool Register() {
        if (!Shell_NotifyIconW(NIM_ADD,&icon)) return false;
        icon.uVersion=version;
        return !version || Shell_NotifyIconW(NIM_SETVERSION,&icon);
    }
    UINT version{},downs{},ups{},right{},menus{},doubleClicks{},selections{};
    static LRESULT CALLBACK Window(HWND window,UINT msg,WPARAM w,LPARAM l) {
        if (msg==WM_NCCREATE) {
            auto init=reinterpret_cast<CREATESTRUCTW*>(l);
            SetWindowLongPtrW(window,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(init->lpCreateParams));
        }
        auto* self=reinterpret_cast<Probe*>(GetWindowLongPtrW(window,GWLP_USERDATA));
        if (self && self->created && msg==self->created) {
            if (self->scenario==Scenario::Ignore) return 0;
            if (self->scenario==Scenario::Late) { Sleep(180);return 0; }
            if (self->scenario==Scenario::GuidIcon && !Shell_NotifyIconW(NIM_DELETE,&self->icon)) return 0;
            return self->Register();
        }
        if (self && msg==replaceIcon && self->scenario==Scenario::Replaced) {
            if (!Shell_NotifyIconW(NIM_DELETE,&self->icon)) return 0;
            ++self->icon.uID;
            return self->Register();
        }
        if (msg!=callbackMessage || !self) return DefWindowProcW(window,msg,w,l);
        if ((self->version==NOTIFYICON_VERSION_4?HIWORD(l):w)!=self->icon.uID) return 0;
        const UINT event=LOWORD(l);
        switch (event) {
            case WM_LBUTTONDOWN: ++self->downs; break;
            case WM_LBUTTONUP: ++self->ups;SetEvent(self->events.value[Primary]);break;
            case WM_LBUTTONDBLCLK: ++self->doubleClicks;SetEvent(self->events.value[Twice]);break;
            case WM_RBUTTONUP: ++self->right;break;
            case NIN_SELECT: case NIN_KEYSELECT: ++self->selections;break;
        }
        if ((self->version && event==WM_CONTEXTMENU) || (!self->version && event==WM_RBUTTONUP)) {
            TestMenu menu;
            std::thread(&TestMenu::Show,&menu).join();
            if (menu.visible) {
                ++self->menus;
                SetEvent(self->events.value[Context]);
            }
        }
        return 0;
    }

    int Run(UINT wanted,Scenario check,const std::wstring& token,const std::wstring& label) {
        if (!events.Open(token,false)) return 1;
        version=wanted;
        scenario=check;
        const auto cls=className(scenario,token);
        WNDCLASSW wc{};
        wc.lpfnWndProc=Window;
        wc.hInstance=GetModuleHandleW(nullptr);
        wc.lpszClassName=cls.c_str();
        if (!RegisterClassW(&wc)) return 2;
        const auto parent=scenario==Scenario::GuidIcon?nullptr:HWND_MESSAGE;
        const auto window=CreateWindowExW(WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE,wc.lpszClassName,token.c_str(),WS_POPUP,0,0,0,0,
                                          parent,nullptr,wc.hInstance,this);
        if (!window) return 3;
        icon.hWnd=window;
        icon.uID=iconNumber;
        icon.uFlags=NIF_ICON|NIF_TIP|NIF_MESSAGE|NIF_SHOWTIP;
        if (scenario==Scenario::GuidIcon) {icon.uFlags|=NIF_GUID;icon.guidItem=testGuid;}
        icon.hIcon=LoadIconW(nullptr,IDI_APPLICATION);
        icon.uCallbackMessage=callbackMessage;
        wcscpy_s(icon.szTip,label.c_str());
        const bool ready=Register();
        if (ready) {
            SetEvent(events.value[Ready]);
            const auto end=GetTickCount64()+18000;
            for (;;) {
                const auto now=GetTickCount64();
                if (now>=end || MsgWaitForMultipleObjectsEx(1,&events.value[Finish],static_cast<DWORD>(end-now),
                    QS_ALLINPUT,MWMO_INPUTAVAILABLE)!=WAIT_OBJECT_0+1) break;
                MSG msg{};
                while (PeekMessageW(&msg,nullptr,0,0,PM_REMOVE)) DispatchMessageW(&msg);
            }
        }
        const bool removed=Shell_NotifyIconW(NIM_DELETE,&icon)!=FALSE;
        DestroyWindow(window);
        UnregisterClassW(wc.lpszClassName,wc.hInstance);
        if (!ready || !removed) return 4;
        return static_cast<int>(0x5a000000u|(downs&15)|((ups&15)<<4)|((right&15)<<8)|
            ((menus&15)<<12)|((doubleClicks&15)<<16)|((selections&15)<<20));
    }
};

bool WaitSnapshot(HWND target,bool failed=false) {
    const auto end=GetTickCount64()+5000;
    for (;;) {
        MSG message{};
        if (PeekMessageW(&message,target,changed,changed,PM_REMOVE)) return failed?(message.wParam==1 && message.lParam==static_cast<LPARAM>(TrayGesture::DoubleClick)):message.wParam==0;
        const auto now=GetTickCount64();
        if (now>=end || MsgWaitForMultipleObjectsEx(0,nullptr,static_cast<DWORD>(end-now),
            QS_POSTMESSAGE,0)!=WAIT_OBJECT_0) return false;
    }
}

int Check(UINT version,const std::wstring& file,const std::wstring& label,HWND target,bool nativeDouble,Scenario scenario=Scenario::Normal) {
    GUID instance{};
    wchar_t token[40]{};
    if (FAILED(CoCreateGuid(&instance)) || !StringFromGUID2(instance,token,40)) return 10;
    Events events;
    if (!events.Open(token,true)) return 11;
    std::wstring command=L"\""+file+L"\" --probe "+std::to_wstring(version)+L" "+token+L" "+std::to_wstring(static_cast<unsigned>(scenario));
    STARTUPINFOW start{sizeof(start)};
    PROCESS_INFORMATION child{};
    if (!CreateProcessW(file.c_str(),command.data(),nullptr,nullptr,FALSE,CREATE_NO_WINDOW,nullptr,nullptr,&start,&child))
        return 12;
    CloseHandle(child.hThread);
    const auto cls=className(scenario,token);
    const bool negative=scenario>=Scenario::Ignore;
    PanelTest panel;
    auto& service=panel.Service();
    const auto exercise=[&] {
        if (WaitForSingleObject(events.value[Ready],5000)!=WAIT_OBJECT_0) return 13;
        const auto tray=FindWindowExW(scenario==Scenario::GuidIcon?nullptr:HWND_MESSAGE,nullptr,cls.c_str(),token);
        const auto ours=[&] {
            DWORD pid{};
            RECT area{};
            NOTIFYICONIDENTIFIER id{sizeof(id),tray,iconNumber};
            if (scenario==Scenario::GuidIcon) id.guidItem=testGuid;
            return tray && GetWindowThreadProcessId(tray,&pid) && pid==child.dwProcessId &&
                WaitForSingleObject(child.hProcess,0)==WAIT_TIMEOUT && Shell_NotifyIconGetRect(&id,&area)==S_OK &&
                !IsRectEmpty(&area);
        };
        if (!ours() || !service.Start(target,changed) || !WaitSnapshot(target)) return 14;
        const auto items=service.Snapshot();
        const auto it=std::ranges::find_if(items,[&](const auto& item){return item.IsCallback(tray);});
        if (it==items.end() || _wcsicmp(file.c_str(),it->exePath.c_str()) ||
            it->tooltip!=label || std::ranges::count(items,label,&TrayItem::tooltip)!=1) return 15;
        auto stale=*it;
        stale.tooltip+=L"已替换";
        if (service.Invoke(stale,TrayGesture::Click,{})) return 25;
        if (negative) {
            if (!it->CanRequest(TrayGesture::DoubleClick) || !ours()) return 26;
            if (scenario==Scenario::Replaced) {
                DWORD_PTR replaced{};
                if (!SendMessageTimeoutW(tray,replaceIcon,0,0,SMTO_ABORTIFHUNG,1500,&replaced) ||
                    !replaced || ours()) return 27;
            } else if (scenario==Scenario::Quit) {
                SetEvent(events.value[Finish]);
                if (WaitForSingleObject(child.hProcess,3000)!=WAIT_OBJECT_0 || ours()) return 28;
            }
            if (!service.Invoke(*it,TrayGesture::DoubleClick,{317,19}) || !WaitSnapshot(target,true)) return 29;
            return 0;
        }
        if (!it->Supports(TrayGesture::Click) || !it->Supports(TrayGesture::Context)) return skipped;
        const auto send=[&](TrayGesture gesture,Signal expected) {
            return ours() && panel.Gesture(*it,gesture) &&
                WaitForSingleObject(events.value[expected],2000)==WAIT_OBJECT_0;
        };
        if (nativeDouble) {
            // 两个操作在工作队列尚未处理第一个时连续提交，验证双击不被合并。
            if (!ours() || !panel.Gesture(*it,TrayGesture::Click) ||
                !panel.Gesture(*it,TrayGesture::DoubleClick)) return 16;
            if (WaitForSingleObject(events.value[Primary],2000)!=WAIT_OBJECT_0) return 17;
            if (WaitForSingleObject(events.value[Twice],2000)!=WAIT_OBJECT_0) return 18;
        } else {
            if (!send(TrayGesture::Click,Primary)) return 16;
            if (!send(TrayGesture::Click,Primary)) return 17;
        }
        Sleep(50);
        if (!send(TrayGesture::Context,Context)) return 20;
        return 0;
    };
    const int status=exercise();
    service.Stop();
    SetEvent(events.value[Finish]);
    DWORD code{};
    const bool stopped=WaitForSingleObject(child.hProcess,4000)==WAIT_OBJECT_0 && GetExitCodeProcess(child.hProcess,&code);
    CloseHandle(child.hProcess);
    if (!stopped || (code>>24)!=0x5a) return 21;
    const unsigned down=code&15,up=(code>>4)&15,right=(code>>8)&15,menu=(code>>12)&15;
    const unsigned dbl=(code>>16)&15,selections=(code>>20)&15;
    std::printf("case=%u version=%u down=%u up=%u right=%u ownMenus=%u double=%u selections=%u removed=1 status=%d\n",
                static_cast<unsigned>(scenario),version,down,up,right,menu,dbl,selections,status);
    if (status) return status;
    if (negative) return (down|up|right|menu|dbl|selections)?23:0;
    if (right!=1 || menu!=1 || dbl!=(nativeDouble?1u:0u)) return 22;
    return down==(nativeDouble?1u:2u) && up==2 && selections==(version?2u:0u) ? 0 : 24;
}
} // namespace

int wmain(int argc,wchar_t** argv) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    wchar_t name[1024]{};
    if (!GetModuleFileNameW(nullptr,name,1024)) return 30;
    const std::wstring file(name);
    auto label=file.substr(file.find_last_of(L'\\')+1);
    if (label.size()<5 || label.size()>125) return 31;
    label.resize(label.size()-4);
    if (argc==5 && !wcscmp(argv[1],L"--probe")) {
        GUID nonce{};
        if (wcslen(argv[3])!=38 || FAILED(CLSIDFromString(argv[3],&nonce))) return 32;
        for (UINT v:{0u,3u,4u})
            if (std::to_wstring(v)==argv[2]) for (unsigned c=0;c<=static_cast<unsigned>(Scenario::Quit);++c)
                if (std::to_wstring(c)==argv[4]) return Probe{}.Run(v,static_cast<Scenario>(c),argv[3],label);
    }
    const bool native=argc==2 && !wcscmp(argv[1],L"--native");
    const bool negative=argc==2 && !wcscmp(argv[1],L"--stale");
    if (argc!=1 && !native && !negative) return 33;
    const auto receiver=CreateWindowExW(0,L"STATIC",L"",0,0,0,0,0,HWND_MESSAGE,nullptr,nullptr,nullptr);
    if (!receiver) return 34;
    const auto taskbar=FindWindowW(L"Shell_TrayWnd",nullptr);
    const auto wasVisible=IsWindowVisible(taskbar);
    const bool wasHidden=shell::IsHidden(taskbar);
    int status{};
    if ((native || negative) && (!wasHidden || !GetPropW(taskbar,L"Lume.ShellVisibility.Owner.2"))) return skipped;
    if (negative) {
        for (auto s:{Scenario::Ignore,Scenario::Late,Scenario::Replaced,Scenario::Quit})
            if ((status=Check(4,file,label,receiver,true,s))!=0) break;
    } else {
        for (UINT v:{0u,3u,4u}) if ((status=Check(v,file,label,receiver,native))!=0) break;
        if (status==0 && native) status=Check(4,file,label,receiver,true,Scenario::GuidIcon);
    }
    DestroyWindow(receiver);
    if (taskbar!=FindWindowW(L"Shell_TrayWnd",nullptr) || wasVisible!=IsWindowVisible(taskbar) ||
        wasHidden!=shell::IsHidden(taskbar)) return 35;
    return status;
}
