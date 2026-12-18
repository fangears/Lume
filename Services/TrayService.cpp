#include "TrayService.h"
#include "QuickSettings.h"
#include "Services/Dpi.h"
#include "SettingsWatch.h"
#include <ole2.h>
#include <oleacc.h>
#include <UIAutomation.h>
#include <shellapi.h>
#include <shlobj.h>
#include <tlhelp32.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <compare>
#include <deque>
#include <limits>
#include <mutex>
#include <new>
#include <unordered_map>
#include <utility>

namespace lume {
namespace {
using Microsoft::WRL::ComPtr;
using Id=std::uint64_t;
constexpr Id expandId=std::numeric_limits<Id>::max();
constexpr Id quickId=expandId-1;
constexpr wchar_t settingsPath[]=L"Control Panel\\NotifyIconSettings";

bool ownWindow(HWND window) {
    DWORD pid{};
    return window && GetWindowThreadProcessId(window,&pid) && pid==GetCurrentProcessId();
}

bool shellWindow(HWND window) {
    DWORD pid{},shell{};
    return window && GetWindowThreadProcessId(window,&pid) &&
        GetWindowThreadProcessId(GetShellWindow(),&shell) && pid==shell;
}

Id mix(Id value,const void* data,size_t size) {
    const auto bytes=static_cast<const BYTE*>(data);
    for (size_t i=0;i<size;++i) value=(value^bytes[i])*1099511628211ULL;
    return value;
}

// 同名图标可同时存在。只用系统运行时标识，不用标题、列表序号或位置代替。
Id runtimeId(IUIAutomationElement* item,HWND host) {
    SAFEARRAY* parts{};
    if (FAILED(item->GetRuntimeId(&parts)) || !parts) return 0;
    Id result{};
    if (SafeArrayGetDim(parts)==1 && SafeArrayGetElemsize(parts)==sizeof(int) &&
        parts->rgsabound[0].cElements && parts->rgsabound[0].cElements<128) {
        void* bytes{};
        if (SUCCEEDED(SafeArrayAccessData(parts,&bytes))) {
            result=mix(reinterpret_cast<Id>(host),bytes,parts->rgsabound[0].cElements*sizeof(int));
            SafeArrayUnaccessData(parts);
        }
    }
    SafeArrayDestroy(parts);
    return result>=quickId?0:result;
}

std::wstring text(BSTR value) {
    if (!value) return {};
    const size_t length=std::min<size_t>(128,SysStringLen(value));
    std::wstring result(value,length);
    SysFreeString(value);
    const auto end=result.find_first_of(L"\r\n");
    if (end!=std::wstring::npos) result.resize(end);
    std::erase_if(result,[](wchar_t c){return c<32 || (c>=0x202a && c<=0x202e);});
    if (!result.empty() && IS_HIGH_SURROGATE(result.back())) result.pop_back();
    return result;
}

bool volumeButton(const std::wstring& label) {
    return label.find(L"音量")!=label.npos || label.find(L"Volume")!=label.npos;
}

struct Button {
    TrayItem item;
    RECT area{};
    HWND host{};
    ComPtr<IUIAutomationInvokePattern> action;
    ComPtr<IUIAutomationLegacyIAccessiblePattern> legacy;
    ComPtr<IUIAutomationElement3> context;

    // 核实资源和图标位置期间系统可能重建或复用托盘按钮，执行前再查当前节点。
    bool StillCurrent(bool quick=false) const {
        DWORD owner{};
        int process{};
        BOOL enabled{};
        CONTROLTYPEID type{};
        if (!context || !shellWindow(host) || !GetWindowThreadProcessId(host,&owner) ||
            FAILED(context->get_CurrentProcessId(&process)) || static_cast<DWORD>(process)!=owner ||
            FAILED(context->get_CurrentControlType(&type)) || type!=UIA_ButtonControlTypeId ||
            FAILED(context->get_CurrentIsEnabled(&enabled)) || !enabled || runtimeId(context.Get(),host)!=item.id)
            return false;
        BSTR key{},cls{},name{};
        context->get_CurrentAutomationId(&key);
        context->get_CurrentClassName(&cls);
        context->get_CurrentName(&name);
        const auto currentKey=text(key),currentClass=text(cls),currentName=text(name);
        if (quick) return currentKey==L"SystemTrayIcon" && currentClass==L"SystemTray.OmniButtonCenter" &&
            volumeButton(currentName);
        return currentKey==L"NotifyItemIcon" && currentClass==L"SystemTray.NormalButton" && currentName==item.tooltip;
    }

    bool PerformQuick(HWND expected,ULONGLONG queued) const {
        return expected && item.canInvoke && action && StillCurrent(true) &&
            GetTickCount64()-queued<=700 && QuickSettingsWindow()==expected && action->Invoke()==S_OK;
    }

