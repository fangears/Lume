#include "BrowserTabs.h"
#include <objbase.h>
#include <oleacc.h>
#include <uiautomation.h>
#include <wrl/client.h>
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <string_view>

namespace lume::tabs {
using Microsoft::WRL::ComPtr;
using namespace std::chrono_literals;

bool Supported(const WindowItem& w) {
    const auto* file=w.exePath.c_str()+(w.exePath.find_last_of(L"\\/")+1);
    return !_wcsicmp(file,L"chrome.exe") || !_wcsicmp(file,L"msedge.exe");
}

void Cache::Retain(std::span<const WindowIdentity> live) {
    std::erase_if(entries_,[&](const Entry& e){return std::ranges::find(live,e.window)==live.end();});
    std::erase_if(strips_,[&](const Strip& s){return std::ranges::find(live,s.labels.window)==live.end();});
}
void Cache::Forget(WindowIdentity window) {
    std::erase_if(entries_,[&](const Entry& e){return e.window==window;});
    std::erase_if(strips_,[&](const Strip& s){return s.labels.window==window;});
}
void Cache::SaveStrip(const List& list,std::wstring_view caption,bool privateWindow) {
    std::erase_if(strips_,[&](const Strip& s){return s.labels.window==list.window;});
    if (caption.empty() || list.items.size()>512 || std::ranges::count(list.items,true,&Tab::selected)!=1) return;
    if (strips_.size()>=16) strips_.erase(strips_.begin());
    List labels{list.window};
    labels.items.reserve(list.items.size());
    for (const auto& tab:list.items) labels.items.push_back({tab.key,tab.title,tab.selected});
    strips_.push_back({std::move(labels),std::wstring(caption),privateWindow});
}
bool Cache::LoadStrip(List& list,std::wstring_view caption,bool privateWindow) const {
    if (!list.items.empty() || caption.empty()) return false;
    for (const auto& s:strips_) {
        if (s.labels.window!=list.window || s.privateWindow!=privateWindow || s.caption!=caption) continue;
        list=s.labels;
        return true;
    }
    return false;
}
void Cache::Remember(const List& list,std::shared_ptr<const Image> image) {
    const auto selected=std::ranges::find(list.items,true,&Tab::selected);
    if (!image || selected==list.items.end() || selected->key.empty() ||
        std::ranges::count(list.items,true,&Tab::selected)!=1) return;
    std::erase_if(entries_,[&](const Entry& e){return e.window==list.window && e.key==selected->key;});
    if (entries_.size()>=limit) entries_.erase(entries_.begin());
    entries_.push_back({list.window,selected->key,selected->title,std::move(image)});
}
void Cache::Apply(List& list) {
    if (list.items.empty()) return;
    std::erase_if(entries_,[&](const Entry& e) {
        if (list.window!=e.window) return false;
        const auto found=std::ranges::find(list.items,e.key,&Tab::key);
        if (found==list.items.end() || found->title!=e.title) return true;
        found->image=e.image;
        return false;
    });
}

namespace {
using Element=IUIAutomationElement;
using Node=ComPtr<Element>;
using Pattern=IUIAutomationSelectionItemPattern;

struct Text {
    BSTR value{};
    ~Text(){SysFreeString(value);}
    std::wstring_view Get() const {return value?std::wstring_view(value,SysStringLen(value)):std::wstring_view{};}
};

std::wstring titleOf(Element* item,bool cached=false) {
    Text name;
    if ((!cached || FAILED(item->get_CachedName(&name.value))) && FAILED(item->get_CurrentName(&name.value))) return {};
    auto s=name.Get().substr(0,512);
    // 浏览器会在后台标签的辅助名称后面附加实时内存用量。
    for (const auto suffix:{L" - 内存用量",L" - 内存使用量",L" - 記憶體用量",L" - Memory usage",L" - Memory Usage"})
        if (const auto i=s.rfind(suffix);i!=s.npos) s=s.substr(0,i);
    return std::wstring(s);
}
bool privateMode(std::wstring_view text) {
    for (const auto token:{L"无痕",L"無痕",L"隐身",L"隱私",L"访客",L"訪客",L"隐私浏览",L"私密浏览",
                            L"Incognito",L"incognito",L"InPrivate",L"Guest",L"Inkognito",L"Privada",L"privée",
                            L"Gast",L"Invité",L"Invitado",L"Visitante",L"Ospite",L"Gość",L"Misafir",L"Gizli",
                            L"Anônima",L"Anónima",L"Navegación privada",L"Navigation privée",
                            L"シークレット",L"ゲスト",L"시크릿",L"게스트",L"инкогнито",L"Инкогнито",L"Гость"})
        if (text.find(token)!=text.npos) return true;
    return false;
}
// 窗口标题开头来自当前网页，不能把网页内容里的“Guest/无痕”误判成隐私窗口；仅检查浏览器后缀。
bool privateCaption(std::wstring_view caption) {
    const auto sep=caption.rfind(L" - ");
    if (sep==caption.npos) return false;
    auto tail=caption.substr(sep+3);
    if (privateMode(tail)) return true;
    const auto prev=caption.rfind(L" - ",sep?sep-1:0);
    if (prev!=caption.npos) {
        const auto mid=caption.substr(prev+3,sep-prev-3);
        if (privateMode(mid)) return true;
    }
    return false;
}
Key runtimeId(Element* tab,bool cached=false) {
    if (cached) {
        VARIANT value{};
        if (SUCCEEDED(tab->GetCachedPropertyValue(UIA_RuntimeIdPropertyId,&value))) {
            Key key;
            if (value.vt==(VT_ARRAY|VT_I4) && value.parray && value.parray->cDims==1 &&
                value.parray->cbElements==sizeof(int) && value.parray->rgsabound[0].cElements>=2 &&
                value.parray->rgsabound[0].cElements<=64) {
                const int count=value.parray->rgsabound[0].cElements;
                int* data{};
                if (SUCCEEDED(SafeArrayAccessData(value.parray,reinterpret_cast<void**>(&data)))) {
                    key.assign(data,data+count);
                    SafeArrayUnaccessData(value.parray);
                }
            }
            VariantClear(&value);
            if (!key.empty()) return key;
        }
    }
    SAFEARRAY* id{};
    if (FAILED(tab->GetRuntimeId(&id)) || !id) return {};
    std::unique_ptr<SAFEARRAY,decltype(&SafeArrayDestroy)> cleanup(id,SafeArrayDestroy);
    if (id->cDims!=1 || id->cbElements!=sizeof(int) || id->rgsabound[0].cElements>64) return {};
    const int count=id->rgsabound[0].cElements;
    int* data{};
    Key key(count);
    if (count<2 || FAILED(SafeArrayAccessData(id,reinterpret_cast<void**>(&data)))) return {};
    std::copy_n(data,count,key.begin());
    SafeArrayUnaccessData(id);
    return key;
}

bool available(WindowIdentity id) {
    wchar_t cls[64]{};
    return id.Live() && IsWindowVisible(id.handle) && !IsHungAppWindow(id.handle) &&
           GetClassNameW(id.handle,cls,64) && !wcscmp(cls,L"Chrome_WidgetWin_1");
}
bool previewAllowed(WindowIdentity id) {
    DWORD affinity{};
    return available(id) && GetWindowDisplayAffinity(id.handle,&affinity) && affinity==WDA_NONE;
}

struct View {
    List list;
    bool privateWindow{},profileButton{},edgeStrip{};
    std::wstring caption;
    ComPtr<Pattern> selected;
    ComPtr<Pattern> requested;
    Node target;
    bool CanRecord() const {return !privateWindow && profileButton && selected;}
};

class Reader {
    ComPtr<IUIAutomation> ui_;
    ComPtr<IUIAutomationCondition> all_;
    ComPtr<IUIAutomationCacheRequest> types_,tabProperties_;
    int count_{};
    bool Visit(Element* node,View& view,const Key* wanted,int depth,bool inTabs=false,const std::atomic_bool* cancel=nullptr) {
        if (depth>15 || count_>400 || (cancel && cancel->load()) || !available(view.list.window)) return false;
        ComPtr<IUIAutomationElementArray> children;
        bool cached=inTabs && tabProperties_;
        if (cached && FAILED(node->FindAllBuildCache(TreeScope_Children,all_.Get(),tabProperties_.Get(),&children)))
            cached=false;
        if (!cached && FAILED(node->FindAllBuildCache(TreeScope_Children,all_.Get(),types_.Get(),&children))) return false;
        if (!children) return false;
        int n{};
        if (FAILED(children->get_Length(&n)) || n>2048) return false;
        ++count_;
        for (int i=0;i<n;++i) {
            Node item;
            CONTROLTYPEID type{};
            int process{};
            Text name;
            if (FAILED(children->GetElement(i,&item)) || !item ||
                FAILED(item->get_CachedProcessId(&process)) || DWORD(process)!=view.list.window.process ||
                FAILED(item->get_CachedControlType(&type)) || type==UIA_DocumentControlTypeId) continue;
            item->get_CachedClassName(&name.value);
            const auto cls=name.Get();
            if (cls==L"EdgeTabStripRegionView") view.edgeStrip=true;
            if (type==UIA_ButtonControlTypeId && (cls==L"AvatarToolbarButton" ||
                cls==L"EdgeAvatarToolbarButton" || cls==L"ProfileToolbarButton")) {
                const auto label=titleOf(item.Get());
                view.profileButton=!label.empty();
                view.privateWindow|=privateMode(label);
            }
            if (type==UIA_TabItemControlTypeId && inTabs) {
                auto key=runtimeId(item.Get(),cached);
                ComPtr<Pattern> pattern;
                BOOL selected{};
                if (key.empty()) continue;
                const bool ready=cached &&
                    SUCCEEDED(item->GetCachedPatternAs(UIA_SelectionItemPatternId,IID_PPV_ARGS(&pattern))) &&
                    pattern && SUCCEEDED(pattern->get_CachedIsSelected(&selected));
                if (!ready && (FAILED(item->GetCurrentPatternAs(UIA_SelectionItemPatternId,IID_PPV_ARGS(&pattern))) ||
                    !pattern || FAILED(pattern->get_CurrentIsSelected(&selected)))) continue;
                if (selected) view.selected=pattern;
                if (wanted && key==*wanted) {
                    view.requested=pattern;
                    view.target=item;
                }
                auto title=titleOf(item.Get(),cached);
                if (title.empty()) title=L"未命名标签页";
                view.list.items.push_back({std::move(key),std::move(title),!!selected});
            } else if (type==UIA_TabControlTypeId || type==UIA_GroupControlTypeId ||
                       type==UIA_ToolBarControlTypeId || type==UIA_PaneControlTypeId ||
                       type==UIA_ListControlTypeId || type==UIA_CustomControlTypeId ||
                       type==UIA_WindowControlTypeId) {
                // 只查询浏览器界面，不进入页面、地址栏、侧栏或内嵌的网页控件树。
                if (cls==L"MultiContentsView" || cls==L"ContentsWebView" || cls==L"WebView" ||
                    cls==L"ContentsContainerView" || cls==L"LocationBarView" || cls==L"SidePanel" ||
                    cls==L"Chrome_WidgetWin_1" || cls==L"BrowserCaptionButtonContainer") continue;
                const bool strip=inTabs || type==UIA_TabControlTypeId || cls==L"TabStrip";
                Visit(item.Get(),view,wanted,depth+1,strip,cancel);
            }
        }
        return true;
    }
public:
    Reader() {
        if (FAILED(CoCreateInstance(CLSID_CUIAutomation8,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&ui_)))) return;
        ComPtr<IUIAutomation2> options;
        if (SUCCEEDED(ui_.As(&options))) {
            options->put_ConnectionTimeout(800);
            options->put_TransactionTimeout(800);
        }
        if (FAILED(ui_->CreateTrueCondition(&all_)) || FAILED(ui_->CreateCacheRequest(&types_))) return;
        types_->AddProperty(UIA_ControlTypePropertyId);
        types_->AddProperty(UIA_ProcessIdPropertyId);
        types_->AddProperty(UIA_ClassNamePropertyId);
        // 只在标签栏批量读取名称和选中状态，避免逐标签往返浏览器进程。
        // 点击和采集前仍会再次确认当前的选中状态及窗口身份。
        if (FAILED(types_->Clone(&tabProperties_)) || !tabProperties_ ||
            FAILED(tabProperties_->AddProperty(UIA_NamePropertyId)) ||
            FAILED(tabProperties_->AddProperty(UIA_RuntimeIdPropertyId)) ||
            FAILED(tabProperties_->AddProperty(UIA_SelectionItemIsSelectedPropertyId)) ||
            FAILED(tabProperties_->AddPattern(UIA_SelectionItemPatternId))) tabProperties_.Reset();
    }
    View Read(WindowIdentity window,const Key* wanted=nullptr,const std::atomic_bool* cancel=nullptr) {
        View view;
        view.list.window=window;
        Node root;
        count_=0;
        if (!types_ || (cancel && cancel->load()) || !available(window) ||
            FAILED(ui_->ElementFromHandle(window.handle,&root)) || !root)
            return view;
        view.caption=titleOf(root.Get());
        view.privateWindow=privateCaption(view.caption);
        if (!Visit(root.Get(),view,wanted,0,false,cancel) || !available(window)) return {};
        return view;
    }
};

struct Canvas {
    HDC dc{};
    HBITMAP image{};
    HGDIOBJ previous{};
    std::uint32_t* bits{};
    Canvas(int w,int h) {
        dc=CreateCompatibleDC(nullptr);
        BITMAPINFO info{};
        info.bmiHeader={sizeof(BITMAPINFOHEADER),w,-h,1,32,BI_RGB};
        if (dc) image=CreateDIBSection(dc,&info,DIB_RGB_COLORS,reinterpret_cast<void**>(&bits),nullptr,0);
        if (image) previous=SelectObject(dc,image);
    }
    ~Canvas() {
        if (previous) SelectObject(dc,previous);
        if (image) DeleteObject(image);
        if (dc) DeleteDC(dc);
    }
    Canvas(const Canvas&)=delete;
    Canvas& operator=(const Canvas&)=delete;
};

bool current(WindowIdentity window) {
    return GetForegroundWindow()==window.handle && !IsIconic(window.handle) && previewAllowed(window);
}

void activate(const View& view) {
    const auto window=view.list.window;
    auto focused=[&] {
        return available(window) && !IsIconic(window.handle) && GetForegroundWindow()==window.handle;
    };
    if (!view.target || !view.requested || !focused()) return;
    BOOL active{};
    if (SUCCEEDED(view.requested->get_CurrentIsSelected(&active)) && active) return;
    // 浏览器的标签默认操作直接切页，不必等待选择接口切换键盘焦点。
    // 两条路径都只操作刚按运行时标识确认的同一个标签页。
    ComPtr<IUIAutomationLegacyIAccessiblePattern> action;
    DWORD role{};
    if (SUCCEEDED(view.target->GetCurrentPatternAs(UIA_LegacyIAccessiblePatternId,IID_PPV_ARGS(&action))) &&
        action && SUCCEEDED(action->get_CurrentRole(&role)) && role==ROLE_SYSTEM_PAGETAB && focused() &&
        SUCCEEDED(action->DoDefaultAction())) return;
    if (focused()) view.requested->Select();
}

std::shared_ptr<const Image> capture(const View& view) {
    const auto window=view.list.window;
    auto stillSelected=[&] {
        BOOL selected{};
        return current(window) && SUCCEEDED(view.selected->get_CurrentIsSelected(&selected)) && selected;
    };
    RECT rect{};
    if (!view.CanRecord() || !stillSelected() || !GetWindowRect(window.handle,&rect)) return {};
    const int width=rect.right-rect.left,height=rect.bottom-rect.top;
    if (width<100 || height<90 || width>10000 || height>10000 || int64_t(width)*height>17000000) return {};
    Canvas source(width,height);
    if (!source.previous || !PrintWindow(window.handle,source.dc,PW_RENDERFULLCONTENT) || !stillSelected()) return {};
    const double ratio=std::min({1.,284./width,174./height});
    const int w=int(width*ratio+.5),h=int(height*ratio+.5);
    Canvas scaled(w,h);
    if (!scaled.previous) return {};
    SetStretchBltMode(scaled.dc,HALFTONE);
    SetBrushOrgEx(scaled.dc,0,0,nullptr);
    if (!StretchBlt(scaled.dc,0,0,w,h,source.dc,0,0,width,height,SRCCOPY)) return {};
    GdiFlush();
    const auto first=scaled.bits[0]&0xffffff;
    if (std::all_of(scaled.bits,scaled.bits+w*h,[=](auto pixel){return (pixel&0xffffff)==first;})) return {};
    auto result=std::make_shared<Image>();
    result->width=w;
    result->height=h;
    result->pixels.assign(scaled.bits,scaled.bits+w*h);
    return result;
}
} // namespace

