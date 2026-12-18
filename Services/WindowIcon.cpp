#include "WindowIcon.h"
#include <shlobj.h>
#include <shellapi.h>
#include <propkey.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <cstring>
#include <mutex>
#include <vector>

namespace lume::window_icon {
namespace {
using Text=std::wstring_view;
constexpr int iconSize=128;

bool Equal(Text a,Text b) {
    return !a.empty() && a.size()==b.size() &&
        CompareStringOrdinal(a.data(),int(a.size()),b.data(),int(b.size()),TRUE)==CSTR_EQUAL;
}
bool Ends(Text path,Text suffix) {
    return path.size()>=suffix.size() && Equal(path.substr(path.size()-suffix.size()),suffix);
}
bool Device(Text part) {
    auto stem=part.substr(0,part.find(L'.'));
    while (stem.ends_with(L' ')) stem.remove_suffix(1);
    if (stem.size()==4 && (Equal(stem.substr(0,3),L"COM") || Equal(stem.substr(0,3),L"LPT")))
        return Text(L"0123456789¹²³").find(stem.back())!=Text::npos;
    return Equal(stem,L"NUL") || Equal(stem,L"CON") || Equal(stem,L"AUX") || Equal(stem,L"PRN") ||
           Equal(stem,L"CONIN$") || Equal(stem,L"CONOUT$");
}
bool Absolute(Text path) {
    if (path.size()<4 || path.size()>2048 || path.substr(1,2)!=L":\\" ||
        !((path.front()>=L'A' && path.front()<=L'Z') || (path.front()>=L'a' && path.front()<=L'z')) ||
        path.find_first_of(L":/*?\"|<>",3)!=Text::npos ||
        std::ranges::any_of(path,[](wchar_t c){return c<32;})) return false;
    path.remove_prefix(3);
    for (;;) {
        const auto slash=path.find(L'\\');
        const auto part=path.substr(0,slash);
        if (part.empty() || part.size()>255 || part.back()==L'.' || part.back()==L' ' || Device(part)) return false;
        if (slash==Text::npos) return true;
        path.remove_prefix(slash+1);
    }
}

// 仅接收浏览器自己给窗口登记的图标。无需枚举浏览器目录或读取账号配置。
bool BrowserIcon(Text image,Text path,Text local) {
    if (!Absolute(local) || !Equal(path.substr(0,local.size()),local)) return false;
    path.remove_prefix(local.size());
    struct Browser { Text folder,exe; };
    constexpr Browser browsers[]{
        {L"\\Google\\Chrome",L"chrome.exe"},{L"\\Google\\Chrome Beta",L"chrome.exe"},
        {L"\\Google\\Chrome Dev",L"chrome.exe"},{L"\\Google\\Chrome SxS",L"chrome.exe"},
        {L"\\Chromium",L"chrome.exe"},{L"\\Microsoft\\Edge",L"msedge.exe"},
        {L"\\Microsoft\\Edge Beta",L"msedge.exe"},{L"\\Microsoft\\Edge Dev",L"msedge.exe"},
        {L"\\Microsoft\\Edge SxS",L"msedge.exe"},{L"\\BraveSoftware\\Brave-Browser",L"brave.exe"}
    };
    for (const auto& [folder,exe]:browsers) {
        if (!Equal(path.substr(0,folder.size()),folder)) continue;
        const auto install=std::wstring(folder)+L"\\Application\\"+std::wstring(exe);
        if (!Ends(image,install)) continue;
        constexpr Text data=L"\\User Data\\";
        if (!Equal(path.substr(folder.size(),data.size()),data)) continue;
        const auto file=path.substr(folder.size()+data.size());
        const auto split=file.find(L'\\');
        return split!=Text::npos && split==file.rfind(L'\\');
    }
    return false;
}

// 从盘符开始检查，避免通过目录联接、符号链接或云占位文件发起外部访问。
bool LocalFile(std::wstring path,bool icon) {
    if (!Absolute(path)) return false;
    const wchar_t drive[]{path[0],L':',L'\\',0};
    if (GetDriveTypeW(drive)!=DRIVE_FIXED) return false;
    constexpr DWORD skip=FILE_ATTRIBUTE_REPARSE_POINT|FILE_ATTRIBUTE_OFFLINE|
        FILE_ATTRIBUTE_RECALL_ON_OPEN|FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS;
    for (size_t i=3;i<=path.size();++i) {
        if (i<path.size() && path[i]!=L'\\') continue;
        if (i<path.size()) path[i]=0;
        WIN32_FILE_ATTRIBUTE_DATA attrs{};
        if (!GetFileAttributesExW(path.c_str(),GetFileExInfoStandard,&attrs) || (attrs.dwFileAttributes&skip))
            return false;
        if (i==path.size()) return !(attrs.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY) &&
            (!icon || (!attrs.nFileSizeHigh && attrs.nFileSizeLow && attrs.nFileSizeLow<=4*1024*1024));
        if (!(attrs.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY)) return false;
        path[i]=L'\\';
    }
    return false;
}

std::wstring Property(IPropertyStore* store,REFPROPERTYKEY key) {
    PROPVARIANT value{};
    std::wstring text;
    if (SUCCEEDED(store->GetValue(key,&value)) && value.vt==VT_LPWSTR && value.pwszVal &&
        wcsnlen_s(value.pwszVal,2065)<=2064) text=value.pwszVal;
    PropVariantClear(&value);
    return text;
}

std::wstring LocalData() {
    PWSTR path{};
    if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData,KF_FLAG_DONT_VERIFY,nullptr,&path)) || !path) return {};
    std::unique_ptr<wchar_t,decltype(&CoTaskMemFree)> release(path,CoTaskMemFree);
    return path;
}

