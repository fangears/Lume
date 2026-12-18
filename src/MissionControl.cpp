#include "MissionControl.h"
#include "DockGlass.h"
#include "GlassMaterial.h"
#include "Services/Dpi.h"
#include <windowsx.h>
#include <algorithm>

namespace lume {
namespace {
constexpr wchar_t hostClass[]=L"Lume.Mission";
using L=MissionLayout;
RECT raw(Box b) {return {b.x,b.y,b.right(),b.bottom()};}
RECT frameOf(const WindowItem& item) {
    RECT frame{};
    if (!IsIconic(item.handle)) {
        if (FAILED(DwmGetWindowAttribute(item.handle,DWMWA_EXTENDED_FRAME_BOUNDS,&frame,sizeof(frame))))
            GetWindowRect(item.handle,&frame);
    } else {
        WINDOWPLACEMENT place{sizeof(place)};
        if (GetWindowPlacement(item.handle,&place)) frame=place.rcNormalPosition;
    }
    return frame;
}
SIZE dimensions(RECT r) {
    if (r.right<=r.left || r.bottom<=r.top || r.left<-1000000 || r.top<-1000000 ||
        r.right>1000000 || r.bottom>1000000) return {800,500};
    return {r.right-r.left,r.bottom-r.top};
}
}

bool MissionControl::Choice::Valid() const {
    DWORD actual{};
    return window && pid && thread && GetWindowThreadProcessId(window,&actual)==thread && pid==actual &&
           IsWindowVisible(window);
}

struct MissionControl::Session {
    struct Preview {
        HTHUMBNAIL thumb{};
        int source{};
        RECT from{};
        bool iconic{};
        void Clear() {
            if (thumb) DwmUnregisterThumbnail(thumb);
            thumb=nullptr;
        }
    };
    struct Screen {
        Session& session;
        HWND window{};
        HMONITOR monitor{};
        RECT bounds{};
        int dpi{},wheel{},pressed{L::Empty};
        bool tracking{};
        MissionView view;
        std::vector<Preview> previews;

        explicit Screen(Session& owner):session(owner) {}
        ~Screen() {
            Clear();
            if (window) DestroyWindow(window);
        }
        void Clear() {
            for (auto& p:previews) p.Clear();
            previews.clear();
            view.cards.clear();
        }
        bool Create(HMONITOR display,const DockPalette& palette);
        void Arrange(int page,int keepSource=-1);
        void Page(int delta);
        void Update(double progress);
        void Highlight(int hit);
        void Invoke(int hit);
        void Key(UINT key);
        static LRESULT CALLBACK Procedure(HWND,UINT,WPARAM,LPARAM);
        LRESULT Dispatch(HWND,UINT,WPARAM,LPARAM);
    };
    HWND owner{};
    UINT_PTR generation{};
    MissionScope scope{};
    std::vector<WindowItem> items;
    std::vector<Choice> identities;
    WindowItem front;
    Choice before,choice;
    HMONITOR primary{};
    FontCache fonts;
    std::vector<std::unique_ptr<Screen>> screens;
    Screen* focused{};
    Motion spread;
    bool ready{},finished{};

