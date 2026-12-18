#include "TaskbarMenu.h"
#include <ole2.h>
#include <UIAutomation.h>
#include <dwmapi.h>
#include <shlobj.h>
#include <shellapi.h>
#include <propkey.h>
#include <objectarray.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <string_view>

namespace lume {
namespace {
using Microsoft::WRL::ComPtr;
using Text=std::wstring_view;

bool equal(Text a,Text b) {
    return !a.empty() && a.size()==b.size() && a.size()<=4096 &&
           CompareStringOrdinal(a.data(),int(a.size()),b.data(),int(b.size()),TRUE)==CSTR_EQUAL;
}

Text identifier(Text key) {
    if (!equal(key.substr(0,6),L"Appid:")) return {};
    key.remove_prefix(6);
    while (key.starts_with(L' ')) key.remove_prefix(1);
    if (key.size()>2048 || std::ranges::any_of(key,[](wchar_t c){return c<32;})) return {};
    return key;
}

DWORD process(HWND hwnd) {
    DWORD pid{};
    if (hwnd) GetWindowThreadProcessId(hwnd,&pid);
    return pid;
}

bool current(const WindowItem& item) {
    if (!item.handle) return !item.processId && (!item.appId.empty() || !item.exePath.empty());
    return item.processId && process(item.handle)==item.processId && IsWindowVisible(item.handle) &&
           GetAncestor(item.handle,GA_ROOT)==item.handle;
}

// 窗口可为不同配置文件指定不同的任务栏分组。该标识仅用于匹配，绝不拿它启动程序。
std::wstring explicitId(HWND window) {
    ComPtr<IPropertyStore> store;
    if (!window || FAILED(SHGetPropertyStoreForWindow(window,IID_PPV_ARGS(&store))) || !store) return {};
    PROPVARIANT value{};
    std::wstring result;
    if (SUCCEEDED(store->GetValue(PKEY_AppUserModel_ID,&value)) && value.vt==VT_LPWSTR &&
        value.pwszVal && wcsnlen_s(value.pwszVal,2049)<=2048) result=value.pwszVal;
    PropVariantClear(&value);
    return result;
}

std::wstring property(IShellItem2* item,REFPROPERTYKEY key) {
    PWSTR value{};
    if (FAILED(item->GetString(key,&value)) || !value) return {};
    std::unique_ptr<wchar_t,decltype(&CoTaskMemFree)> release(value,CoTaskMemFree);
    return wcsnlen_s(value,2049)<=2048?value:L"";
}

std::wstring targetPath(Text id) {
    // 旧程序的标识可能为「已知文件夹编号 + 文件名」。只解析本机已知目录。
    if (id.size()>39 && id.front()==L'{' && id[37]==L'}' && id[38]==L'\\') {
        GUID folder{};
        if (FAILED(CLSIDFromString(std::wstring(id.substr(0,38)).c_str(),&folder))) return {};
        const GUID local[]{FOLDERID_ProgramFiles,FOLDERID_ProgramFilesX86,FOLDERID_ProgramFilesX64,
            FOLDERID_System,FOLDERID_SystemX86,FOLDERID_Windows,FOLDERID_LocalAppData,FOLDERID_UserProgramFiles};
        if (std::ranges::find(local,folder)==std::end(local)) return {};
        PWSTR dir{};
        if (FAILED(SHGetKnownFolderPath(folder,KF_FLAG_DONT_VERIFY,nullptr,&dir)) || !dir) return {};
        std::unique_ptr<wchar_t,decltype(&CoTaskMemFree)> release(dir,CoTaskMemFree);
        return std::wstring(dir)+std::wstring(id.substr(38));
    }
    // 从系统应用目录反查已注册的桌面程序。拒绝将路径、网址等当作应用标识传入。
    if (id.empty() || id.size()>256 || id.find_first_of(L"\\/:*?\"<>|!")!=id.npos ||
        id==L"." || id==L"..") return {};
    ComPtr<IShellItem2> entry;
    if (FAILED(SHCreateItemInKnownFolder(FOLDERID_AppsFolder,0,std::wstring(id).c_str(),
        IID_PPV_ARGS(&entry))) || !entry || !equal(property(entry.Get(),PKEY_AppUserModel_ID),id)) return {};
    return property(entry.Get(),PKEY_Link_TargetParsingPath);
}

bool linked(IUIAutomationElement* node,HWND hwnd) {
    if (!hwnd) return false;
    ComPtr<IUIAutomationElementArray> targets;
    int count{};
    if (FAILED(node->get_CurrentControllerFor(&targets)) || !targets ||
        FAILED(targets->get_Length(&count)) || count>128) return false;
    for (int i=0;i<count;++i) {
        ComPtr<IUIAutomationElement> target;
        UIA_HWND window{};
        if (SUCCEEDED(targets->GetElement(i,&target)) && target &&
            SUCCEEDED(target->get_CurrentNativeWindowHandle(&window)) && window==hwnd) return true;
    }
    return false;
}

std::wstring take(BSTR value) {
    if (!value) return {};
    const auto size=SysStringLen(value);
    std::wstring result;
    if (size<=4096) result.assign(value,size);
    SysFreeString(value);
    return result;
}

bool read(IUIAutomationElement* node,DWORD shell,bool legacy,HWND window,taskbar::Button& button) {
    int owner{},type{};
    BOOL enabled{};
    if (FAILED(node->get_CachedProcessId(&owner)) || DWORD(owner)!=shell ||
        FAILED(node->get_CachedControlType(&type)) || type!=UIA_ButtonControlTypeId ||
        FAILED(node->get_CachedIsEnabled(&enabled)) || !enabled) return false;
    BSTR cls{},key{},name{};
    node->get_CachedClassName(&cls);
    if (take(cls)!=L"Taskbar.TaskListButtonAutomationPeer" && !legacy) return false;
    node->get_CachedAutomationId(&key);
    node->get_CachedName(&name);
    button.automationId=take(key);
    button.name=take(name);
    if (!identifier(button.automationId).empty()) return true;
    // 传统任务列表可能没有分组标识。此时必须由系统明确指出其控制的窗口。
    button.controlsTarget=legacy && linked(node,window);
    return button.controlsTarget;
}

struct Found {
    ComPtr<IUIAutomationElement> element;
    taskbar::Button identity;
    bool legacy{},ambiguous{};
};

bool stopped(const std::atomic_bool* canceled) {
    return canceled && canceled->load(std::memory_order_relaxed);
}

Found find(IUIAutomation2* api,IUIAutomationCondition* filter,IUIAutomationCacheRequest* cache,
           HWND root,DWORD shell,bool legacy,const WindowItem& item,const std::atomic_bool* canceled) {
    ComPtr<IUIAutomationElement> host;
    ComPtr<IUIAutomationElementArray> nodes;
    int count{};
    if (process(root)!=shell || FAILED(api->ElementFromHandle(root,&host)) || !host ||
        FAILED(host->FindAllBuildCache(TreeScope_Descendants,filter,cache,&nodes)) || !nodes ||
        FAILED(nodes->get_Length(&count)) || count<=0 || count>512) return {};
    std::vector<ComPtr<IUIAutomationElement>> elements;
    std::vector<taskbar::Button> buttons;
    for (int i=0;i<count;++i) {
        if (stopped(canceled)) return {};
        ComPtr<IUIAutomationElement> node;
        if (FAILED(nodes->GetElement(i,&node)) || !node) continue;
        taskbar::Button button;
        if (!read(node.Get(),shell,legacy,item.handle,button)) continue;
        if (item.appId.empty() && !item.exePath.empty()) {
            const auto id=identifier(button.automationId);
            if (!equal(id,item.exePath)) button.exePath=targetPath(id);
        }
        elements.push_back(std::move(node));
        buttons.push_back(std::move(button));
    }
    const int chosen=taskbar::Select(item,buttons);
    if (chosen<0) return {{},{},false,chosen==-2};
    return {elements[chosen],std::move(buttons[chosen]),legacy};
}

bool shellPopupProcess(DWORD pid,DWORD shell) {
    if (pid==shell) return true;
    auto process=OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,FALSE,pid);
    if (!process) return false;
    wchar_t image[1024]{},windows[MAX_PATH]{};
    DWORD length=DWORD(std::size(image));
    const auto ok=QueryFullProcessImageNameW(process,0,image,&length);
    CloseHandle(process);
    const auto size=GetWindowsDirectoryW(windows,MAX_PATH);
    if (!ok || !size || size>=MAX_PATH || !equal(Text(image,length).substr(0,size),windows)) return false;
    const auto tail=Text(image,length).substr(size);
    if (!equal(tail.substr(0,12),L"\\SystemApps\\") && !equal(tail.substr(0,10),L"\\System32\\")) return false;
    const auto file=tail.substr(tail.rfind(L'\\')+1);
    return equal(file,L"ShellExperienceHost.exe") || equal(file,L"ShellHost.exe") ||
           equal(file,L"StartMenuExperienceHost.exe");
}

struct Popups {
    DWORD shell;
    std::array<HWND,64> visible{};
    size_t count{};

