#include "Services/WindowIcon.h"
#include "Services/WindowService.h"
#include "src/DockArt.h"
#include <shlobj.h>
#include <shellapi.h>
#include <gdiplus.h>
#include <propkey.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <set>
#include <source_location>
#include <stdexcept>

namespace {
using namespace lume::window_icon;

void require(bool ok,std::source_location at=std::source_location::current()) {
    if (!ok) throw std::runtime_error("窗口图标测试失败，第 "+std::to_string(at.line())+" 行");
}

void paths() {
    constexpr wchar_t image[]=LR"(C:\Program Files\Google\Chrome\Application\chrome.exe)";
    constexpr wchar_t local[]=LR"(C:\Users\Test\AppData\Local)";
    const auto folder=std::wstring(local)+LR"(\Google\Chrome\User Data\Profile 1\)";
    const auto file=folder+L"Google Profile.ico";
    const auto profile=Resolve(image,file+L",0",local);
    require(profile && profile->path==file && !profile->index);
    require(Resolve(image,L"\""+file+L"\",0",local).has_value());
    const auto own=Resolve(image,std::wstring(image)+L",-123",local);
    require(own && own->index==-123 && own->path==image);
    require(!Resolve(image,std::wstring(image)+L",0",local));
    require(!Resolve(L"C:\\Other\\editor.exe",file+L",0",local));
    require(!Resolve(image,file+L",0",L"C:\\Other"));
    for (const auto* tail:{L"Google Profile.ico",L"Google Profile.ico,1",L"Google Profile.dll,-1",
            L"Google Profile.ico,0 --open",L"folder\\icon.ico,0",L"..\\icon.ico,0",L"item:icon.ico,0",
            L"COM1.ico,0",L"aux.ico,0",L"icon.ico,65536"})
        require(!Resolve(image,folder+tail,local));
    for (const auto* path:{LR"(\\server\shared\item.ico,0)",LR"(\\?\C:\Items\item.ico,0)",
            L"https://example.invalid/icon.ico,0",L"relative.ico,0",L"D:\\Other\\item.ico,0",
            L"%LOCALAPPDATA%\\icon.ico,0",L"C:\\Windows\\System32\\shell32.dll,-42"})
        require(!Resolve(image,path,local));
}

void checkStart(const lume::DockTile& start,const std::filesystem::path& logo,int side) {
    require(start.size==side*5/4);
    require(std::ranges::any_of(start.full,[](auto p){return p>>24;}));
    for (int y=0;y<start.size;++y) for (int x=0;x<start.size;++x) {
        const int edge=std::min({x,y,start.size-x-1,start.size-y-1});
        if (edge<side/8) require(!start.full[y*start.size+x]);
    }
    if (!std::filesystem::exists(logo)) return;
    Gdiplus::Bitmap source(logo.c_str());
    require(source.GetLastStatus()==Gdiplus::Ok);
    auto native=[&](int x,int y) {
        Gdiplus::Color color;
        require(source.GetPixel(x,y,&color)==Gdiplus::Ok);
        return color.GetValue();
    };
    if (source.GetWidth()!=96 || source.GetHeight()!=96 || native(8,8)!=0xff0078d4 ||
        native(87,87)!=0xff0078d4 || (native(48,24)>>24) || (native(24,48)>>24)) return;
    // 原生任务栏的 48 像素图标。检查各格的亮暗端、透明间隔和外缘，不允许投影泄漏。
    auto transparent=[](const auto& pixels,int size) {
        const int unit=size/60,margin=7*unit;
        auto blank=[&](int n) {return n<margin || n>=size-margin ||
            (n>=size/2-unit && n<size/2+unit);};
        for (int y=0;y<size;++y) for (int x=0;x<size;++x) {
            if (blank(x) || blank(y)) require(!pixels[y*size+x]);
        }
    };
    transparent(start.full,start.size);
    transparent(start.half,start.size/2);
    auto check=[&](int x,int y,unsigned expected) {
        auto map=[&](int n) {return side/8+(2*n+1)*side/96;};
        const auto actual=start.full[map(y)*start.size+map(x)];
        require((actual>>24)==255);
        for (int k:{0,8,16}) require(std::abs(int((actual>>k)&255)-int((expected>>k)&255))<=3);
    };
    check(2,2,0x4cd1ff);   check(22,22,0x25a3e9);
    check(25,2,0x2daded);  check(46,22,0x0d86db);
    check(2,25,0x25a4e8);  check(22,46,0x0078d3);
    check(26,25,0x0f89dd); check(45,45,0x0078d3);
}

void dockIcons() {
    using lume::Action;
    using lume::DockArt;
    using lume::DockTile;
    struct GraphicsScope {
        ULONG_PTR token{};
        GraphicsScope() {
            Gdiplus::GdiplusStartupInput input;
            require(Gdiplus::GdiplusStartup(&token,&input,nullptr)==Gdiplus::Ok);
        }
        ~GraphicsScope() {Gdiplus::GdiplusShutdown(token);}
    } graphics;
    wchar_t windows[MAX_PATH]{},system[MAX_PATH]{};
    require(GetSystemWindowsDirectoryW(windows,MAX_PATH) && GetSystemDirectoryW(system,MAX_PATH));
    const auto explorer=std::filesystem::path(windows)/L"explorer.exe";
    const auto resources=std::filesystem::path(system)/L"imageres.dll";
    const auto logo=std::filesystem::path(system)/L"@WLOGO_96x96.png";
    SHSTOCKICONINFO trash{sizeof(trash)},app{sizeof(app)},folder{sizeof(folder)};
    require(SUCCEEDED(SHGetStockIconInfo(SIID_RECYCLER,SHGSI_ICONLOCATION,&trash)));
    require(SUCCEEDED(SHGetStockIconInfo(SIID_APPLICATION,SHGSI_ICONLOCATION,&app)));
    require(SUCCEEDED(SHGetStockIconInfo(SIID_FOLDER,SHGSI_ICONLOCATION,&folder)));

    DockArt cache;
    for (int dpi:{96,144,192}) {
        const int side=dpi==96?96:dpi==144?128:160;
        auto same=[&](Action action,const std::filesystem::path& file,int index) {
            HICON image{};
            if (PrivateExtractIconsW(file.c_str(),index,side,side,&image,nullptr,1,0)!=1 || !image) return false;
            Icon owner(image,DestroyIcon);
            DockTile expected;
            expected.Build(Action::Switch,image,side);
            const auto& actual=cache.Get(action,nullptr,dpi);
            require(actual.full==expected.full && actual.half==expected.half);
            return true;
        };
        // 系统版本缺少某项资源时仍可使用系统文件夹或窗口切换器。
        require(same(Action::Directory,explorer,0) || same(Action::Directory,folder.szPath,folder.iIcon));
        require(same(Action::Trash,trash.szPath,trash.iIcon));
        require(same(Action::Switch,app.szPath,app.iIcon));
        require(same(Action::Downloads,resources,-184) || same(Action::Downloads,folder.szPath,folder.iIcon));
        require(same(Action::Mission,resources,-1021) || same(Action::Mission,explorer,-258));
        const auto& start=cache.Get(Action::Start,nullptr,dpi);
        checkStart(start,logo,dpi==96?96:192);
        require(start.full!=cache.Get(Action::Switch,nullptr,dpi).full);
        const auto icon=LoadIconW(nullptr,IDI_WARNING);
        require(cache.Get(Action::Switch,icon,dpi).full!=cache.Get(Action::Switch,nullptr,dpi).full);
    }
}

constexpr UINT ready=WM_APP+1;
struct Host {
    HWND handle=CreateWindowW(L"STATIC",L"",0,0,0,0,0,HWND_MESSAGE,nullptr,nullptr,nullptr);
    Queue queue;
    Host() {require(handle && !queue.Start(nullptr,0) && queue.Start(handle,ready));}
    ~Host() {DestroyWindow(handle);}
    std::vector<Result> wait(size_t expected,bool notify=true) {
        std::vector<Result> results;
        const auto end=GetTickCount64()+4000;
        int count{};
        do {
            MSG msg{};
            while (PeekMessageW(&msg,nullptr,0,0,PM_REMOVE)) {
                if (msg.hwnd==handle && msg.message==ready) ++count;
                else DispatchMessageW(&msg);
            }
            if (count || !notify) {
                auto batch=queue.Take();
                results.insert(results.end(),batch.begin(),batch.end());
            }
            if (results.size()==expected) break;
            MsgWaitForMultipleObjects(0,nullptr,FALSE,5,QS_ALLINPUT);
        } while (GetTickCount64()<end);
        require(results.size()==expected && count==int(notify));
        return results;
    }
};

// 只比较绘制结果，测试日志不输出源图像、标识或路径。
std::vector<DWORD> pixels(HICON icon) {
    BITMAPINFO info{};
    info.bmiHeader={sizeof(BITMAPINFOHEADER),32,-32,1,32,BI_RGB};
    void* data{};
    const auto dc=CreateCompatibleDC(nullptr);
    const auto surface=CreateDIBSection(dc,&info,DIB_RGB_COLORS,&data,nullptr,0);
    require(icon && dc && surface && data);
    const auto old=SelectObject(dc,surface);
    std::memset(data,0,32*32*4);
    require(DrawIconEx(dc,0,0,icon,32,32,0,nullptr,DI_NORMAL) && GdiFlush());
    std::vector<DWORD> image(static_cast<DWORD*>(data),static_cast<DWORD*>(data)+32*32);
    SelectObject(dc,old);
    DeleteObject(surface);
    DeleteDC(dc);
    return image;
}

// 可选的本机只读核对，不读取窗口标题、用户资料或快捷方式参数。
int probeChrome() {
    std::vector<Request> requests;
    EnumWindows([](HWND hwnd,LPARAM context)->BOOL {
        wchar_t cls[80]{};
        if (!IsWindowVisible(hwnd) || !GetClassNameW(hwnd,cls,80) || wcscmp(cls,L"Chrome_WidgetWin_1") ||
            GetWindow(hwnd,GW_OWNER) || (GetWindowLongPtrW(hwnd,GWL_EXSTYLE)&(WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE)))
            return TRUE;
        DWORD pid{};
        const auto thread=GetWindowThreadProcessId(hwnd,&pid);
        const auto process=OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,FALSE,pid);
        if (!process) return TRUE;
        wchar_t file[2048]{};
        DWORD size=2048;
        const bool ok=!!QueryFullProcessImageNameW(process,0,file,&size);
        CloseHandle(process);
        if (!ok || !wcsrchr(file,L'\\') || _wcsicmp(wcsrchr(file,L'\\'),L"\\chrome.exe")) return TRUE;
        auto& jobs=*reinterpret_cast<std::vector<Request>*>(context);
        jobs.push_back({hwnd,pid,thread,jobs.size()+1,file,{},true});
        return TRUE;
    },reinterpret_cast<LPARAM>(&requests));
    if (requests.empty()) return 77;
    Host host;
    host.queue.Submit(requests);
    auto results=host.wait(requests.size());
    int resources{},different{};
    std::set<std::vector<DWORD>> images;
    for (const auto& result:results) {
        if (result.icon) images.insert(pixels(result.icon.get()));
        if (result.source!=Source::Taskbar || !result.icon) continue;
        ++resources;
        HICON plain{};
        if (PrivateExtractIconsW(requests[result.ticket-1].image.c_str(),0,128,128,&plain,nullptr,1,0)==1 && plain) {
            different+=pixels(plain)!=pixels(result.icon.get());
            DestroyIcon(plain);
        }
    }
    std::printf("浏览器窗口 %zu，官方任务栏资源 %d，与通用程序图标不同 %d，不同图案 %zu。\n",
                requests.size(),resources,different,images.size());
    return 0;
}