    bool Perform(TrayGesture gesture) const {
        if (!item.Supports(gesture) || (context && !StillCurrent())) return false;
        switch (gesture) {
            case TrayGesture::Click:
                if (action) return action->Invoke()==S_OK;
                return legacy && legacy->DoDefaultAction()==S_OK;
            case TrayGesture::DoubleClick:
                // 只有明确声明双击为默认操作时才可用，不重复发送两次单击。
                return legacy && legacy->DoDefaultAction()==S_OK;
            case TrayGesture::Context:
                return context && context->ShowContextMenu()==S_OK;
        }
        return false;
    }
};
struct Buttons {
    ComPtr<IUIAutomation2> client;
    std::vector<Button> items;
    Button arrow,quick;
    bool expanded{};
};

bool arrowName(const std::wstring& name) {
    return name==L"显示隐藏的图标" || name==L"显示隐藏图标" || name==L"顯示隱藏的圖示" ||
           name==L"顯示隱藏圖示" || name==L"Show hidden icons";
}

ComPtr<IUIAutomationCondition> filter(IUIAutomation* api) {
    std::array<ComPtr<IUIAutomationCondition>,4> keep;
    IUIAutomationCondition* parts[4]{};
    const wchar_t* values[]{L"NotifyItemIcon",L"SystemTrayIcon",L"SystemTray.NotifyIconView",
                            L"SystemTray.ChevronIconView"};
    for (size_t i=0;i<keep.size();++i) {
        VARIANT value{};
        value.vt=VT_BSTR;
        value.bstrVal=SysAllocString(values[i]);
        if (!value.bstrVal) return {};
        const HRESULT hr=api->CreatePropertyCondition(i<2?UIA_AutomationIdPropertyId:UIA_ClassNamePropertyId,
                                                       value,&keep[i]);
        VariantClear(&value);
        if (FAILED(hr)) return {};
        parts[i]=keep[i].Get();
    }
    ComPtr<IUIAutomationCondition> result;
    api->CreateOrConditionFromNativeArray(parts,4,&result);
    return result;
}

void collect(Buttons& found,IUIAutomation* api,IUIAutomationCondition* match,
             IUIAutomationCacheRequest* cache,HWND host,bool overflow) {
    DWORD owner{};
    if (!shellWindow(host) || !GetWindowThreadProcessId(host,&owner)) return;
    ComPtr<IUIAutomationElement> root;
    ComPtr<IUIAutomationElementArray> items;
    if (FAILED(api->ElementFromHandle(host,&root)) || !root ||
        FAILED(root->FindAllBuildCache(TreeScope_Descendants,match,cache,&items)) || !items) return;
    int count{};
    items->get_Length(&count);
    for (int i=0;i<std::min(count,128);++i) {
        ComPtr<IUIAutomationElement> element;
        if (FAILED(items->GetElement(i,&element)) || !element) continue;
        int process{};
        if (FAILED(element->get_CachedProcessId(&process)) || static_cast<DWORD>(process)!=owner) continue;
        BSTR automation{},cls{},name{};
        element->get_CachedAutomationId(&automation);
        element->get_CachedClassName(&cls);
        const auto key=text(automation),type=text(cls);
        if (!overflow && key==L"SystemTrayIcon" && type==L"SystemTray.OmniButtonCenter") {
            // 系统托盘的音量按钮与网络和电量共用快速设置。只允许系统组件提供的单击操作。
            BOOL enabled{};
            CONTROLTYPEID control{};
            if (SUCCEEDED(element->get_CachedIsEnabled(&enabled)) && enabled &&
                SUCCEEDED(element->get_CachedControlType(&control)) && control==UIA_ButtonControlTypeId) {
                element->get_CachedName(&name);
                const auto label=text(name);
                if (volumeButton(label)) {
                    auto& quick=found.quick;
                    quick.host=host;
                    quick.item.id=runtimeId(element.Get(),host);
                    element->GetCachedPatternAs(UIA_InvokePatternId,IID_PPV_ARGS(&quick.action));
                    element.As(&quick.context);
                    quick.item.canInvoke=quick.item.id && quick.action && quick.context;
                }
            }
            continue;
        }
        const bool notify=key==L"NotifyItemIcon" || type==L"SystemTray.NotifyIconView";
        if (!notify && type!=L"SystemTray.ChevronIconView" &&
            (key!=L"SystemTrayIcon" || type!=L"SystemTray.NormalButton")) continue;
        element->get_CachedName(&name);
        Button button;
        button.host=host;
        button.item.tooltip=text(name);
        if (button.item.tooltip.empty() || button.item.tooltip==L"Lume · 桌面分区" ||
            button.item.tooltip==L"Lume · 桌面分区  (Ctrl + Alt + D)") continue;
        const bool arrow=!overflow && !notify && (type==L"SystemTray.ChevronIconView" ||
                                                  arrowName(button.item.tooltip));
        if (!notify && !arrow) continue;
        button.item.id=arrow?expandId:runtimeId(element.Get(),host);
        if (!button.item.id) continue;
        button.item.overflow=overflow;
        element->get_CachedBoundingRectangle(&button.area);
        BOOL enabled{};
        if (SUCCEEDED(element->get_CachedIsEnabled(&enabled)) && enabled) {
            element->GetCachedPatternAs(UIA_InvokePatternId,IID_PPV_ARGS(&button.action));
            if (notify) {
                element->GetCachedPatternAs(UIA_LegacyIAccessiblePatternId,IID_PPV_ARGS(&button.legacy));
                if (button.legacy) {
                    BSTR operation{};
                    button.legacy->get_CachedDefaultAction(&operation);
                    const auto nameOfAction=text(operation);
                    button.item.canDoubleClick=nameOfAction==L"双击" || nameOfAction==L"雙擊" ||
                        !_wcsicmp(nameOfAction.c_str(),L"Double-click");
                }
                // 只向确切的托盘按钮请求菜单，不向父容器、箭头或应用窗口发消息。
                CONTROLTYPEID control{};
                if (key==L"NotifyItemIcon" && type==L"SystemTray.NormalButton" && button.action &&
                    SUCCEEDED(element->get_CachedControlType(&control)) && control==UIA_ButtonControlTypeId)
                    element.As(&button.context);
                button.item.canContext=button.context!=nullptr;
            }
        }
        button.item.canInvoke=button.action!=nullptr || (button.legacy && !button.item.canDoubleClick);
        if (arrow) found.arrow=std::move(button);
        else if (std::ranges::none_of(found.items,[&](const auto& it){return it.item.id==button.item.id;}))
            found.items.push_back(std::move(button));
    }
}

// 只查询系统托盘所在的合成桥。任务栏隐藏时，直接从外层窗口遍历会得到空树。
Buttons readButtons() {
    Buttons result;
    const HWND taskbar=FindWindowW(L"Shell_TrayWnd",nullptr);
    if (!shellWindow(taskbar)) return result;
    auto& api=result.client;
    if (FAILED(CoCreateInstance(CLSID_CUIAutomation8,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&api)))) return result;
    api->put_AutoSetFocus(FALSE);
    api->put_ConnectionTimeout(600);
    api->put_TransactionTimeout(600);
    ComPtr<IUIAutomationCacheRequest> cache;
    const auto condition=filter(api.Get());
    if (!condition || FAILED(api->CreateCacheRequest(&cache))) return result;
    for (auto property:{UIA_AutomationIdPropertyId,UIA_ClassNamePropertyId,UIA_NamePropertyId,
                        UIA_BoundingRectanglePropertyId,UIA_IsEnabledPropertyId,UIA_ProcessIdPropertyId,
                        UIA_LegacyIAccessibleDefaultActionPropertyId,UIA_ControlTypePropertyId})
        cache->AddProperty(property);
    cache->AddPattern(UIA_InvokePatternId);
    cache->AddPattern(UIA_LegacyIAccessiblePatternId);
    auto read=[&](HWND window,bool overflow) {
        HWND bridge{};
        bool any=false;
        while ((bridge=FindWindowExW(window,bridge,L"Windows.UI.Composition.DesktopWindowContentBridge",nullptr))) {
            any=true;
            collect(result,api.Get(),condition.Get(),cache.Get(),bridge,overflow);
        }
        if (!any) collect(result,api.Get(),condition.Get(),cache.Get(),window,overflow);
    };
    read(taskbar,false);
    for (auto name:{L"TopLevelWindowForOverflowXamlIsland",L"NotifyIconOverflowWindow"}) {
        const HWND overflow=FindWindowW(name,nullptr);
        if (!shellWindow(overflow)) continue;
        // 已创建的折叠区即使隐藏，其合成桥仍可能提供独立、可操作的图标节点。
        result.expanded=result.expanded || IsWindowVisible(overflow);
        read(overflow,true);
        break;
    }
    return result;
}

struct Key {
    HKEY handle{};
    Key(HKEY root,const wchar_t* name,REGSAM access) {
        RegOpenKeyExW(root,name,0,access,&handle);
    }
    ~Key() { if (handle) RegCloseKey(handle); }
    Key(const Key&)=delete;
    Key& operator=(const Key&)=delete;
    std::wstring Read(const wchar_t* value) const {
        wchar_t buffer[1024]{};
        DWORD bytes=sizeof(buffer);
        if (RegGetValueW(handle,nullptr,value,RRF_RT_REG_SZ,nullptr,buffer,&bytes)!=ERROR_SUCCESS) return {};
        return buffer;
    }
};

std::wstring localPath(std::wstring path) {
    if (path.size()>39 && path.front()==L'{' && path[37]==L'}' && path[38]==L'\\') {
        GUID id{};
        PWSTR folder{};
        if (FAILED(CLSIDFromString(path.substr(0,38).c_str(),&id)) ||
            FAILED(SHGetKnownFolderPath(id,KF_FLAG_DONT_VERIFY,nullptr,&folder))) return {};
        path=std::wstring(folder)+path.substr(38);
        CoTaskMemFree(folder);
    }
    if (path.size()<8 || path.substr(1,2)!=L":\\" || path.find(L':',2)!=std::wstring::npos ||
        path.find(L"..")!=std::wstring::npos || _wcsicmp(path.c_str()+path.size()-4,L".exe") ||
        GetDriveTypeW(path.substr(0,3).c_str())!=DRIVE_FIXED) return {};
    const auto attr=GetFileAttributesW(path.c_str());
    if (attr==INVALID_FILE_ATTRIBUTES ||
        attr&(FILE_ATTRIBUTE_OFFLINE|FILE_ATTRIBUTE_REPARSE_POINT|FILE_ATTRIBUTE_DIRECTORY|
              FILE_ATTRIBUTE_RECALL_ON_OPEN|FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS)) return {};
    return path;
}

HICON resource(const Key& key,const std::wstring& path) {
    // 通知区保存的图标是独立的小图像资源，不读取屏幕像素。
    DWORD size{};
    if (RegGetValueW(key.handle,nullptr,L"IconSnapshot",RRF_RT_REG_BINARY,nullptr,nullptr,&size)==ERROR_SUCCESS &&
        size>=33 && size<=256*1024) {
        std::vector<BYTE> data(size);
        if (RegGetValueW(key.handle,nullptr,L"IconSnapshot",RRF_RT_REG_BINARY,nullptr,data.data(),&size)==ERROR_SUCCESS &&
            size>=33 && !memcmp(data.data(),"\x89PNG\r\n\x1a\n\0\0\0\rIHDR",16)) {
            auto valid=[&](size_t i) {
                const int pixels=256*data[i+2]+data[i+3];
                return !data[i] && !data[i+1] && pixels>0 && pixels<=256;
            };
            if (valid(16) && valid(20)) {
                // 保留原始小图的像素网格，绘制时按屏幕缩放一次，避免先拉伸到 32 再缩回去。
                const auto side=std::min(96,std::max(256*data[18]+data[19],256*data[22]+data[23]));
                if (auto icon=CreateIconFromResourceEx(data.data(),size,TRUE,0x30000,side,side,LR_DEFAULTCOLOR))
                    return icon;
            }
        }
    }
    HICON icon{};
    if (!path.empty()) ExtractIconExW(path.c_str(),0,&icon,nullptr,1);
    return icon;
}

bool containsIcon(const RECT& button,const RECT& icon) {
    // 非整数缩放时，相邻按钮的边缘可能重合一个像素。
    return PtInRect(&button,{icon.left+(icon.right-icon.left)/2,icon.top+(icon.bottom-icon.top)/2})!=FALSE;
}

bool liveRect(const std::wstring& value,GUID& id,RECT& area) {
    if (value.size()!=38 || value.front()!=L'{' || value.back()!=L'}' ||
        FAILED(CLSIDFromString(value.c_str(),&id)) || IsEqualGUID(id,GUID_NULL)) return false;
    NOTIFYICONIDENTIFIER key{sizeof(key)};
    key.guidItem=id;
    return Shell_NotifyIconGetRect(&key,&area)==S_OK && !IsRectEmpty(&area);
}

// 旧式项目由回调窗口和项目编号共同标识。多个折叠项可能共用箭头的屏幕位置。
struct LegacyIcon {
    std::wstring key,path;
    FILETIME modified{};
    UINT number{};
    bool checked{};