    static BOOL CALLBACK collect(HWND hwnd,LPARAM param) {
        auto& self=*reinterpret_cast<Popups*>(param);
        if (!IsWindowVisible(hwnd) || IsIconic(hwnd)) return TRUE;
        wchar_t cls[128]{};
        GetClassNameW(hwnd,cls,128);
        const Text type=cls;
        if (type!=L"Windows.UI.Core.CoreWindow" && type!=L"Xaml_WindowedPopupClass" &&
            type!=L"XamlExplorerHostIslandWindow" && type!=L"Microsoft.UI.Content.PopupWindowSiteBridge" &&
            type!=L"#32768") return TRUE;
        DWORD cloak{};
        RECT r{};
        if ((SUCCEEDED(DwmGetWindowAttribute(hwnd,DWMWA_CLOAKED,&cloak,sizeof(cloak))) && cloak) ||
            !GetWindowRect(hwnd,&r) || IsRectEmpty(&r) || !MonitorFromRect(&r,MONITOR_DEFAULTTONULL) ||
            !shellPopupProcess(process(hwnd),self.shell)) return TRUE;
        self.visible[self.count++]=hwnd;
        return self.count<self.visible.size();
    }

    bool capture() {
        return EnumWindows(collect,reinterpret_cast<LPARAM>(this)) && count<visible.size();
    }
    bool opened() const {
        Popups next{shell};
        if (!next.capture()) return false;
        for (size_t i=0;i<next.count;++i)
            if (std::ranges::find(visible,next.visible[i])==visible.end()) return true;
        return false;
    }
};

BOOL CALLBACK legacyList(HWND window,LPARAM param) {
    wchar_t cls[64]{};
    GetClassNameW(window,cls,64);
    if (Text(cls)!=L"MSTaskListWClass") return TRUE;
    *reinterpret_cast<HWND*>(param)=window;
    return FALSE;
}

bool show(const WindowItem& item,const std::atomic_bool* canceled,bool localOnly,std::wstring& verifiedId) {
    const auto started=GetTickCount64();
    auto selected=item;
    const auto explicitGroup=explicitId(item.handle);
    if (!explicitGroup.empty()) selected.appId=explicitGroup;
    // 窗口本身已提供独立分组或系统确认过的包身份时，本地菜单无需读取任务栏。
    if (item.handle) verifiedId=selected.appId;
    if (localOnly && !verifiedId.empty()) return false;
    const auto shell=process(GetShellWindow());
    const auto bar=FindWindowW(L"Shell_TrayWnd",nullptr);
    if (!shell || process(bar)!=shell || !current(item) || stopped(canceled)) return false;
    ComPtr<IUIAutomation2> api;
    if (FAILED(CoCreateInstance(CLSID_CUIAutomation8,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&api))) ||
        !api || FAILED(api->put_AutoSetFocus(FALSE))) return false;
    api->put_ConnectionTimeout(240);
    api->put_TransactionTimeout(240);
    ComPtr<IUIAutomationCacheRequest> cache;
    ComPtr<IUIAutomationCondition> filter;
    VARIANT button{};
    button.vt=VT_I4;
    button.lVal=UIA_ButtonControlTypeId;
    if (FAILED(api->CreatePropertyCondition(UIA_ControlTypePropertyId,button,&filter)) || !filter ||
        FAILED(api->CreateCacheRequest(&cache)) || !cache) return false;
    for (auto property:{UIA_ClassNamePropertyId,UIA_AutomationIdPropertyId,UIA_NamePropertyId,
                        UIA_ProcessIdPropertyId,UIA_IsEnabledPropertyId,UIA_ControlTypePropertyId})
        if (FAILED(cache->AddProperty(property))) return false;
    std::vector<HWND> bars{bar};
    for (HWND other{};(other=FindWindowExW(nullptr,other,L"Shell_SecondaryTrayWnd",nullptr));) {
        if (process(other)!=shell) continue;
        if (item.monitor && MonitorFromWindow(other,MONITOR_DEFAULTTONULL)==item.monitor)
            bars.insert(bars.begin(),other);
        else bars.push_back(other);
    }
    for (auto taskbar:bars) {
        if (stopped(canceled)) return false;
        // 任务栏隐藏时，外层窗口可返回空树，遍历该栏所有合成桥以兼容多桥布局。
        Found found;
        HWND bridge{};
        bool anyBridge=false;
        while ((bridge=FindWindowExW(taskbar,bridge,L"Windows.UI.Composition.DesktopWindowContentBridge",nullptr))) {
            anyBridge=true;
            found=find(api.Get(),filter.Get(),cache.Get(),bridge,shell,false,selected,canceled);
            if (found.ambiguous) {verifiedId.clear();return false;}
            if (found.element) break;
        }
        if (!found.element && (!anyBridge || IsWindowVisible(taskbar)) && !stopped(canceled)) {
            found=find(api.Get(),filter.Get(),cache.Get(),taskbar,shell,false,selected,canceled);
            if (found.ambiguous) {verifiedId.clear();return false;}
        }
        if (!found.element && !stopped(canceled)) {
            HWND list{};
            EnumChildWindows(taskbar,legacyList,reinterpret_cast<LPARAM>(&list));
            if (list) found=find(api.Get(),filter.Get(),cache.Get(),list,shell,true,selected,canceled);
            if (found.ambiguous) {verifiedId.clear();return false;}
        }
        if (!found.element) continue;
        // 重新取当前属性，拒绝窗口复用、分组变化和失效节点。绝不调用默认单击操作。
        verifiedId.clear();
        ComPtr<IUIAutomationElement> fresh;
        ComPtr<IUIAutomationElement3> context;
        taskbar::Button identity;
        BOOL same{};
        if (FAILED(found.element->BuildUpdatedCache(cache.Get(),&fresh)) || !fresh ||
            FAILED(api->CompareElements(found.element.Get(),fresh.Get(),&same)) || !same ||
            !read(fresh.Get(),shell,found.legacy,item.handle,identity) ||
            identity.automationId!=found.identity.automationId || identity.name!=found.identity.name ||
            identity.controlsTarget!=found.identity.controlsTarget || !current(item) ||
            process(taskbar)!=shell || explicitId(item.handle)!=explicitGroup)
            return false;
        verifiedId=identifier(identity.automationId);
        if (verifiedId.empty()) verifiedId=selected.appId;
        if (localOnly || FAILED(fresh.As(&context)) || !context) return false;
        Popups before{shell};
        // 给系统响应和核验弹窗留足时间。界面即将回退时不能再发出延迟的请求。
        if (!before.capture() || !current(item) || process(taskbar)!=shell || GetTickCount64()-started>240)
            return false;
        return taskbar::Request(canceled,[&] {
            const auto result=context->ShowContextMenu();
            return result==S_OK || result==UIA_E_TIMEOUT;
        },[&] {return before.opened();},Sleep);
    }
    return false;
}