// 仅处理明确指定的普通窗口。该查询不取缩略图，不读取或保存悬停缓存。
List ReadLabels(WindowIdentity window) {
    if (!previewAllowed(window)) return {};
    const auto hr=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
    if (FAILED(hr) && hr!=RPC_E_CHANGED_MODE) return {};
    struct Scope {HRESULT hr;~Scope(){if (SUCCEEDED(hr)) CoUninitialize();}} scope{hr};
    auto view=Reader{}.Read(window);
    if (!view.profileButton || view.privateWindow || view.list.window!=window || !previewAllowed(window)) return {};
    return std::move(view.list);
}

struct Service::State {
    struct Job {WindowIdentity window; UINT_PTR token{}; Key key;};
    std::mutex mutex;
    std::condition_variable signal;
    std::vector<WindowIdentity> live;
    HWND owner{};
    UINT message{};
    std::atomic_bool canceled{};
    bool stopped{},finished{};
    Job selection,hover,record;
    WindowIdentity processing;
    bool obsolete{};
    Cache cache;
    UINT_PTR pending{},ready{};
    List reply;
    bool Allows(WindowIdentity id) const {
        return !stopped && id.handle && std::ranges::find(live,id)!=live.end();
    }
    void Run() {
        Reader reader;
        for (;;) {
            Job job;
            {
                std::unique_lock lock(mutex);
                signal.wait(lock,[&]{return stopped || selection.window.handle || hover.window.handle || record.window.handle;});
                if (stopped) return;
                auto& next=selection.window.handle?selection:hover.window.handle?hover:record;
                job=std::move(next);
                next={};
                if (!Allows(job.window)) continue;
                processing=job.window;
                obsolete=false;
            }
            try {
                const bool choose=!job.key.empty();
                if (choose) {
                    // 最小化和台前调度收起的窗口要先完成还原。快速连点时以最后一次选择为准。
                    for (int i=0;i<60 && available(job.window) &&
                         (GetForegroundWindow()!=job.window.handle || IsIconic(job.window.handle));++i) {
                        std::unique_lock lock(mutex);
                        if (signal.wait_for(lock,20ms,[&]{return obsolete || !Allows(job.window) || selection.window.handle;})) break;
                    }
                    if (GetForegroundWindow()!=job.window.handle || IsIconic(job.window.handle)) continue;
                } else if (!job.token && !current(job.window)) continue;
                auto view=reader.Read(job.window,choose?&job.key:nullptr,&canceled);
                // 还原消息可能比浏览器重新挂载标签栏早一帧。重查真实控件，绝不按旧序号点选。
                for (int retry=0;choose && view.list.items.empty() && retry<6 &&
                     GetForegroundWindow()==job.window.handle && available(job.window);++retry) {
                    std::unique_lock lock(mutex);
                    if (signal.wait_for(lock,45ms,[&]{return obsolete || !Allows(job.window) || selection.window.handle;})) break;
                    lock.unlock();
                    view=reader.Read(job.window,&job.key,&canceled);
                }
                if (view.list.window!=job.window) continue;
                {
                    std::lock_guard lock(mutex);
                    if (obsolete || !Allows(job.window) || (job.token && job.token!=pending) ||
                        (choose && selection.window.handle)) continue;
                }
                if (choose) {
                    activate(view);
                    continue;
                }
                const bool captureOk=previewAllowed(job.window);
                const bool allowed=captureOk && view.profileButton;
                const bool strip=allowed && view.edgeStrip && !view.caption.empty();
                const bool recall=strip && job.token && view.list.items.empty() && IsIconic(job.window.handle);
                auto image=allowed && view.CanRecord() && !job.token?capture(view):nullptr;
                std::lock_guard lock(mutex);
                if (obsolete || !Allows(job.window)) continue;
                const bool restored=recall && cache.LoadStrip(view.list,view.caption,view.privateWindow);
                const bool store=allowed && !view.privateWindow && (view.selected || restored);
                if (!store) cache.Forget(job.window);
                if (strip && (!restored || !store)) cache.SaveStrip(view.list,view.caption,view.privateWindow);
                if (store) {
                    cache.Apply(view.list);
                    if (image) cache.Remember(view.list,std::move(image));
                }
                // 声明了内容保护（WDA_*）的窗口不返回标签标题列表。
                if (captureOk && job.token && job.token==pending && !view.list.items.empty()) {
                    ready=job.token;
                    reply=std::move(view.list);
                    if (!PostMessageW(owner,message,ready,0)) {ready=0;reply={};}
                }
            } catch (...) {
                // 浏览器退出、辅助功能树重建等情况不影响普通窗口预览。
            }
        }
    }
};

