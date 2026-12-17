#pragma once
#include <windows.h>
#include <objbase.h>
#include <filesystem>
#include <fstream>
#include <vector>
#include <string>

// 仅在独立桌面和临时配置中运行，不启动远程调试，不接触已运行的个人配置。
namespace fixture {
namespace fs=std::filesystem;

struct Browser {
    fs::path temp,profile;
    HDESK desk{};
    HANDLE process{};
    DWORD pid{};
    std::vector<HWND> handles;
    void scan() {
        handles.clear();
        EnumDesktopWindows(desk,[](HWND h,LPARAM data)->BOOL {
            auto& self=*reinterpret_cast<Browser*>(data);
            DWORD actual{};
            wchar_t name[128]{};
            if (GetWindowThreadProcessId(h,&actual) && actual==self.pid && IsWindowVisible(h) &&
                !GetWindow(h,GW_OWNER) && (GetWindowLongPtrW(h,GWL_STYLE)&WS_MINIMIZEBOX) &&
                GetClassNameW(h,name,128) && !wcscmp(name,L"Chrome_WidgetWin_1"))
                self.handles.push_back(h);
            return TRUE;
        },reinterpret_cast<LPARAM>(this));
    }
    void start(const fs::path& exe,std::wstring& desktopName,bool testTabs=false,bool incognito=false) {
        GUID guid{};
        wchar_t id[40]{};
        require(SUCCEEDED(CoCreateGuid(&guid)) && StringFromGUID2(guid,id,40));
        temp=fs::canonical(fs::temp_directory_path());
        auto folder=temp/(L"Lume.Chrome."+std::wstring(id));
        require(fs::create_directory(folder));
        profile=folder;
        const bool edge=!_wcsicmp(exe.filename().c_str(),L"msedge.exe");
        std::wstring pages=incognito?(edge?L" --inprivate":L" --incognito"):L"";
        if (testTabs) {
            // 首尾两个标签标题完全相同。仅使用测试临时目录内的三种纯色网页。
            for (int i=0;i<3;++i) {
                const auto file=profile/(std::to_wstring(i)+L".html");
                std::ofstream(file)<<"<title>TestTab-"<<i%2<<"</title><body style='background:#"
                    <<(i==0?"00cc55":i==1?"bb0033":"1111ff")<<"'><h1>Test "<<i<<"</h1></body>";
                pages+=L" \""+file.wstring()+L"\"";
            }
        } else pages+=L" about:blank";
        const size_t count=testTabs?1:6;
        for (size_t i=1;i<=count;++i) {
            auto cmd=L"\""+exe.wstring()+L"\" --user-data-dir=\""+profile.wstring()+
                L"\" --no-first-run --no-default-browser-check --disable-background-networking --disable-sync"
                L" --disable-extensions --disable-default-apps --disable-component-update --disable-background-mode"
                L" --new-window"+pages;
            STARTUPINFOW si{sizeof(si)};
            si.lpDesktop=desktopName.data();
            PROCESS_INFORMATION pi{};
            require(CreateProcessW(exe.c_str(),cmd.data(),nullptr,nullptr,FALSE,CREATE_NO_WINDOW,
                                   nullptr,nullptr,&si,&pi)!=FALSE);
            if (!process) {pid=pi.dwProcessId;process=pi.hProcess;}
            else CloseHandle(pi.hProcess);
            CloseHandle(pi.hThread);
            const auto until=GetTickCount64()+12000;
            do {Sleep(50);scan();} while (handles.size()<i && GetTickCount64()<until);
            require(handles.size()==i);
        }
    }
    void close() {
        if (process) {
            scan();
            for (auto h:handles) PostMessageW(h,WM_CLOSE,0,0);
            const auto status=WaitForSingleObject(process,6000);
            CloseHandle(process);
            process=nullptr;
            require(status==WAIT_OBJECT_0);
        }
        // 仅回收此次成功新建的目录，浏览器未退出或路径变化时保留现场。
        if (profile.empty()) return;
        require(profile.parent_path()==temp && fs::canonical(profile)==profile &&
                !(GetFileAttributesW(profile.c_str())&FILE_ATTRIBUTE_REPARSE_POINT));
        fs::remove_all(profile);
    }
};

} // namespace fixture