bool historyAllowed() {
    if (SHRestricted(REST_NORECENTDOCSHISTORY) || SHRestricted(REST_NORECENTDOCSMENU)) return false;
    DWORD enabled{},size=sizeof(enabled);
    const auto status=RegGetValueW(HKEY_CURRENT_USER,
        L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Advanced",L"Start_TrackDocs",
        RRF_RT_REG_DWORD,nullptr,&enabled,&size);
    return status==ERROR_FILE_NOT_FOUND || status==ERROR_PATH_NOT_FOUND || (status==ERROR_SUCCESS && enabled);
}

constexpr UINT maxDocuments=6;
std::vector<std::wstring> readList(IApplicationDocumentLists* source,APPDOCLISTTYPE type,
                                   const std::atomic_bool* canceled) {
    std::vector<std::wstring> paths;
    ComPtr<IObjectArray> entries;
    UINT count{};
    if (stopped(canceled) || source->GetList(type,maxDocuments,IID_PPV_ARGS(&entries))!=S_OK ||
        !entries || FAILED(entries->GetCount(&count))) return {};
    for (UINT i=0;i<std::min(count,maxDocuments) && !stopped(canceled);++i) {
        ComPtr<IShellItem> item;
        ComPtr<IShellLinkW> shortcut;
        // 不解析快捷方式、命令参数或自定义任务。只向系统询问文件系统路径。
        if (FAILED(entries->GetAt(i,IID_PPV_ARGS(&item))) || !item || SUCCEEDED(item.As(&shortcut))) continue;
        PWSTR raw{};
        if (FAILED(item->GetDisplayName(SIGDN_FILESYSPATH,&raw)) || !raw) continue;
        std::unique_ptr<wchar_t,decltype(&CoTaskMemFree)> release(raw,CoTaskMemFree);
        if (wcsnlen_s(raw,2049)<=2048) paths.emplace_back(raw);
    }
    return paths;
}