Icon Extract(const std::wstring& path,int index) {
    HICON icon{};
    if (PrivateExtractIconsW(path.c_str(),index,iconSize,iconSize,&icon,nullptr,1,0)!=1 || !icon) return {};
    return Icon(icon,DestroyIcon);
}

// 系统设置可执行文件内的旧图标带蓝色底板。读取设置包为任务栏提供的透明齿轮。
Icon SettingsLogo(const std::wstring& path) {
    if (!LocalFile(path,true)) return {};
    const auto file=CreateFileW(path.c_str(),GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_DELETE,nullptr,
                                OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
    if (file==INVALID_HANDLE_VALUE) return {};
    std::unique_ptr<void,decltype(&CloseHandle)> close(file,CloseHandle);
    LARGE_INTEGER length{};
    if (!GetFileSizeEx(file,&length) || length.QuadPart<8 || length.QuadPart>4*1024*1024) return {};
    std::vector<BYTE> bytes(length.LowPart);
    DWORD read{};
    if (!ReadFile(file,bytes.data(),length.LowPart,&read,nullptr) || read!=length.LowPart) return {};
    const auto icon=CreateIconFromResourceEx(bytes.data(),read,TRUE,0x30000,iconSize,iconSize,LR_DEFAULTCOLOR);
    return icon?Icon(icon,DestroyIcon):Icon{};
}

Icon TaskbarIcon(const Request& job,Source& source) {
    if (job.image.empty()) return {};
    Microsoft::WRL::ComPtr<IPropertyStore> store;
    if (FAILED(SHGetPropertyStoreForWindow(job.window,IID_PPV_ARGS(&store))) || !store) return {};
    // 系统设置在最小化时可能将应用子窗口从宿主移走，只剩任务栏登记的包身份。
    // 必须同时核对系统目录、宿主进程、顶层窗口类及固定包名，不能以标题猜测。
    constexpr Text host=LR"(\ApplicationFrameHost.exe)";
    if (Ends(job.image,host)) {
        wchar_t directory[MAX_PATH]{},name[80]{};
        const auto n=GetSystemDirectoryW(directory,MAX_PATH);
        if (n && n<MAX_PATH && Equal(Text(job.image).substr(0,job.image.size()-host.size()),Text(directory,n)) &&
            GetClassNameW(job.window,name,80) && !wcscmp(name,L"ApplicationFrameWindow") &&
            Equal(Property(store.Get(),PKEY_AppUserModel_ID),settingsPackage)) {
            if (auto gear=SystemSettings({},settingsPackage)) {
                source=Source::SettingsFrame;
                return gear;
            }
        }
    }
    const auto value=Property(store.Get(),PKEY_AppUserModel_RelaunchIconResource);
    if (value.empty() || Property(store.Get(),PKEY_AppUserModel_ID).empty()) return {};
    const auto resource=Resolve(job.image,value,LocalData());
    if (!resource || !LocalFile(resource->path,resource->index==0)) return {};
    auto icon=Extract(resource->path,resource->index);
    if (icon) source=Source::Taskbar;
    return icon;
}

Icon Provided(HWND window) {
    // 只在后台限时查询。保留跨进程窗口提供的图标副本，不释放对方的句柄。
    if (IsHungAppWindow(window)) return {};
    const auto largeIcon=GetClassLongPtrW(window,GCLP_HICON);
    const auto smallIcon=GetClassLongPtrW(window,GCLP_HICONSM);
    for (const auto kind:{ICON_BIG,ICON_SMALL}) {
        DWORD_PTR value{};
        if (!SendMessageTimeoutW(window,WM_GETICON,kind,192,SMTO_BLOCK|SMTO_ABORTIFHUNG|SMTO_ERRORONEXIT,
                                24,&value)) break;
        const auto source=reinterpret_cast<HICON>(value);
        if (source && value!=largeIcon && value!=smallIcon && source!=LoadIconW(nullptr,IDI_APPLICATION))
            if (auto copy=CopyIcon(source)) return Icon(copy,DestroyIcon);
    }
    return {};
}

bool SameImage(HICON a,HICON b) {
    if (!a || !b) return false;
    if (a==b) return true;
    BITMAPINFO info{};
    auto& header=info.bmiHeader;
    header.biSize=sizeof(header);
    header.biWidth=iconSize;
    header.biHeight=-iconSize;
    header.biPlanes=1;
    header.biBitCount=32;
    void* pixels{};
    const auto dc=CreateCompatibleDC(nullptr);
    if (!dc) return false;
    const auto surface=CreateDIBSection(dc,&info,DIB_RGB_COLORS,&pixels,nullptr,0);
    bool equal=false;
    if (surface && pixels) {
        const auto old=SelectObject(dc,surface);
        std::vector<DWORD> buffer(static_cast<size_t>(iconSize)*iconSize);
        const size_t bytes=buffer.size()*sizeof(DWORD);
        const auto draw=[&](HICON icon) {
            std::memset(pixels,0,bytes);
            return DrawIconEx(dc,0,0,icon,iconSize,iconSize,0,nullptr,DI_NORMAL) && GdiFlush();
        };
        if (old && draw(a)) {
            std::memcpy(buffer.data(),pixels,bytes);
            equal=draw(b) && !std::memcmp(buffer.data(),pixels,bytes);
        }
        if (old) SelectObject(dc,old);
    }
    if (surface) DeleteObject(surface);
    DeleteDC(dc);
    return equal;
}

bool Current(const Request& job) {
    DWORD pid{};
    return job.window && job.thread && job.pid && GetWindowThreadProcessId(job.window,&pid)==job.thread &&
           job.pid==pid && IsWindowVisible(job.window) && GetAncestor(job.window,GA_ROOT)==job.window;
}

Result Load(const Request& job) {
    Result result{job.window,job.pid,job.thread,job.ticket};
    if (!Current(job)) return result;
    auto icon=SystemSettings(job.image,job.appId);
    if (icon) result.source=Source::Package;
    else {
        icon=TaskbarIcon(job,result.source);
        if (!icon && (icon=Provided(job.window))) result.source=Source::Window;
        if (!icon && job.needDefault && LocalFile(job.image,false) && (icon=Extract(job.image,0)))
            result.source=Source::Executable;
    }
    if (icon && Current(job))
        result.icon=SameImage(icon.get(),job.previous.get())?job.previous:std::move(icon);
    return result;
}
} // namespace