// 可选实机回归。只读取快照，在内存比对设置图标，不激活窗口或输出个人标题。
int probeSettings() {
    const auto hr=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
    if (FAILED(hr)) return 2;
    struct Scope {~Scope(){CoUninitialize();}} apartment;
    const auto package=L"windows.immersivecontrolpanel_cw5n1h2txyewy!microsoft.windows.immersivecontrolpanel";
    const auto gear=SystemSettings({},package);
    if (!gear) return 77;
    Host host;
    lume::WindowService service;
    require(service.WatchIcons(host.handle,ready));
    auto read=[&] {
        int frames=0,recognized=0,matched=0;
        for (const auto& item:service.Snapshot()) {
            wchar_t cls[80]{};
            if (GetClassNameW(item.handle,cls,80) && !wcscmp(cls,L"ApplicationFrameWindow")) ++frames;
            bool settings=bool(SystemSettings(item.exePath,item.appId));
            Microsoft::WRL::ComPtr<IPropertyStore> store;
            if (!settings && !wcscmp(cls,L"ApplicationFrameWindow") &&
                SUCCEEDED(SHGetPropertyStoreForWindow(item.handle,IID_PPV_ARGS(&store))) && store) {
                PROPVARIANT value{};
                if (SUCCEEDED(store->GetValue(PKEY_AppUserModel_ID,&value)) && value.vt==VT_LPWSTR && value.pwszVal)
                    settings=!_wcsicmp(value.pwszVal,package);
                PropVariantClear(&value);
            }
            if (!settings) continue;
            ++recognized;
            const auto match=item.icon && !item.genericIcon && pixels(item.icon)==pixels(gear.get());
            matched+=match;
            std::printf("设置窗口，最小化 %d，进程身份 %d，齿轮匹配 %d。\n",int(item.isMinimized),
                int(bool(SystemSettings(item.exePath,item.appId))),int(match));
        }
        std::printf("宿主窗 %d，系统设置 %d，图标匹配 %d。\n",frames,recognized,matched);
        return !recognized?77:matched==recognized?0:1;
    };
    int code=read();
    const auto end=GetTickCount64()+2400;
    while (code && GetTickCount64()<end) {
        MSG msg{};
        if (PeekMessageW(&msg,host.handle,ready,ready,PM_REMOVE)) code=read();
        else Sleep(10);
    }
    return code;
}