std::vector<TaskbarDocument> documents(const std::wstring& id,const std::atomic_bool* canceled) {
    // 省略身份会退回到当前进程的记录，不允许以此替代选中的应用。
    if (id.empty() || stopped(canceled) || !historyAllowed()) return {};
    ComPtr<IApplicationDocumentLists> lists;
    if (FAILED(CoCreateInstance(CLSID_ApplicationDocumentLists,nullptr,CLSCTX_INPROC_SERVER,
        IID_PPV_ARGS(&lists))) || !lists || lists->SetAppID(id.c_str())!=S_OK) return {};
    const auto recent=readList(lists.Get(),ADLT_RECENT,canceled);
    const auto frequent=readList(lists.Get(),ADLT_FREQUENT,canceled);
    if (stopped(canceled)) return {};
    return taskbar::Documents(recent,frequent);
}

bool deviceName(Text part) {
    auto stem=part.substr(0,part.find(L'.'));
    while (stem.ends_with(L' ')) stem.remove_suffix(1);
    if (stem.size()==4 && (equal(stem.substr(0,3),L"COM") || equal(stem.substr(0,3),L"LPT")))
        return Text(L"0123456789¹²³").find(stem.back())!=Text::npos;
    return equal(stem,L"CON") || equal(stem,L"PRN") || equal(stem,L"AUX") ||
           equal(stem,L"NUL") || equal(stem,L"CONIN$") || equal(stem,L"CONOUT$");
}