Icon SystemSettings(Text image,Text appId) {
    constexpr Text suffix=LR"(\ImmersiveControlPanel\SystemSettings.exe)";
    const bool verified=Equal(appId,settingsPackage);
    if (!verified && !Ends(image,suffix)) return {};
    wchar_t windows[MAX_PATH]{};
    const auto length=GetSystemWindowsDirectoryW(windows,MAX_PATH);
    if (!length || length>=MAX_PATH) return {};
    if (!verified && !Equal(image.substr(0,image.size()-suffix.size()),Text(windows,length))) return {};
    // 包资源固定，仅在成功读取后缓存，避免更新期间短暂锁文件导致永久为空。
    static std::mutex cacheLock;
    static Icon cached;
    {
        std::lock_guard lock(cacheLock);
        if (cached) return cached;
    }
    const auto root=std::wstring(windows,length)+LR"(\ImmersiveControlPanel\images\)";
    for (const auto* file:{L"logo.targetsize-256_altform-unplated.png",
                           L"logo.targetsize-96_altform-unplated.png",L"logo.png"})
        if (auto logo=SettingsLogo(root+file)) {
            std::lock_guard lock(cacheLock);
            if (!cached) cached=logo;
            return cached;
        }
    return {};
}

std::optional<Resource> Resolve(Text image,Text value,Text localData) {
    const auto comma=value.rfind(L',');
    if (comma==Text::npos || !Absolute(image) || !Ends(image,L".exe")) return {};
    auto path=value.substr(0,comma);
    if (path.size()>=2 && path.front()==L'"' && path.back()==L'"') path=path.substr(1,path.size()-2);
    if (!Absolute(path)) return {};
    auto number=value.substr(comma+1);
    const bool negative=number.starts_with(L'-');
    if (negative) number.remove_prefix(1);
    if (number.empty() || number.size()>5) return {};
    int index{};
    for (wchar_t digit:number) {
        if (digit<L'0' || digit>L'9') return {};
        index=index*10+digit-L'0';
    }
    if (index>65535) return {};
    // 程序本身的默认图标优先级低于窗口专用图标。只在这里提前取非默认的内嵌资源。
    if (index && Equal(image,path)) return Resource{std::wstring(path),negative?-index:index};
    if (index || !Ends(path,L".ico")) return {};
    const auto dir=image.substr(0,image.rfind(L'\\'));
    if ((dir.size()>2 && Equal(path.substr(0,path.rfind(L'\\')),dir)) ||
        BrowserIcon(image,path,localData)) return Resource{std::wstring(path),0};
    return {};
}

