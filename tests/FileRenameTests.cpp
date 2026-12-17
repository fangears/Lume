#include "src/FileRename.h"
#include <ole2.h>
#include <cstdio>
#include <filesystem>
#include <source_location>
#include <stdexcept>
#include <thread>

namespace {
namespace fs=std::filesystem;
void Check(bool ok,std::source_location at=std::source_location::current()) {
    if (!ok) throw std::runtime_error("文件原位重命名测试失败，第 "+std::to_string(at.line())+" 行");
}

struct Folder {
    const fs::path base=fs::temp_directory_path();
    const fs::path path=base/(L"Lume-文件编辑-"+std::to_wstring(GetCurrentProcessId())+L"-"+std::to_wstring(GetTickCount64()));
    Folder() {Check(fs::create_directory(path));}
    ~Folder() {
        std::error_code ec;
        if (fs::equivalent(path.parent_path(),base,ec) && path.filename().native().starts_with(L"Lume-文件编辑-"))
            fs::remove_all(path,ec);
    }
    fs::path Create(const std::wstring& name) const {
        const auto file=path/name;
        const auto handle=CreateFileW(file.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
        Check(handle!=INVALID_HANDLE_VALUE);
        CloseHandle(handle);
        return file;
    }
};

template<class Probe> bool Until(Probe probe) {
    const auto end=GetTickCount64()+5000;
    do {
        MSG message{};
        while (PeekMessageW(&message,nullptr,0,0,PM_REMOVE)) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
        if (probe()) return true;
        Sleep(5);
    } while (GetTickCount64()<end);
    return false;
}

struct Owner {
    HWND window=CreateWindowExW(WS_EX_TOOLWINDOW,L"STATIC",L"",WS_POPUP,0,0,1,1,nullptr,nullptr,nullptr,nullptr);
    Owner() {Check(window!=nullptr);}
    ~Owner() {if (IsWindow(window)) DestroyWindow(window);}
};

std::wstring Text(HWND h) {
    wchar_t value[1024]{};
    const auto count=GetWindowTextW(h,value,1024);
    return {value,size_t(count)};
}

struct Session {
    std::atomic_bool cancel{},done{};
    std::atomic<DWORD> thread{};
    RECT label{};
    HWND host{},edit{},hint{};
    std::wstring result;
    std::thread worker;