    bool Candidate(const wchar_t* name) {
        const auto slash=path.find_last_of(L'\\');
        if (slash==path.npos || _wcsicmp(path.c_str()+slash+1,name)) return false;
        if (!checked) {
            path=localPath(std::move(path));
            checked=true;
        }
        return !path.empty();
    }
};

bool locate(HWND callback,UINT number,RECT& area) {
    NOTIFYICONIDENTIFIER id{sizeof(id),callback,number};
    return Shell_NotifyIconGetRect(&id,&area)==S_OK && !IsRectEmpty(&area);
}

Id stamp(const FILETIME& time) {
    return (Id(time.dwHighDateTime)<<32)|time.dwLowDateTime;
}

// 缓存候选程序和未命中的组合。每次刷新都向系统核验已显示的图标，
// 新窗口和设置变更会触发重新查询。缓存仅在刷新时检查过期，不使用定时器。
struct LegacyCache {
    struct Miss {
        UINT_PTR window{};
        DWORD process{};
        UINT number{};
        Id modified{};
        auto operator<=>(const Miss&) const = default;
    };
    std::vector<Miss> misses;
    Id signature{};
    std::unordered_map<DWORD,std::wstring> candidates;
    ULONGLONG expires{};
    HWND taskbar{};
};

struct LegacySearch {
    struct Slot {
        const LegacyIcon* icon{};
        HWND callback{};
        DWORD process{};
        RECT area{};