Service::~Service() {Stop();}

void Service::Watch(HWND owner,UINT message,std::span<const WindowItem> current) {
    std::vector<WindowIdentity> live;
    for (const auto& item:current)
        if (Supported(item) && item.Identity().Live()) live.push_back(item.Identity());
    if (!state_) {
        if (live.empty() || !owner || !message) return;
        try {
            auto state=std::make_shared<State>();
            const auto desktop=GetThreadDesktop(GetCurrentThreadId());
            worker_=std::thread([state,desktop] {
                if (desktop && desktop!=GetThreadDesktop(GetCurrentThreadId())) SetThreadDesktop(desktop);
                const auto hr=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
                if (SUCCEEDED(hr)) {
                    try {state->Run();} catch (...) {}
                    CoUninitialize();
                }
                std::lock_guard lock(state->mutex);
                state->finished=true;
                state->signal.notify_all();
            });
            state_=std::move(state);
        } catch (...) {return;}
    }
    auto& s=*state_;
    std::lock_guard lock(s.mutex);
    s.owner=owner;
    s.message=message;
    if (s.live==live) return;
    s.live=std::move(live);
    // 切换桌面后又很快返回时，上一次查询或抓取的延迟结果也必须失效。
    if (!s.Allows(s.processing)) s.obsolete=true;
    if (!s.Allows(s.selection.window)) s.selection={};
    if (!s.Allows(s.record.window)) s.record={};
    if (!s.Allows(s.hover.window)) s.hover={};
    s.cache.Retain(s.live);
    if (!s.Allows(s.reply.window)) {s.reply={};s.ready=0;}
    s.signal.notify_one();
}