    Session(HWND owner,const fs::path& path,int dpi=96,bool standalone=false) {
        const auto desktop=GetThreadDesktop(GetCurrentThreadId());
        MONITORINFO info{sizeof(info)};
        Check(GetMonitorInfoW(MonitorFromPoint({},MONITOR_DEFAULTTOPRIMARY),&info));
        const auto x=(info.rcWork.left+info.rcWork.right-MulDiv(80,dpi,96))/2;
        const auto y=(info.rcWork.top+info.rcWork.bottom)/2;
        label={x,y,x+MulDiv(80,dpi,96),y+MulDiv(33,dpi,96)};
        worker=std::thread([this,desktop,owner,path,dpi,standalone] {
            const auto initial=GetThreadDesktop(GetCurrentThreadId());
            if (SetThreadDesktop(desktop)) {
                thread=GetCurrentThreadId();
                const auto apartment=OleInitialize(nullptr);
                if (standalone) result=lume::RenameZoneFile(owner,path.native(),label,dpi);
                else result=lume::RenameZoneFile(owner,path.native(),label,dpi,cancel);
                if (SUCCEEDED(apartment)) OleUninitialize();
                SetThreadDesktop(initial);
            }
            done=true;
        });
    }
    ~Session() {
        cancel=true;
        if (host && !done && GetWindowThreadProcessId(host,nullptr)==thread) PostMessageW(host,WM_CLOSE,0,0);
        if (worker.joinable()) worker.join();
    }
    void Ready(bool failure=false) {
        Check(Until([&] {
            host=FindWindowW(L"Lume.FileRename",nullptr);
            if (!host || GetWindowThreadProcessId(host,nullptr)!=thread || !IsWindowVisible(host)) return false;
            edit=GetDlgItem(host,1);
            hint=GetDlgItem(host,2);
            if (failure) return hint && IsWindowVisible(hint);
            GUITHREADINFO info{sizeof(info)};
            return edit && IsWindowVisible(edit) && GetGUIThreadInfo(thread,&info) && info.hwndFocus==edit;
        }));
    }
    void Initial(const std::wstring& expected,size_t selected) {
        Ready();
        Check(Text(edit)==expected);
        Check(Until([&] {
            DWORD start{},end{};
            SendMessageW(edit,EM_GETSEL,reinterpret_cast<WPARAM>(&start),reinterpret_cast<LPARAM>(&end));
            return !start && end==selected;
        }));
        RECT rect{};
        Check(GetWindowRect(host,&rect) && rect.top==label.top);
        Check(std::abs(rect.left+rect.right-label.left-label.right)<=1 && rect.bottom>=label.bottom);
    }
    void Set(const std::wstring& value) {Check(SetWindowTextW(edit,value.c_str())!=FALSE);}
    void Key(UINT key,LPARAM details=1) {Check(PostMessageW(edit,WM_KEYDOWN,key,details)!=FALSE);}
    void Failed(std::wstring_view part) {
        Check(Until([&] {return IsWindowVisible(hint) && Text(hint).find(part)!=std::wstring::npos;}));
        Check(!done);
    }
    void Finished(const fs::path& expected={}) {
        Check(Until([&] {return done.load();}));
        worker.join();
        Check(result==expected.native() && !IsWindow(host));
    }
};

void Basic(const Folder& folder,HWND owner) {
    for (int dpi:{96,192}) {
        const auto file=folder.Create(L"方案 "+std::to_wstring(dpi)+L".草稿.txt");
        Session rename(owner,file,dpi);
        const auto title=file.filename().native();
        rename.Initial(title,title.rfind(L'.'));
        SendMessageW(rename.edit,EM_REPLACESEL,TRUE,reinterpret_cast<LPARAM>(L"定稿"));
        Check(Text(rename.edit)==L"定稿.txt");
        // 输入法组词、上屏和按住回车均不能触发提交。
        SendMessageW(rename.edit,WM_IME_STARTCOMPOSITION,0,0);
        SendMessageW(rename.edit,WM_KEYDOWN,VK_RETURN,1);
        SendMessageW(rename.edit,WM_IME_ENDCOMPOSITION,0,0);
        rename.Key(VK_RETURN,(1L<<30)|1);
        Sleep(140);
        Check(!rename.done && fs::exists(file));
        const auto next=folder.path/(dpi==192?std::wstring(240,L'长')+L".txt":L"定稿.txt");
        rename.Set(next.filename().native());
        rename.Key(VK_RETURN);
        rename.Finished(next);
        const auto actual=L"\\\\?\\"+next.native();
        Check(GetFileAttributesW(actual.c_str())!=INVALID_FILE_ATTRIBUTES && !fs::exists(file));
        Check(DeleteFileW(actual.c_str()));
    }
}

void Shortcuts(const Folder& folder,HWND owner) {
    int dpi=120;
    for (const auto* suffix:{L".LNK",L".url",L".appref-ms"}) {
        const auto file=folder.Create(std::wstring(L"快捷.方式")+suffix);
        Session rename(owner,file,dpi);
        dpi+=24;
        rename.Initial(L"快捷.方式",5);
        rename.Set(L"我的快捷方式");
        rename.Key(VK_RETURN);
        rename.Finished(folder.path/(std::wstring(L"我的快捷方式")+suffix));
    }
    const auto sub=folder.path/L"带点.目录";
    Check(fs::create_directory(sub));
    Session directory(owner,sub);
    directory.Initial(L"带点.目录",5);
    directory.Set(L"新目录");
    directory.Key(VK_RETURN);
    directory.Finished(folder.path/L"新目录");
    Check(fs::is_directory(folder.path/L"新目录"));
}

void Errors(const Folder& folder,HWND owner) {
    const auto file=folder.Create(L".设置");
    const auto duplicate=folder.Create(L"重复");
    Session rename(owner,file,96,true);
    rename.Initial(L".设置",3);
    for (const auto* name:{L"",L"..",L"..\\逃逸",L"子目录/文件",L"文件:数据",L"COM¹.txt",L"NUL",L"末尾 "}) {
        rename.Set(name);
        rename.Key(VK_RETURN);
        rename.Failed(L"名称");
        Check(fs::exists(file));
    }
    rename.Set(std::wstring(260,L'名'));
    rename.Key(VK_RETURN);
    rename.Failed(L"过长");
    rename.Set(L"重复");
    rename.Key(VK_RETURN);
    rename.Failed(L"同名");
    Check(fs::exists(file) && fs::exists(duplicate));
    rename.Set(L"取消后不应提交");
    rename.Key(VK_ESCAPE);
    rename.Finished();
    Check(fs::exists(file));
    {
        Session replaced(owner,file);
        replaced.Ready();
        fs::rename(file,folder.path/L"原来的项目");
        folder.Create(L".设置");
        replaced.Set(L"不能改动");
        replaced.Key(VK_RETURN);
        replaced.Failed(L"替换");
        replaced.cancel=true;
        replaced.Finished();
        Check(fs::exists(file) && !fs::exists(folder.path/L"不能改动"));
    }
    {
        Session missing(owner,folder.path/L"已删除");
        missing.Ready(true);
        missing.Failed(L"移动或删除");
        missing.cancel=true;
        missing.Finished();
    }
}

void Lifecycle(const Folder& folder,HWND owner) {
    const auto file=folder.Create(L"取消.txt");
    {
        Owner temporary;
        Session close(temporary.window,file);
        close.Ready();
        close.Set(L"关闭后不应提交");
        Check(DestroyWindow(temporary.window));
        close.Finished();
        Check(fs::exists(file));
    }
    {
        Session blur(owner,file);
        blur.Ready();
        blur.Set(L"失焦提交.txt");
        // 只让独立桌面内自建窗口接收焦点。
        Check(AttachThreadInput(GetCurrentThreadId(),blur.thread,TRUE));
        SetFocus(blur.host);
        Check(AttachThreadInput(GetCurrentThreadId(),blur.thread,FALSE));
        blur.Finished(folder.path/L"失焦提交.txt");
        Check(!fs::exists(file));
    }
}
} // namespace

int main() {
    const auto original=GetThreadDesktop(GetCurrentThreadId());
    const auto prefix=L"Lume.Test.Rename."+std::to_wstring(GetCurrentProcessId())+L".";
    int index=0;
    for (const auto scenario:{Basic,Shortcuts,Errors,Lifecycle}) {
        const auto name=prefix+std::to_wstring(index++);
        const auto desktop=CreateDesktopW(name.c_str(),nullptr,nullptr,0,GENERIC_ALL,nullptr);
        if (!desktop) return 77;
        if (!SetThreadDesktop(desktop)) {CloseDesktop(desktop);return 77;}
        int code=0;
        try {
            Folder folder;
            Owner owner;
            scenario(folder,owner.window);
        } catch (const std::exception& e) {std::fprintf(stderr,"%s\n",e.what());code=1;}
        SetThreadDesktop(original);
        CloseDesktop(desktop);
        if (code) return code;
    }
    std::puts("独立桌面上的文件原位编辑、重名保护和输入法事件测试通过。");
    return 0;
}