        Id IdForTray() const {
            const Id base=mix(14695981039346656037ULL,&process,sizeof(process));
            return mix(mix(base,&callback,sizeof(callback)),&icon->number,sizeof(icon->number));
        }
    };
    struct Window { DWORD process{}; HWND handle{}; };
    std::vector<Window> windows;
    std::unordered_map<DWORD,std::vector<const LegacyIcon*>> owners;
    std::vector<Slot> slots;
    LegacyCache& cache;
    std::vector<LegacyCache::Miss> misses;
    const ULONGLONG deadline=GetTickCount64()+250;
    DWORD board{},self=GetCurrentProcessId();
    unsigned attempts{};
    static constexpr unsigned limit=1024;

    explicit LegacySearch(LegacyCache& previous):cache(previous) {}

    bool Verify(HWND window,DWORD process,const LegacyIcon& icon) {
        RECT area{};
        DWORD owner{};
        if (!locate(window,icon.number,area) || !GetWindowThreadProcessId(window,&owner) || owner!=process)
            return false;
        slots.push_back({&icon,window,process,area});
        return true;
    }

    static BOOL CALLBACK Collect(HWND window,LPARAM cookie) noexcept {
        auto& search=*reinterpret_cast<LegacySearch*>(cookie);
        if (GetTickCount64()>=search.deadline || search.windows.size()>=8192) return FALSE;
        DWORD pid{};
        if (GetWindowThreadProcessId(window,&pid) && pid!=search.self && pid!=search.board) {
            try { search.windows.push_back({pid,window}); }
            catch (...) { return FALSE; }
        }
        return TRUE;
    }

    // 只查询与通知区记录同名的程序，并复核完整路径。缓存的候选也必须重新核验。
    bool Owner(DWORD pid,const wchar_t* name,std::vector<LegacyIcon>& records) {
        bool candidate=false;
        for (auto& icon:records) if (icon.Candidate(name)) candidate=true;
        if (!candidate) return false;
        const auto proc=OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,FALSE,pid);
        if (!proc) return false;
        wchar_t file[1024]{};
        DWORD count=1024;
        const bool ok=!!QueryFullProcessImageNameW(proc,0,file,&count);
        CloseHandle(proc);
        if (!ok) return false;
        for (const auto& icon:records) {
            if (!icon.checked || _wcsicmp(file,icon.path.c_str())) continue;
            auto& list=owners[pid];
            const auto same=std::ranges::find_if(list,[&](const auto* other){return other->number==icon.number;});
            if (same==list.end()) list.push_back(&icon);
            else if (stamp((*same)->modified)<stamp(icon.modified)) *same=&icon;
        }
        return owners.contains(pid);
    }