Queue::~Queue() {
    if (!work_) return;
    stop_=true;
    WaitForThreadpoolWorkCallbacks(work_,TRUE);
    CloseThreadpoolWork(work_);
}

bool Queue::Start(HWND target,UINT message) {
    DWORD pid{};
    if (work_ || !message || !GetWindowThreadProcessId(target,&pid) || pid!=GetCurrentProcessId()) return false;
    target_=target;
    message_=message;
    work_=CreateThreadpoolWork(Run,this,nullptr);
    return work_!=nullptr;
}

void Queue::Submit(std::vector<Request> jobs) {
    if (!work_ || jobs.empty()) return;
    std::lock_guard lock(mutex_);
    if (jobs_.empty()) jobs_.swap(jobs);
    else jobs_.insert(jobs_.end(),std::make_move_iterator(jobs.begin()),std::make_move_iterator(jobs.end()));
    if (!running_) {
        running_=true;
        SubmitThreadpoolWork(work_);
    }
}

std::vector<Result> Queue::Take() {
    std::lock_guard lock(mutex_);
    notified_=false;
    std::vector<Result> results;
    results.swap(ready_);
    return results;
}

void CALLBACK Queue::Run(PTP_CALLBACK_INSTANCE,void* context,PTP_WORK) {
    const auto apartment=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
    static_cast<Queue*>(context)->Drain();
    if (SUCCEEDED(apartment)) CoUninitialize();
}

void Queue::Drain() {
    while (!stop_) {
        std::vector<Request> batch;
        {
            std::lock_guard lock(mutex_);
            if (jobs_.empty()) {running_=false;return;}
            batch.swap(jobs_);
        }
        bool changed=false;
        for (const auto& job:batch) {
            if (stop_) return;
            auto result=Load(job);
            changed|=result.icon && result.icon!=job.previous;
            std::lock_guard lock(mutex_);
            ready_.push_back(std::move(result));
        }
        std::lock_guard lock(mutex_);
        if (changed && !notified_ && !stop_) notified_=PostMessageW(target_,message_,0,0)!=FALSE;
    }
}
} // namespace lume::window_icon