struct Window {
    HWND handle=CreateWindowW(L"STATIC",L"窗口图标测试",WS_OVERLAPPEDWINDOW,
                              0,0,320,240,nullptr,nullptr,nullptr,nullptr);
    Window() {require(handle!=nullptr);ShowWindow(handle,SW_SHOWMINNOACTIVE);}
    ~Window() {DestroyWindow(handle);}
};

void systemSettings() {
    wchar_t windows[MAX_PATH]{};
    require(GetSystemWindowsDirectoryW(windows,MAX_PATH)!=0);
    const auto dir=std::filesystem::path(windows)/L"ImmersiveControlPanel";
    const auto image=(dir/L"SystemSettings.exe").wstring();
    const auto fake=(std::filesystem::path(windows)/L"Other"/L"ImmersiveControlPanel"/L"SystemSettings.exe").wstring();
    constexpr auto package=L"windows.immersivecontrolpanel_cw5n1h2txyewy!microsoft.windows.immersivecontrolpanel";
    require(!SystemSettings(fake,{}));
    require(!SystemSettings(L"SystemSettings.exe",{}));
    require(!SystemSettings(L"",L"other_cw5n1h2txyewy!microsoft.windows.immersivecontrolpanel"));
    require(!SystemSettings(L"",L""));
    const auto file=dir/L"images"/L"logo.targetsize-256_altform-unplated.png";
    if (!std::filesystem::exists(file)) return;
    std::ifstream input(file,std::ios::binary);
    std::vector<BYTE> bytes(std::istreambuf_iterator<char>(input),{});
    require(!bytes.empty());
    Icon expected(CreateIconFromResourceEx(bytes.data(),DWORD(bytes.size()),TRUE,0x30000,128,128,LR_DEFAULTCOLOR),
                  DestroyIcon);
    const auto gear=pixels(expected.get());
    Host host;
    std::array<Window,3> frames;
    std::vector<Request> jobs;
    const auto own=LoadIconW(nullptr,IDI_WARNING);
    for (auto& frame:frames) {
        SendMessageW(frame.handle,WM_SETICON,ICON_BIG,reinterpret_cast<LPARAM>(own));
        jobs.push_back({frame.handle,GetCurrentProcessId(),GetCurrentThreadId(),jobs.size()+1,{},{},true});
    }
    // 系统路径、系统确认的包身份均能覆盖宿主图标。第三方同名程序仍用自己的窗口图标。
    jobs[0].image=image;
    jobs[1].appId=package;
    jobs[2].image=fake;
    Microsoft::WRL::ComPtr<IPropertyStore> store;
    require(SUCCEEDED(SHGetPropertyStoreForWindow(frames[2].handle,IID_PPV_ARGS(&store))) && store);
    std::wstring claimed=package;
    PROPVARIANT value{};
    value.vt=VT_LPWSTR;
    value.pwszVal=claimed.data();
    require(SUCCEEDED(store->SetValue(PKEY_AppUserModel_ID,value)) && SUCCEEDED(store->Commit()));
    host.queue.Submit(jobs);
    const auto results=host.wait(jobs.size());
    for (int i:{0,1}) {
        require(results[i].source==Source::Package && pixels(results[i].icon.get())==gear);
        require(results[i].icon==SystemSettings(image,{}));
    }
    require(results[2].source==Source::Window && pixels(results[2].icon.get())==pixels(own));
}