    void Owners(std::vector<LegacyIcon>& records) {
        if (records.empty()) return;
        if (const auto main=FindWindowW(L"Lume.Desktop.Board.1",nullptr)) GetWindowThreadProcessId(main,&board);
        const auto cookie=reinterpret_cast<LPARAM>(this);
        windows.reserve(512);
        EnumWindows(Collect,cookie);
        if (windows.empty()) return;
        HWND window{};
        for (int i=0;i<4096 && (window=FindWindowExW(HWND_MESSAGE,window,nullptr,nullptr));++i)
            if (!Collect(window,cookie)) break;
        std::ranges::sort(windows,{},&Window::process);
        // 仅当有窗口的进程集合或候选程序路径变化时重新发现文件名。
        // 同一进程创建新回调窗口时，后面的逐窗口查询仍能直接发现它。
        Id signature=14695981039346656037ULL;
        DWORD last{};
        for (const auto& w:windows) if (last!=w.process) {
            last=w.process;
            signature=mix(signature,&last,sizeof(last));
        }
        for (const auto& r:records)
            signature=mix(signature,r.path.data(),r.path.size()*sizeof(wchar_t));
        const auto now=GetTickCount64();
        const auto taskbar=FindWindowW(L"Shell_TrayWnd",nullptr);
        if (taskbar!=cache.taskbar || now>=cache.expires) {
            cache.misses.clear();
            cache.expires=now+30000;
            cache.taskbar=taskbar;
            cache.signature=0;
        }
        if (cache.signature==signature) {
            bool valid=true;
            for (const auto& [pid,name]:cache.candidates)
                if (!Owner(pid,name.c_str(),records)) valid=false;
            if (valid) return;
            owners.clear();
        }
        cache.signature=0;
        cache.candidates.clear();
        const auto snapshot=CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS,0);
        if (snapshot==INVALID_HANDLE_VALUE) return;
        std::unique_ptr<void,decltype(&CloseHandle)> guard(snapshot,CloseHandle);
        PROCESSENTRY32W entry{sizeof(entry)};
        if (!Process32FirstW(snapshot,&entry)) return;
        do {
            if (GetTickCount64()>=deadline) return;
            if (!std::ranges::binary_search(windows,entry.th32ProcessID,{},&Window::process)) continue;
            if (Owner(entry.th32ProcessID,entry.szExeFile,records))
                cache.candidates.emplace(entry.th32ProcessID,entry.szExeFile);
        } while (Process32NextW(snapshot,&entry));
        cache.signature=signature;
    }

    void Resolve() {
        if (owners.empty()) return;
        misses.reserve(cache.misses.size());
        for (const auto& [process,window]:windows) {
            if (attempts>=limit || GetTickCount64()>=deadline) break;
            const auto it=owners.find(process);
            if (it==owners.end()) continue;
            for (const auto* icon:it->second) {
                if (std::ranges::any_of(slots,[&](const auto& slot){
                    return slot.callback==window && slot.icon->number==icon->number;
                })) continue;
                const LegacyCache::Miss query{reinterpret_cast<UINT_PTR>(window),process,icon->number,stamp(icon->modified)};
                if (!std::binary_search(cache.misses.begin(),cache.misses.end(),query)) {
                    if (++attempts>limit || GetTickCount64()>=deadline) break;
                    if (Verify(window,process,*icon)) continue;
                }
                if (misses.size()<limit*2) misses.push_back(query);
            }
        }
        std::sort(misses.begin(),misses.end());
        cache.misses.assign(misses.begin(),misses.end());
        // 按系统记录的稳定编号排序，避免窗口前后次序改变时图标跟着跳动。
        std::sort(slots.begin(),slots.end(),[](const auto& a,const auto& b){
            if (a.icon->key!=b.icon->key) return a.icon->key<b.icon->key;
            return a.IdForTray()<b.IdForTray();
        });
    }
};
} // namespace

struct TrayIcons {
    struct Folded {
        TrayItem tray;
        std::wstring initialTip;
    };

    // 折叠项共用箭头位置，节点可能没有尺寸。只接受双向唯一匹配，不按顺序或子串猜测。
    static void MatchFolded(std::vector<TrayItem>& result,std::vector<Folded>& folded,
                            const std::vector<TrayItem>& previous) {
        std::vector<TrayItem*> controls;
        for (auto& item:result) if (item.overflow && !item.source_) controls.push_back(&item);
        const auto matches=[&](const Folded& app,const TrayItem& node) {
            if (app.tray.tooltip.empty() || node.tooltip.empty()) return false;
            if (node.tooltip==app.initialTip || !_wcsicmp(node.tooltip.c_str(),app.tray.tooltip.c_str())) return true;
            return std::ranges::any_of(previous,[&](const auto& old){
                return old.source_==app.tray.source_ && old.id==node.id && old.tooltip==node.tooltip;
            });
        };
        const auto bind=[](Folded& app,TrayItem& node) {
            auto item=std::move(app.tray);
            item.id=node.id;
            item.tooltip=std::move(node.tooltip);
            item.canInvoke=node.canInvoke;
            item.canDoubleClick=node.canDoubleClick;
            item.canContext=node.canContext;
            node=std::move(item);
            app.tray={};
        };
        for (auto& app:folded) {
            TrayItem* unique{};
            for (auto* node:controls) {
                if (node->source_ || !matches(app,*node)) continue;
                if (unique) { unique=nullptr; break; }
                unique=node;
            }
            if (unique && std::ranges::count_if(folded,[&](const auto& other){return matches(other,*unique);})==1)
                bind(app,*unique);
        }
        // 仅剩单个活动图标且整个折叠区只有一个非本程序的独立按钮时，再排除旧节点复用。
        if (folded.size()==1 && controls.size()==1 && folded.front().tray.id) {
            const auto& app=folded.front();
            const auto& node=*controls.front();
            const bool reassigned=std::ranges::any_of(previous,[&](const auto& old){
                return old.overflow && old.id==node.id && old.source_ && old.source_!=app.tray.source_;
            });
            if (!reassigned && app.initialTip.empty() && !app.tray.exePath.empty() && app.tray.icon && !node.tooltip.empty())
                bind(folded.front(),*controls.front());
        }
        std::erase_if(result,[](const auto& item){return item.overflow && !item.source_;});
        for (auto& app:folded) if (app.tray.id) result.push_back(std::move(app.tray));
    }