    ~Session() {ready=false;screens.clear();}
    bool Owns(HWND h) const {
        return h && std::ranges::any_of(screens,[&](const auto& s){return s->window==h;});
    }
    void Finish(int index=-1,bool restore=true) {
        if (!ready || finished) return;
        if (index>=0) {
            if (size_t(index)>=identities.size() || !identities[index].Valid()) {Prune();return;}
            choice=identities[index];
            choice.selected=true;
        } else if (restore) choice=before;
        else choice={};
        finished=PostMessageW(owner,missionDone,generation,0)!=FALSE;
    }
    void Arrange(bool animate) {
        spread.duration=0;
        focused=nullptr;
        for (auto& s:screens) {
            s->Arrange(0);
            if (s->view.cards.empty()) continue;
            if (!focused || s->monitor==front.monitor) focused=s.get();
        }
        if (focused) focused->view.selected=0;
        const bool moving=animate && items.size()<=18 && focused;
        for (auto& s:screens) {
            s->Update(moving?0.:1.);
            InvalidateRect(s->window,nullptr,FALSE);
        }
        if (moving) spread.Begin(0.,1.,L::duration);
    }
    void Settle() {
        if (!spread.duration) return;
        spread.duration=0;
        for (auto& s:screens) s->Update(1.);
    }
    void Prune() {
        std::vector<HMONITOR> changed;
        for (size_t i=0;i<items.size();++i) if (items[i].handle && !identities[i].Valid()) {
            if (scope==MissionScope::All || (front.handle && SameApp(items[i],front)))
                changed.push_back(items[i].monitor?items[i].monitor:primary);
            items[i].handle=nullptr;
        }
        if (changed.empty()) return;
        Settle();
        // 只重建受影响屏幕的缩略图。按原始快照中的窗口身份追踪选择，避免回车选错。
        for (auto& s:screens) {
            if (std::ranges::find(changed,s->monitor)==changed.end()) continue;
            const auto index=s->view.selected;
            const int keep=size_t(index)<s->previews.size()?s->previews[index].source:-1;
            s->Arrange(s->view.layout.page,keep);
            s->Update(1.);
            InvalidateRect(s->window,nullptr,FALSE);
        }
        if (focused && focused->previews.empty()) {
            focused=nullptr;
            for (auto& s:screens) if (!s->previews.empty()) {s->Highlight(0);break;}
        }
    }
    void Focus(Screen& screen) {
        if (focused==&screen) return;
        if (focused) {
            focused->view.selected=-1;
            InvalidateRect(focused->window,nullptr,FALSE);
        }
        focused=&screen;
    }
    void Step(int delta);
};

bool MissionControl::Session::Screen::Create(HMONITOR display,const DockPalette& palette) {
    MONITORINFO info{sizeof(info)};
    if (!GetMonitorInfoW(display,&info)) return false;
    monitor=display;
    bounds=info.rcMonitor;
    const int w=bounds.right-bounds.left,h=bounds.bottom-bounds.top;
    if (w<160 || h<120) return false;
    window=CreateWindowExW(WS_EX_TOPMOST|WS_EX_TOOLWINDOW,hostClass,L"调度中心",WS_POPUP,
        bounds.left,bounds.top,w,h,nullptr,nullptr,GetModuleHandleW(nullptr),this);
    if (!window) return false;
    dpi=int(lume::dpi::Window(window));
    const auto* band=glass::find(palette.bands,{bounds.left,bounds.top});
    view.Backdrop(bounds,band,palette.transparent);
    return true;
}

void MissionControl::Session::Screen::Arrange(int page,int keepSource) {
    // 在按住期间关闭源窗口或切换页面，松手不能误选重排后的其他窗口或退出。
    if (GetCapture()==window) ReleaseCapture();
    Clear();
    pressed=L::Empty;
    view.scope=session.scope;
    view.hasCurrent=session.front.handle!=nullptr;
    view.hot=L::Empty;
    view.selected=-1;
    const auto list=L::Members(session.items,session.scope,view.hasCurrent?&session.front:nullptr,monitor,session.primary);
    const int w=bounds.right-bounds.left,h=bounds.bottom-bounds.top;
    std::vector<SIZE> sizes(list.size(),SIZE{800,500});
    auto& l=view.layout;
    if (keepSource>=0 && !list.empty() && l.capacity>0) {
        // 窗口关闭后，优先选中原窗口，其次选后一个，末尾则退到最后一张。
        const auto it=std::ranges::lower_bound(list,keepSource);
        const int at=std::min(int(it-list.begin()),int(list.size())-1);
        page=at/l.capacity;
        view.selected=at%l.capacity;
    }
    l=L::Arrange(w,h,dpi,sizes,page);
    previews.resize(l.slots.size());
    view.cards.resize(previews.size());
    // 只注册当前页。在后面的窗口先注册，使前台窗口在展开过程中仍然位于上层。
    for (int i=int(previews.size())-1;i>=0;--i) {
        auto& p=previews[i];
        p.source=list[l.first+i];
        const auto& app=session.items[p.source];
        view.cards[i].item=&app;
        if (!session.identities[p.source].Valid()) continue;
        auto& size=sizes[l.first+i];
        p.iconic=IsIconic(app.handle)!=FALSE;
        p.from=frameOf(app);
        size=dimensions(p.from);
        OffsetRect(&p.from,-bounds.left,-bounds.top);
        DWORD affinity{};
        if (GetWindowDisplayAffinity(app.handle,&affinity) && affinity!=WDA_NONE) continue;
        SIZE live{};
        if (FAILED(DwmRegisterThumbnail(window,app.handle,&p.thumb))) {p.thumb=nullptr;continue;}
        if (FAILED(DwmQueryThumbnailSourceSize(p.thumb,&live)) || live.cx<=1 || live.cy<=1) {p.Clear();continue;}
        size=live;
        view.cards[i].live=true;
    }
    l=L::Arrange(w,h,dpi,sizes,page);
    for (int i=0;i<int(previews.size());++i) {
        auto& p=previews[i];
        RECT visible{},client{0,0,w,h};
        if (p.iconic || !IntersectRect(&visible,&client,&p.from)) {
            p.from={};
            p.iconic=true;
        }
    }
}

void MissionControl::Session::Screen::Update(double progress) {
    const bool wasMoving=view.moving;
    view.moving=progress<1.;
    for (size_t i=0;i<previews.size();++i) {
        auto& p=previews[i];
        if (!p.thumb) continue;
        const auto to=view.layout.slots[i].Position(p.from,view.layout.height,progress);
        DWM_THUMBNAIL_PROPERTIES props{};
        props.dwFlags=DWM_TNP_RECTDESTINATION|DWM_TNP_VISIBLE|DWM_TNP_OPACITY;
        props.rcDestination=to;
        props.fVisible=TRUE;
        props.opacity=BYTE(std::lround(255*(p.iconic?progress:1.)));
        if (FAILED(DwmUpdateThumbnailProperties(p.thumb,&props))) {
            p.Clear();
            view.cards[i].live=false;
            InvalidateRect(window,nullptr,FALSE);
        }
    }
    if (wasMoving && !view.moving) InvalidateRect(window,nullptr,FALSE);
}

void MissionControl::Session::Screen::Page(int delta) {
    auto& l=view.layout;
    if (l.pages<2) return;
    session.Focus(*this);
    Arrange((l.page+delta+l.pages)%l.pages);
    Update(1.);
    if (!previews.empty()) view.selected=delta<0?int(previews.size())-1:0;
    InvalidateRect(window,nullptr,FALSE);
}

void MissionControl::Session::Screen::Highlight(int hit) {
    if (hit==view.hot && (hit<0 || hit==view.selected)) return;
    const auto& l=view.layout;
    auto dirty=[&](int n) {
        if (n==L::Empty) return;
        RECT r{};
        if (n>=0) {
            const auto& slot=l.slots[n];
            const auto label=raw(slot.label),image=raw(slot.image);
            UnionRect(&r,&label,&image);
        } else r=raw(n==L::Close?l.close:n==L::Previous?l.previous:n==L::Next?l.next:n==L::Current?l.current:l.all);
        InflateRect(&r,MulDiv(10,l.dpi,96),MulDiv(10,l.dpi,96));
        InvalidateRect(window,&r,FALSE);
    };
    dirty(view.hot);
    if (hit>=0) {
        session.Focus(*this);
        dirty(view.selected);
        view.selected=hit;
    }
    view.hot=hit;
    dirty(hit);
}

void MissionControl::Session::Screen::Invoke(int hit) {
    if (hit==L::Current || hit==L::All) {
        const auto requested=hit==L::Current?MissionScope::Current:MissionScope::All;
        if (requested!=session.scope && (hit==L::All || view.hasCurrent)) {
            session.scope=requested;
            session.Arrange(false);
        }
    } else if (hit==L::Previous || hit==L::Next) Page(hit==L::Previous?-1:1);
    else if (hit<0) session.Finish();
    else if (size_t(hit)<previews.size()) session.Finish(previews[hit].source);
}

void MissionControl::Session::Step(int delta) {
    if (!focused) return;
    auto& l=focused->view.layout;
    int next=focused->view.selected+delta;
    if (next>=0 && next<int(l.slots.size())) {focused->Highlight(next);return;}
    if (l.page+delta>=0 && l.page+delta<l.pages) {focused->Page(delta);return;}
    const int n=int(screens.size());
    int i=int(std::ranges::find_if(screens,[&](auto& s){return s.get()==focused;})-screens.begin());
    for (int j=0;j<n;++j) {
        i=(i+delta+n)%n;
        auto& screen=*screens[i];
        if (screen.previews.empty()) continue;
        const int last=screen.view.layout.pages-1;
        const int desired=delta<0?last:0;
        if (screen.view.layout.page!=desired) {
            screen.Arrange(desired);
            screen.Update(1.);
            InvalidateRect(screen.window,nullptr,FALSE);
        }
        screen.Highlight(delta>0?0:int(screen.previews.size())-1);
        break;
    }
}

void MissionControl::Session::Screen::Key(UINT key) {
    auto* s=session.focused?session.focused:this;
    switch (key) {
    case VK_ESCAPE: session.Finish();break;
    case VK_TAB: session.Step((GetKeyState(VK_SHIFT)&0x8000)?-1:1);break;
    case VK_RETURN: case VK_SPACE: if (s->view.selected>=0) s->Invoke(s->view.selected);break;
    case VK_PRIOR: case VK_NEXT: s->Page(key==VK_NEXT?1:-1);break;
    case VK_LEFT: case VK_RIGHT: case VK_UP: case VK_DOWN: case VK_HOME: case VK_END:
        s->Highlight(s->view.layout.Neighbor(s->view.selected,key));
        break;
    }
}

LRESULT CALLBACK MissionControl::Session::Screen::Procedure(HWND window,UINT msg,WPARAM w,LPARAM l) {
    auto* s=reinterpret_cast<Screen*>(GetWindowLongPtrW(window,GWLP_USERDATA));
    if (msg==WM_NCCREATE) {
        s=static_cast<Screen*>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams);
        SetWindowLongPtrW(window,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(s));
    }
    const LRESULT result=(s && s->session.ready)
        ? s->Dispatch(window,msg,w,l)
        : DefWindowProcW(window,msg,w,l);
    if (msg==WM_NCDESTROY) SetWindowLongPtrW(window,GWLP_USERDATA,0);
    return result;
}