// 单张 32 位图标。只给右上角填不同颜色，模拟浏览器按账号登记图标文件。
#pragma pack(push,2)
struct ProfileIcon {
    WORD reserved{},type{1},count{1};
    BYTE width{32},height{32},colors{},unused{};
    WORD planes{1},depth{32};
    DWORD size{sizeof(BITMAPINFOHEADER)+32*32*4+32*4},offset{22};
    BITMAPINFOHEADER bitmap{sizeof(BITMAPINFOHEADER),32,64,1,32,BI_RGB};
    DWORD data[32][32]{},mask[32]{};
};
#pragma pack(pop)
struct ProfileFile {
    std::wstring path;
    void create(const std::wstring& file,DWORD color) {
        ProfileIcon icon;
        for (int y=0;y<32;++y) for (int x=0;x<32;++x)
            icon.data[y][x]=x>=20 && y>=20?color:0xff5599cc;
        FILE* out{};
        require(_wfopen_s(&out,file.c_str(),L"wbx")==0 && out);
        path=file;
        const auto written=std::fwrite(&icon,sizeof(icon),1,out);
        require(std::fclose(out)==0 && written==1);
    }
    ~ProfileFile() {if (!path.empty()) DeleteFileW(path.c_str());}
};

void taskbarResources() {
    const auto folder=std::filesystem::temp_directory_path();
    const auto image=(folder/L"Lume.Browser.exe").wstring();
    Host host;
    std::array<Window,5> windows;
    std::array<ProfileFile,5> files;
    constexpr DWORD colors[]{0xffdd4422,0xff5533ee,0xff11aa88,0xffffbb11,0xff992277};
    std::vector<Request> jobs;
    for (size_t index=0;index<windows.size();++index) {
        const auto name=L"Lume.Icon."+std::to_wstring(GetCurrentProcessId())+L"."+std::to_wstring(index)+L".ico";
        files[index].create((folder/name).wstring(),colors[index]);
        const auto h=windows[index].handle;
        SendMessageW(h,WM_SETICON,ICON_BIG,reinterpret_cast<LPARAM>(LoadIconW(nullptr,IDI_INFORMATION)));
        Microsoft::WRL::ComPtr<IPropertyStore> store;
        require(SUCCEEDED(SHGetPropertyStoreForWindow(h,IID_PPV_ARGS(&store))) && store);
        auto set=[&](REFPROPERTYKEY key,std::wstring value) {
            PROPVARIANT v{};
            v.vt=VT_LPWSTR;
            v.pwszVal=value.data();
            require(SUCCEEDED(store->SetValue(key,v)));
        };
        set(PKEY_AppUserModel_RelaunchIconResource,files[index].path+L",0");
        set(PKEY_AppUserModel_ID,L"Lume.Test.Profile."+std::to_wstring(index));
        require(SUCCEEDED(store->Commit()));
        jobs.push_back({h,GetCurrentProcessId(),GetCurrentThreadId(),jobs.size()+1,image,{},true});
    }
    host.queue.Submit(jobs);
    const auto results=host.wait(jobs.size());
    std::set<std::vector<DWORD>> distinct;
    for (size_t i=0;i<jobs.size();++i) {
        require(results[i].window==jobs[i].window);
        require(results[i].source==Source::Taskbar && results[i].icon);
        // 缩放会有颜色舍入，直接与系统按同样大小提取出的图像逐像素比较。
        HICON resource{};
        require(PrivateExtractIconsW(files[i].path.c_str(),0,128,128,&resource,nullptr,1,0)==1 && resource);
        Icon expected(resource,DestroyIcon);
        auto sample=pixels(results[i].icon.get());
        require(sample==pixels(expected.get()));
        distinct.insert(std::move(sample));
    }
    require(distinct.size()==windows.size());
}