    static void Load(TrayItem& item,Id source,const Key& key,const FILETIME& modified,
                     const std::vector<TrayItem>& previous,const LegacySearch::Slot* legacy) {
        // 同一个图标在固定区和折叠区之间移动时，系统按钮可能改变，图像资源仍可共用。
        item.source_=source;
        item.stamp_=mix(source,&modified,sizeof(modified));
        if (legacy) {
            item.registration_={legacy->callback,legacy->process,legacy->icon->number};
            item.exePath=legacy->icon->path;
        } else {
            item.exePath=localPath(key.Read(L"ExecutablePath"));
            auto& meta=item.registration_;
            if (SUCCEEDED(CLSIDFromString(key.Read(L"IconGuid").c_str(),&meta.guid)) && meta.guid!=GUID_NULL)
                meta.FindOwner(item.exePath);
        }
        if (item.tooltip.empty() && !item.exePath.empty()) {
            item.tooltip=item.exePath.substr(item.exePath.find_last_of(L'\\')+1);
            item.tooltip.resize(item.tooltip.size()-4);
        }
        for (const auto& old:previous) {
            if (old.stamp_==item.stamp_ && old.icon && old.exePath==item.exePath) {
                item.owner_=old.owner_;
                item.icon=old.icon;
                return;
            }
        }
        if (auto icon=resource(key,item.exePath)) {
            item.owner_={icon,[](void* handle){DestroyIcon(static_cast<HICON>(handle));}};
            item.icon=icon;
        }
    }

    static std::vector<TrayItem> Read(const Buttons& buttons,const std::vector<TrayItem>& previous,LegacyCache& cache) {
        std::vector<TrayItem> result;
        for (const auto& button:buttons.items) result.push_back(button.item);
        std::vector<Folded> folded;
        Key settings(HKEY_CURRENT_USER,settingsPath,KEY_ENUMERATE_SUB_KEYS);
        if (!settings.handle) {
            std::erase_if(result,[](const auto& item){return item.overflow;});
            return result;
        }

        // 同一项目同时有系统按钮和位置查询结果时，只为按钮补上已核实的图标。
        auto attach=[&](Id id,const RECT& area,const Key& key,const FILETIME& time,
                        const LegacySearch::Slot* legacy=nullptr) {
            if (!id || id>=quickId) return;
            for (size_t i=0;i<buttons.items.size();++i) {
                if (!containsIcon(buttons.items[i].area,area)) continue;
                if (!result[i].stamp_) Load(result[i],id,key,time,previous,legacy);
                return;
            }
            if (std::ranges::find(result,id,&TrayItem::id)!=result.end() ||
                std::ranges::any_of(folded,[&](const auto& app){return app.tray.id==id;})) return;
            TrayItem item;
            item.id=id;
            item.overflow=containsIcon(buttons.arrow.area,area);
            Load(item,id,key,time,previous,legacy);
            if (item.tooltip.empty()) return;
            if (item.overflow) {
                auto tip=key.Read(L"InitialTooltip");
                const auto line=tip.find_first_of(L"\r\n");
                if (line!=tip.npos) tip.resize(line);
                folded.push_back({std::move(item),std::move(tip)});
            } else result.push_back(std::move(item));
        };

        std::vector<LegacyIcon> records;
        // 历史记录仅提供候选标识。固定与否不代表在线状态，也不按旧提示文字推断应用。
        for (DWORD i=0;i<1024;++i) {
            wchar_t name[128]{};
            DWORD chars=128;
            FILETIME time{};
            const auto status=RegEnumKeyExW(settings.handle,i,name,&chars,nullptr,nullptr,nullptr,&time);
            if (status==ERROR_NO_MORE_ITEMS) break;
            if (status!=ERROR_SUCCESS) continue;
            Key key(settings.handle,name,KEY_QUERY_VALUE);
            if (!key.handle) continue;
            const auto guid=key.Read(L"IconGuid");
            if (guid.empty()) {
                DWORD number{},bytes=sizeof(DWORD);
                if (!RegGetValueW(key.handle,nullptr,L"UID",RRF_RT_REG_DWORD,nullptr,&number,&bytes))
                    records.push_back({name,key.Read(L"ExecutablePath"),time,number});
                continue;
            }
            GUID id{};
            RECT area{};
            if (liveRect(guid,id,area)) attach(mix(14695981039346656037ULL,&id,sizeof(id)),area,key,time);
        }

        LegacySearch search(cache);
        search.Owners(records);
        // 优先复核已有回调，保证新增候选较多时仍能更新原有图标。
        for (const auto& old:previous) {
            const auto& rec=old.registration_;
            if (!rec.window || rec.guid!=GUID_NULL) continue;
            const auto owner=search.owners.find(rec.process);
            if (owner==search.owners.end()) continue;
            DWORD process{};
            if (!GetWindowThreadProcessId(rec.window,&process) || process!=rec.process) continue;
            for (const auto* record:owner->second)
                if (record->number==rec.number) search.Verify(rec.window,process,*record);
        }
        search.Resolve();
        for (const auto& slot:search.slots) {
            const auto& record=*slot.icon;
            Key key(settings.handle,record.key.c_str(),KEY_QUERY_VALUE);
            if (key.handle) attach(slot.IdForTray(),slot.area,key,record.modified,&slot);
        }
        MatchFolded(result,folded,previous);
        return result;
    }
};

struct TrayService::Worker {
    std::mutex guard;
    HWND target{};
    UINT message{};
    bool initialized{},canExpand{},canQuick{},running{},refresh{};
    struct Command {
        TrayItem item;
        TrayGesture gesture{};
        POINT point{};
        ULONGLONG queued{};
        HWND quickPanel{};
    };
    std::deque<Command> commands;
    bool acting{};
    PTP_WORK work{};
    LegacyCache legacy;
    std::vector<TrayItem> items;

    ~Worker() {
        if (work) CloseThreadpoolWork(work);
    }

    void Notify(WPARAM status,TrayGesture gesture=TrayGesture::Click) const {
        if (ownWindow(target)) PostMessageW(target,message,status,status?static_cast<LPARAM>(gesture):0);
    }