LRESULT MissionControl::Session::Screen::Dispatch(HWND h,UINT msg,WPARAM w,LPARAM l) {
    const auto hit=[&]{return view.layout.Hit({GET_X_LPARAM(l),GET_Y_LPARAM(l)});};
    switch (msg) {
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        const auto dc=BeginPaint(h,&ps);
        view.Paint(dc,session.fonts,ps.rcPaint);
        EndPaint(h,&ps);
        return 0;
    }
    case WM_MOUSEMOVE:
        if (!tracking) {
            TRACKMOUSEEVENT t{sizeof(t),TME_LEAVE,h,0};
            tracking=TrackMouseEvent(&t)!=FALSE;
        }
        Highlight(hit());
        SetCursor(LoadCursorW(nullptr,view.hot==L::Empty?IDC_ARROW:IDC_HAND));
        return 0;
    case WM_SETCURSOR:
        if (LOWORD(l)==HTCLIENT) {
            SetCursor(LoadCursorW(nullptr,view.hot==L::Empty?IDC_ARROW:IDC_HAND));
            return TRUE;
        }
        break;
    case WM_MOUSELEAVE: tracking=false;Highlight(L::Empty);return 0;
    case WM_MOUSEWHEEL:
        session.Settle();
        wheel+=GET_WHEEL_DELTA_WPARAM(w);
        if (std::abs(wheel)>=WHEEL_DELTA) {Page(wheel>0?-1:1);wheel%=WHEEL_DELTA;}
        return 0;
    case WM_LBUTTONDOWN: session.Settle();pressed=hit();SetCapture(h);return 0;
    case WM_LBUTTONUP: {
        if (GetCapture()!=h) return 0;
        const auto old=pressed;
        ReleaseCapture();
        if (old==hit()) Invoke(old);
        return 0;
    }
    case WM_CAPTURECHANGED: pressed=L::Empty;return 0;
    case WM_KEYDOWN: session.Settle();Key(UINT(w));return 0;
    case WM_RBUTTONUP: case WM_CLOSE: session.Finish();return 0;
    case WM_ACTIVATE:
        if (LOWORD(w)==WA_INACTIVE && !session.Owns(reinterpret_cast<HWND>(l))) session.Finish(-1,false);
        break;
    case WM_DISPLAYCHANGE: case WM_DPICHANGED: session.Finish(-1,false);return 0;
    }
    return DefWindowProcW(h,msg,w,l);
}