void windows() {
    Host host;
    std::array<Window,5> windows;
    std::vector<Request> jobs;
    const wchar_t* ids[]{IDI_WARNING,IDI_ERROR,IDI_INFORMATION,IDI_QUESTION,IDI_SHIELD};
    for (size_t i=0;i<windows.size();++i) {
        auto window=windows[i].handle;
        auto icon=LoadIconW(nullptr,ids[i]);
        require(icon && IsIconic(window));
        SendMessageW(window,WM_SETICON,ICON_BIG,reinterpret_cast<LPARAM>(icon));
        jobs.push_back({window,GetCurrentProcessId(),GetCurrentThreadId(),i+1,L"",{},true});
    }
    host.queue.Submit(jobs);
    auto results=host.wait(jobs.size());
    std::set<std::vector<DWORD>> distinct;
    for (size_t i=0;i<results.size();++i) {
        const auto& item=results[i];
        require(item.window==jobs[i].window && item.source==Source::Window && item.icon);
        require(pixels(item.icon.get())==pixels(LoadIconW(nullptr,ids[i])));
        distinct.insert(pixels(item.icon.get()));
        jobs[i].previous=item.icon;
    }
    require(distinct.size()==5);
    host.queue.Submit(jobs);
    results=host.wait(jobs.size(),false);
    for (size_t i=0;i<results.size();++i) require(results[i].icon==jobs[i].previous);
    ++jobs[0].pid;
    ++jobs[1].thread;
    jobs.resize(2);
    host.queue.Submit(jobs);
    results=host.wait(2,false);
    require(!results[0].icon && !results[1].icon);
}
} // namespace
int main(int argc,char** argv) {
    if (argc==2 && std::string_view(argv[1])=="--probe-chrome") return probeChrome();
    if (argc==2 && std::string_view(argv[1])=="--probe-settings") return probeSettings();
    const auto name=L"Lume.Test.Icons."+std::to_wstring(GetCurrentProcessId());
    const auto previous=GetThreadDesktop(GetCurrentThreadId());
    const auto desktop=CreateDesktopW(name.c_str(),nullptr,nullptr,0,GENERIC_ALL,nullptr);
    if (!desktop || !SetThreadDesktop(desktop)) return 77;
    int code{};
    if (FAILED(CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED))) return 2;
    try {paths();dockIcons();systemSettings();windows();taskbarResources();}
    catch (const std::exception& e) {std::fprintf(stderr,"%s\n",e.what());code=1;}
    CoUninitialize();
    SetThreadDesktop(previous);
    CloseDesktop(desktop);
    if (!code) std::puts("窗口图标测试通过。");
    return code;
}