TaskbarResult request(const WindowItem& item,const std::atomic_bool* canceled,
                      bool localOnly,bool readDocuments) noexcept {
    if (stopped(canceled) || !current(item)) return {};
    const auto hr=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
    if (FAILED(hr) && hr!=RPC_E_CHANGED_MODE) return {};
    TaskbarResult result;
    try {
        std::wstring id;
        result.shown=show(item,canceled,localOnly,id);
        if (readDocuments && !result.shown && !id.empty() && !stopped(canceled) && current(item)) {
            result.documents=documents(id,canceled);
            if (stopped(canceled) || !current(item)) result.documents.clear();
        }
    } catch (...) {}
    if (SUCCEEDED(hr)) CoUninitialize();
    return result;
}
}

bool IsTaskbarDocument(const std::wstring& path) noexcept {
    const Text value=path;
    if (value.size()<6 || value.size()>2048 || value.substr(1,2)!=L":\\" ||
        !((value[0]>=L'A' && value[0]<=L'Z') || (value[0]>=L'a' && value[0]<=L'z')) ||
        value.find_first_of(L":/\"<>|?*",3)!=value.npos) return false;
    const auto dot=value.rfind(L'.');
    if (dot==value.npos || dot<=value.rfind(L'\\')+1) return false;
    constexpr Text extensions[]{L".txt",L".md",L".log",L".pdf",L".rtf",L".docx",L".xlsx",L".pptx",
        L".csv",L".tsv",L".odt",L".ods",L".odp",L".epub"};
    if (std::ranges::none_of(extensions,[&](auto ext) {return equal(ext,value.substr(dot));})) return false;
    for (size_t i=3;i<value.size();++i) {
        const auto c=value[i];
        if (c<32 || (c>=127 && c<=159) || (c>=0x2028 && c<=0x202e) ||
            (c>=0x2066 && c<=0x2069) || IS_LOW_SURROGATE(c)) return false;
        if (IS_HIGH_SURROGATE(c) && (++i==value.size() || !IS_LOW_SURROGATE(value[i]))) return false;
    }
    const wchar_t drive[]{value[0],L':',0},root[]{value[0],L':',L'\\',0};
    wchar_t device[512]{};
    if (!QueryDosDeviceW(drive,device,512) || !Text(device).starts_with(L"\\Device\\HarddiskVolume") ||
        GetDriveTypeW(root)!=DRIVE_FIXED) return false;
    // 逐级检查目录属性，遇到目录联接等立即停止，避免跟随链接去访问网络或下载占位文件。
    wchar_t prefix[2049]{};
    std::copy(value.begin(),value.end(),prefix);
    constexpr DWORD excluded=FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_OFFLINE | FILE_ATTRIBUTE_DEVICE |
        FILE_ATTRIBUTE_RECALL_ON_OPEN | FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS;
    size_t start=3;
    for (size_t i=3;i<=value.size();++i) {
        if (i<value.size() && value[i]!=L'\\') continue;
        const auto part=value.substr(start,i-start);
        if (part.empty() || part.size()>255 || part.back()==L' ' || part.back()==L'.' || deviceName(part))
            return false;
        prefix[i]=0;
        const auto attr=GetFileAttributesW(prefix);
        if (attr==INVALID_FILE_ATTRIBUTES || (attr&excluded)) return false;
        if (i==value.size()) return !(attr&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_HIDDEN|
                                            FILE_ATTRIBUTE_SYSTEM|FILE_ATTRIBUTE_TEMPORARY));
        if (!(attr&FILE_ATTRIBUTE_DIRECTORY)) return false;
        prefix[i]=L'\\';
        start=i+1;
    }
    return false;
}