MissionControl::MissionControl()=default;
MissionControl::~MissionControl()=default;

bool MissionControl::Show(HWND owner,const Model& model,const DockPalette& palette,MissionScope scope,bool animate) {
    if (!owner || Active() || model.displays.empty()) return false;
    WNDCLASSW cls{};
    cls.hInstance=GetModuleHandleW(nullptr);
    cls.hCursor=LoadCursorW(nullptr,IDC_ARROW);
    cls.lpszClassName=hostClass;
    cls.lpfnWndProc=Session::Screen::Procedure;
    if (!RegisterClassW(&cls) && GetLastError()!=ERROR_CLASS_ALREADY_EXISTS) return false;
    auto session=std::make_unique<Session>();
    auto& s=*session;
    s.owner=owner;
    s.generation=++generation_;
    s.scope=scope;
    s.primary=model.displays.front();
    s.before.window=GetForegroundWindow();
    s.before.thread=GetWindowThreadProcessId(s.before.window,&s.before.pid);
    // 主界面在预览期间冻结窗口快照，图标继续由窗口服务持有。
    s.items=model.windows;
    for (auto& item:s.items) {
        auto& target=s.identities.emplace_back();
        target.window=item.handle;
        target.pid=item.processId;
        target.thread=GetWindowThreadProcessId(item.handle,nullptr);
        if (!target.Valid()) {item.handle=nullptr;continue;}
        if (item.isActive && !item.isMinimized) s.front=item;
    }
    for (auto monitor:model.displays) {
        auto screen=std::make_unique<Session::Screen>(s);
        if (!screen->Create(monitor,palette)) return false;
        s.screens.push_back(std::move(screen));
    }
    s.Arrange(animate);
    s.ready=true;
    session_=std::move(session);
    for (const auto& screen:s.screens) {
        const auto h=screen->window;
        if (!SetWindowPos(h,HWND_TOPMOST,0,0,0,0,SWP_NOACTIVATE|SWP_NOSIZE|SWP_NOMOVE|SWP_SHOWWINDOW)) {
            Close();
            return false;
        }
        UpdateWindow(h);
    }
    const HWND focus=(s.focused?s.focused:s.screens.front().get())->window;
    if (!SetForegroundWindow(focus)) {
        // 系统拒绝焦点时不能用全屏预览层遮住还在接收键盘输入的外部窗口。
        const auto foreground=GetForegroundWindow();
        if (foreground && !s.Owns(foreground)) {Close();return false;}
    }
    if (s.spread.duration) s.spread.began=Clock::now();
    return true;
}

bool MissionControl::Moving() const {return Active() && session_->spread.duration!=0;}
MissionScope MissionControl::Scope() const {return Active()?session_->scope:MissionScope::All;}
void MissionControl::SetScope(MissionScope scope) {
    if (Active() && scope!=session_->scope) {
        session_->scope=scope;
        session_->Arrange(false);
    }
}
void MissionControl::CheckSources() {
    if (Active()) session_->Prune();
}
void MissionControl::Tick(Clock::time_point now) {
    if (!Moving()) return;
    auto& motion=session_->spread;
    const auto progress=motion.Value(now);
    for (auto& s:session_->screens) s->Update(progress);
    if (motion.Progress(now)>=1.) motion.duration=0;
}
bool MissionControl::Pending(WPARAM token) const {
    return Active() && token==session_->generation && session_->finished;
}
MissionControl::Choice MissionControl::Close(bool restore) {
    if (!Active()) return {};
    auto& s=*session_;
    auto result=restore?s.before:s.choice;
    if (!result.selected && !s.Owns(GetForegroundWindow())) result={};
    s.ready=false;
    session_.reset();
    return result;
}

} // namespace lume