    static void CALLBACK Process(PTP_CALLBACK_INSTANCE,void* context,PTP_WORK) noexcept {
        std::unique_ptr<std::shared_ptr<Worker>> keep(static_cast<std::shared_ptr<Worker>*>(context));
        Worker& worker=**keep;
        {
            std::lock_guard lock(worker.guard);
            if (!worker.target) {
                worker.running=false;
                worker.acting=false;
                return;
            }
        }
        const HRESULT init=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
        const bool comOk=SUCCEEDED(init) || init==RPC_E_CHANGED_MODE;
        const auto dpi=lume::dpi::Thread(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        try {
            worker.Run(comOk);
        } catch (...) {
            std::lock_guard lock(worker.guard);
            worker.Notify(worker.acting || !worker.commands.empty()?1:0);
            worker.running=worker.refresh=false;
            worker.commands.clear();
            worker.acting=0;
        }
        if (dpi) lume::dpi::Thread(dpi);
        if (SUCCEEDED(init)) CoUninitialize();
    }

    // 请求通过系统线程池合并执行。没有轮询、驻留线程或全局事件监听。
    static bool Queue(const std::shared_ptr<Worker>& state,Id action,TrayGesture gesture=TrayGesture::Click,
                      POINT point={},const TrayItem* pressed=nullptr,HWND panel=nullptr) {
        if (!state) return false;
        std::lock_guard lock(state->guard);
        if (!state->target) return false;
        if (action) {
            if (state->commands.size()>=8) return false;
            Command command{{},gesture,point,GetTickCount64()};
            if (action==quickId) {
                if (!state->canQuick) return false;
                command.item.id=quickId;
                command.quickPanel=panel;
            } else if (action==expandId) {
                if (!state->canExpand) return false;
                command.item.id=expandId;
            } else {
                const auto it=std::ranges::find(state->items,action,&TrayItem::id);
                if (it==state->items.end() || !it->CanRequest(gesture) ||
                    (pressed && !pressed->SameTarget(*it,gesture))) return false;
                command.item=*it;
            }
            state->commands.push_back(std::move(command));
        } else state->refresh=true;
        if (state->running) return true;
        auto context=new(std::nothrow) std::shared_ptr<Worker>(state);
        if (state->work) {
            CloseThreadpoolWork(state->work);
            state->work=nullptr;
        }
        state->work=context?CreateThreadpoolWork(Process,context,nullptr):nullptr;
        if (!state->work) {
            delete context;
            state->refresh=false;
            state->commands.clear();
            return false;
        }
        state->running=true;
        SubmitThreadpoolWork(state->work);
        return true;
    }

    void Run(bool automation) {
        struct Reset {
            Worker& self;
            ~Reset() {
                std::lock_guard lock(self.guard);
                self.running=false;
                self.acting=false;
            }
        } reset{*this};
        for (;;) {
            Command command;
            const auto& requested=command.item;
            const auto& gesture=command.gesture;
            std::vector<TrayItem> previous;
            {
                std::lock_guard lock(guard);
                if (!target || (commands.empty() && !refresh)) {
                    running=false;
                    return;
                }
                if (!commands.empty()) {
                    command=std::move(commands.front());
                    commands.pop_front();
                }
                acting=requested.id!=0;
                if (!requested.id) refresh=false;
                if (requested.id<quickId) previous=items;
            }
            auto buttons=automation?readButtons():Buttons{};
            {
                std::lock_guard lock(guard);
                if (!ownWindow(target)) return;
            }
            if (requested.id==quickId) {
                const auto success=buttons.quick.PerformQuick(command.quickPanel,command.queued);
                std::lock_guard lock(guard);
                acting=false;
                if (!success) Notify(1);
                continue;
            }
            std::vector<TrayItem> next;
            if (requested.id!=expandId) next=TrayIcons::Read(buttons,previous,legacy);
            if (requested.id) {
                // 同时复核托盘标识、系统节点、提示和手势。过期时绝不尝试其他项目或重复操作。
                const Button* selected=requested.id==expandId?&buttons.arrow:nullptr;
                const auto confirmed=std::ranges::find_if(next,[&](const auto& live){
                    return requested.SameTarget(live,gesture);
                });
                if (!selected && confirmed!=next.end()) {
                    for (const auto& button:buttons.items)
                        if (button.item.id==requested.id && button.item.tooltip==requested.tooltip)
                            selected=&button;
                }
                {
                    std::lock_guard lock(guard);
                    if (!ownWindow(target)) return;
                }
                bool success=false;
                if (GetTickCount64()-command.queued<=700) {
                    if (requested.id==expandId && buttons.expanded) success=true;
                    else if (selected && selected->item.Supports(gesture))
                        success=selected->Perform(gesture);
                    else if (confirmed!=next.end() && confirmed->registration_.Available())
                        success=confirmed->registration_.Dispatch(gesture,command.point);
                }
                std::lock_guard lock(guard);
                acting=0;
                if (!success) Notify(1,gesture);
            } else {
                std::lock_guard lock(guard);
                if (!target) return;
                if (!initialized || items!=next || canExpand!=buttons.arrow.item.canInvoke ||
                    canQuick!=buttons.quick.item.canInvoke) {
                    initialized=true;
                    items.swap(next);
                    canExpand=buttons.arrow.item.canInvoke;
                    canQuick=buttons.quick.item.canInvoke;
                    Notify(0);
                }
            }
        }
    }
};

void BluetoothMenu::Arm(const TrayItem& item,RECT icon,int dpi) {
    Cancel();
    // 折叠区的系统按钮可能返回全零矩形。使用已核实的系统图标标识，不匹配本地化提示文字。
    constexpr GUID bluetooth{0x6da68f06,0x00f1,0x4e6e,{0x81,0x58,0x7f,0x1f,0xfd,0x4f,0x9d,0xb9}};
    if (item.registration_.guid!=bluetooth || IsRectEmpty(&icon) || dpi<=0) return;
    icon_=icon;
    dpi_=dpi;
    started_=GetTickCount();
    GetWindowThreadProcessId(GetShellWindow(),&shell_);
}

RECT BluetoothMenu::Placement(RECT icon,RECT menu,RECT monitor,int dpi) {
    RECT visible{};
    if (dpi<=0 || IsRectEmpty(&menu) || !IntersectRect(&visible,&monitor,&icon)) return {};
    const auto w=menu.right-menu.left,h=menu.bottom-menu.top;
    const auto roomX=monitor.right-monitor.left-w,roomY=monitor.bottom-monitor.top-h;
    if (roomX<0 || roomY<0) return {};
    const auto margin=MulDiv(6,dpi,96),gap=MulDiv(5,dpi,96);
    const auto dx=std::min<LONG>(margin,roomX/2),dy=std::min<LONG>(margin,roomY/2);
    const auto x=std::clamp((visible.left+visible.right-w)/2,monitor.left+dx,monitor.right-dx-w);
    auto y=visible.bottom+gap;
    if (y+h>monitor.bottom-dy && visible.top-gap-h>=monitor.top+dy) y=visible.top-gap-h;
    y=std::clamp(y,monitor.top+dy,monitor.bottom-dy-h);
    return {x,y,x+w,y+h};
}

bool BluetoothMenu::Shown(HWND popup,DWORD time) {
    if (!shell_) return false;
    // 等待系统区分单击与双击。忽略点击前的排队事件，超时或成功后立即失效。
    const DWORD lifetime=900+std::min(GetDoubleClickTime(),1500u);
    if (GetTickCount()-started_>lifetime) {Cancel();return false;}
    if (time-started_>lifetime) return false;
    DWORD pid{},current{};
    const auto thread=GetWindowThreadProcessId(popup,&pid);
    if (!thread || pid!=shell_ || !IsWindowVisible(popup) ||
        !GetWindowThreadProcessId(GetShellWindow(),&current) || current!=shell_) return false;
    GUITHREADINFO gui{sizeof(gui)};
    wchar_t name[80]{};
    // 蓝牙图标和原生菜单分属不同线程。只认系统菜单线程此刻声明的蓝牙宿主。
    if (!GetClassNameW(popup,name,80) || wcscmp(name,L"#32768") ||
        !GetGUIThreadInfo(thread,&gui) || !(gui.flags&GUI_POPUPMENUMODE) || !gui.hwndMenuOwner ||
        GetWindowThreadProcessId(gui.hwndMenuOwner,&pid)!=thread || pid!=shell_ ||
        !GetClassNameW(gui.hwndMenuOwner,name,80) || wcscmp(name,L"BluetoothNotificationAreaIconWindowClass"))
        return false;
    Cancel();
    MONITORINFO monitor{sizeof(monitor)};
    RECT bounds{};
    if (!GetMonitorInfoW(MonitorFromRect(&icon_,MONITOR_DEFAULTTONULL),&monitor) ||
        !GetWindowRect(popup,&bounds)) return false;
    const auto dest=Placement(icon_,bounds,monitor.rcMonitor,dpi_);
    if (IsRectEmpty(&dest) || EqualRect(&dest,&bounds) || GetWindowThreadProcessId(popup,nullptr)!=thread)
        return false;
    return SetWindowPos(popup,nullptr,dest.left,dest.top,0,0,
        SWP_ASYNCWINDOWPOS|SWP_NOSIZE|SWP_NOZORDER|SWP_NOOWNERZORDER|SWP_NOACTIVATE)!=FALSE;
}

TrayService::TrayService()=default;
TrayService::~TrayService() { Stop(); }

bool TrayService::Start(HWND target,UINT changed,UINT invalidated) {
    if (!ownWindow(target) || changed<WM_APP || changed>0xffff) return false;
    if (invalidated && (invalidated<WM_APP || invalidated>0xffff || invalidated==changed)) return false;
    Stop();
    if (invalidated) {
        auto watch=std::make_unique<SettingsWatch>();
        if (watch->Start(settingsPath,target,invalidated,false)) changes_=std::move(watch);
    }
    worker_=std::make_shared<Worker>();
    worker_->target=target;
    worker_->message=changed;
    if (Worker::Queue(worker_,0)) return true;
    Stop();
    return false;
}

void TrayService::Refresh() {
    if (changes_) changes_->Arm();
    Worker::Queue(worker_,0);
}

std::vector<TrayItem> TrayService::Snapshot() const {
    if (!worker_) return {};
    std::lock_guard lock(worker_->guard);
    return worker_->items;
}

bool TrayService::Invoke(std::uint64_t id,TrayGesture gesture,POINT point) {
    return id && id<quickId && Worker::Queue(worker_,id,gesture,point);
}
bool TrayService::Invoke(const TrayItem& pressed,TrayGesture gesture,POINT point) {
    return pressed.id && pressed.id<quickId && Worker::Queue(worker_,pressed.id,gesture,point,&pressed);
}

bool TrayService::CanExpand() const {
    if (!worker_) return false;
    std::lock_guard lock(worker_->guard);
    return worker_->canExpand;
}

bool TrayService::Expand() { return Worker::Queue(worker_,expandId); }

bool TrayService::CanQuickSettings() const {
    if (!worker_) return false;
    std::lock_guard lock(worker_->guard);
    return worker_->canQuick;
}
bool TrayService::CloseQuickSettings(HWND expected) {
    return expected && expected==QuickSettingsWindow() &&
        Worker::Queue(worker_,quickId,TrayGesture::Click,{},nullptr,expected);
}

void TrayService::Stop() {
    changes_.reset();
    if (const auto state=std::move(worker_)) {
        PTP_WORK pending{};
        {
            std::lock_guard lock(state->guard);
            state->target=nullptr;
            state->commands.clear();
            state->refresh=false;
            pending=state->work;
        }
        if (pending) WaitForThreadpoolWorkCallbacks(pending,TRUE);
    }
}

} // namespace lume