std::vector<TaskbarDocument> taskbar::Documents(std::span<const std::wstring> recent,
                                                std::span<const std::wstring> frequent) {
    std::vector<TaskbarDocument> result;
    auto append=[&](std::span<const std::wstring> paths,bool often) {
        for (const auto& path:paths.first(std::min<size_t>(paths.size(),maxDocuments))) {
            if (std::ranges::any_of(result,[&](const auto& d){return equal(d.path,path);}) ||
                !IsTaskbarDocument(path)) continue;
            result.push_back({path.substr(path.rfind(L'\\')+1),path,often});
        }
    };
    append(recent,false);
    const auto firstFrequent=result.size();
    append(frequent,true);
    // 两组有重叠时优先列为最近项目。为独有的常用项目留两个位置，其余空位互补。
    const auto recentLimit=maxDocuments-std::min<size_t>(2,result.size()-firstFrequent);
    if (firstFrequent>recentLimit) result.erase(result.begin()+recentLimit,result.begin()+firstFrequent);
    if (result.size()>maxDocuments) result.resize(maxDocuments);
    return result;
}

int taskbar::Select(const WindowItem& item,std::span<const Button> buttons) {
    int match=-1,best=0;
    for (size_t i=0;i<buttons.size();++i) {
        const auto& button=buttons[i];
        const auto id=identifier(button.automationId);
        const bool linked=item.handle && button.controlsTarget;
        const bool identity=!item.appId.empty()?equal(id,item.appId):
            equal(id,item.exePath) || (!id.empty() && equal(button.exePath,item.exePath));
        if (!identity && !(linked && id.empty())) continue;
        const int score=1+2*int(linked)+int(item.handle && !item.title.empty() && button.name==item.title);
        if (score>best) {best=score;match=int(i);}
        else if (score==best) match=-2;
    }
    return match;
}

bool ShowTaskbarMenu(const WindowItem& item,const std::atomic_bool* canceled) noexcept {
    return request(item,canceled,false,false).shown;
}

TaskbarResult RequestTaskbarMenu(const WindowItem& item,const std::atomic_bool* canceled,
                                 bool localOnly) noexcept {
    return request(item,canceled,localOnly,true);
}
} // namespace lume