void Service::Observe(WindowIdentity window) {
    if (!state_) return;
    auto& s=*state_;
    std::lock_guard lock(s.mutex);
    if (s.Allows(window)) {s.record={window};s.signal.notify_one();}
}
void Service::Inspect(WindowIdentity window,UINT_PTR token) {
    if (!state_) return;
    auto& s=*state_;
    std::lock_guard lock(s.mutex);
    s.pending=token;
    s.ready=0;
    s.reply={};
    s.hover={};
    if (token && s.Allows(window)) {s.hover={window,token};s.signal.notify_one();}
}
bool Service::Take(UINT_PTR token,List& result) {
    if (!state_) return false;
    auto& s=*state_;
    std::lock_guard lock(s.mutex);
    if (!token || s.ready!=token || !s.Allows(s.reply.window)) return false;
    result=std::move(s.reply);
    s.ready=0;
    return true;
}
bool Service::Select(WindowIdentity window,Key key) {
    if (!state_ || key.empty()) return false;
    auto& s=*state_;
    std::lock_guard lock(s.mutex);
    if (!s.Allows(window)) return false;
    s.selection={window,0,std::move(key)};
    s.signal.notify_one();
    return true;
}
void Service::Stop() {
    if (!state_) return;
    auto s=std::move(state_);
    std::unique_lock lock(s->mutex);
    s->canceled=true;
    s->stopped=true;
    s->owner=nullptr;
    s->reply={};
    s->cache.Clear();
    s->signal.notify_all();
    // 系统的跨进程绘制调用可能被无响应的应用卡住。等待略长于单次 UIA 超时，正常退出可完整回收线程。
    const bool finished=s->signal.wait_for(lock,1000ms,[&]{return s->finished;});
    lock.unlock();
    if (finished) worker_.join();
    else worker_.detach();
}
} // namespace lume::tabs
