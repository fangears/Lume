#include "Services/TaskbarMenu.h"
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <source_location>

namespace {
using namespace lume;
using taskbar::Button;

void expect(bool ok,std::source_location line=std::source_location::current()) {
    if (ok) return;
    std::fprintf(stderr,"应用右键菜单测试失败，第 %u 行。\n",line.line());
    std::abort();
}

int select(const WindowItem& item,std::initializer_list<Button> buttons) {
    return taskbar::Select(item,{buttons.begin(),buttons.size()});
}

void identities() {
    WindowItem item;
    item.handle=reinterpret_cast<HWND>(UINT_PTR(1));
    item.processId=1;
    item.title=L"周报";
    item.appName=L"编辑器";
    item.exePath=L"C:\\A\\Editor.exe";
    const Button wrongPath{L"Appid: C:\\B\\Editor.exe",{},item.title};
    const Button direct{L"Appid: c:\\a\\EDITOR.exe",{},item.appName};
    const Button fromCatalog{L"Appid: Editor.Main",item.exePath,item.appName};
    const Button sameName{L"Appid: Other",L"C:\\B\\Editor.exe",item.appName};
    const Button titleOnly{L"",{},item.title};
    const Button differentControl{L"StartButton",item.exePath,item.appName};
    expect(select(item,{})==-1);
    expect(select(item,{wrongPath,titleOnly,sameName,differentControl})==-1);
    expect(select(item,{sameName,direct})==1);
    expect(select(item,{fromCatalog,wrongPath})==0);
    expect(select(item,{fromCatalog,direct})==-2);
    auto titled=fromCatalog;
    titled.name=item.title;
    expect(select(item,{direct,fromCatalog,titled})==2);
    expect(select(item,{titled,direct,titled})==-2);
    auto linked=titleOnly;
    linked.controlsTarget=true;
    expect(select(item,{titled,linked})==1);
    expect(select(item,{linked,linked})==-2);
    expect(select(item,{{L"Appid: \nEditor.Main",item.exePath,item.title}})==-1);

    // 同一进程可以按配置文件分组。显式标识优先于名称和共同的可执行文件。
    item.appId=L"Example.Package_xxxxx!Editor";
    Button package{L"Appid: Example.Package_xxxxx!Editor",{},item.appName};
    expect(select(item,{titled,package})==1);
    expect(select(item,{titled,direct})==-1);
    expect(select(item,{{L"Appid: Example.Package_xxxxx!EditorPlus",{},item.title}})==-1);
    item.handle=nullptr;
    item.processId=0;
    expect(select(item,{titled,package})==1);
    expect(select(item,{linked})==-1);
    item.appId.clear();
    expect(select(item,{fromCatalog,wrongPath})==0);
    expect(select(item,{titled,fromCatalog})==-2);
}

void response() {
    unsigned calls{},waits{},elapsed{};
    std::atomic_bool canceled{true};
    auto submit=[&] {++calls;return true;};
    auto opened=[&] {return waits>=2;};
    auto wait=[&](DWORD delay) {++waits;elapsed+=delay;};
    expect(!taskbar::Request(&canceled,submit,opened,wait) && !calls && !waits);
    canceled=false;
    expect(!taskbar::Request(&canceled,[]{return false;},opened,wait) && !waits);
    expect(taskbar::Request(&canceled,submit,opened,wait) && calls==1 && waits==2);
    waits=elapsed=0;
    expect(!taskbar::Request(nullptr,submit,[]{return false;},wait));
    expect(calls==2 && waits && elapsed<300);
    waits=0;
    expect(!taskbar::Request(&canceled,submit,opened,[&](DWORD) {++waits;canceled=true;}));
    expect(calls==3 && waits==1);
}

void stale() {
    // 下面的调用都在定位系统按钮前终止，测试不打开真实应用的菜单。
    expect(!ShowTaskbarMenu({}));
    WindowItem item;
    item.appName=L"已取消";
    item.exePath=L"C:\\Sample\\Test.exe";
    std::atomic_bool canceled{true};
    expect(!ShowTaskbarMenu(item,&canceled));
    for (bool localOnly:{false,true}) {
        const auto result=RequestTaskbarMenu(item,&canceled,localOnly);
        expect(!result.shown && result.documents.empty());
    }
    item.processId=GetCurrentProcessId();
    expect(!ShowTaskbarMenu(item));
    expect(RequestTaskbarMenu(item,nullptr,true).documents.empty());
    item.handle=reinterpret_cast<HWND>(UINT_PTR(-1));
    expect(!ShowTaskbarMenu(item));
}

void documentFilters() {
    namespace fs=std::filesystem;
    const auto root=fs::current_path()/("taskbar-documents-"+std::to_string(GetCurrentProcessId()));
    expect(fs::create_directory(root));
    std::vector<std::wstring> paths;
    for (int i=0;i<10;++i) {
        auto f=root/(L"示例 "+std::to_wstring(i)+(i%2?L".txt":L".PDF"));
        expect(std::ofstream(f).good() && IsTaskbarDocument(f.wstring()));
        paths.push_back(f.wstring());
    }
    const auto nested=root/L"目录.txt";
    expect(fs::create_directory(nested) && !IsTaskbarDocument(nested.wstring()));
    for (const auto* name:{L"脚本.ps1",L"软件.exe",L"图标.lnk",L"链接.url",L"宏.docm",L"表格.xlsm",
                           L"网页.html",L"程序.cmd",L"报告.pdf.js",L"文件.bat",L"邮件.eml",L"伪装\u202e.txt"}) {
        auto path=root/name;
        expect(std::ofstream(path).good() && !IsTaskbarDocument(path.wstring()));
        expect(fs::remove(path));
    }
    const auto first=fs::path(paths.front());
    expect(!IsTaskbarDocument((root/L"丢失.pdf").wstring()));
    expect(!IsTaskbarDocument((nested/L".."/first.filename()).wstring()));
    expect(!IsTaskbarDocument(paths.front()+L":隐藏.txt"));
    expect(!IsTaskbarDocument(L"\\\\?\\UNC\\example\\share\\file.txt"));
    expect(!IsTaskbarDocument(L"\\\\host\\share\\file.txt"));
    expect(!IsTaskbarDocument(L"\\\\?\\"+paths.front()));
    expect(!IsTaskbarDocument(L"file.txt") && !IsTaskbarDocument(L"https://example.invalid/file.pdf"));
    expect(SetFileAttributesW(first.c_str(),FILE_ATTRIBUTE_HIDDEN) && !IsTaskbarDocument(first.wstring()));
    expect(SetFileAttributesW(first.c_str(),FILE_ATTRIBUTE_NORMAL) && IsTaskbarDocument(first.wstring()));
    const auto link=root/L"链接.txt";
    if (CreateSymbolicLinkW(link.c_str(),first.c_str(),SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE)) {
        expect(!IsTaskbarDocument(link.wstring()));
        expect(fs::remove(link) && fs::exists(first));
    }
    if (CreateSymbolicLinkW(link.c_str(),nested.c_str(),SYMBOLIC_LINK_FLAG_DIRECTORY|
                                                        SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE)) {
        const auto child=nested/first.filename();
        expect(std::ofstream(child).good() && IsTaskbarDocument(child.wstring()));
        expect(!IsTaskbarDocument((link/first.filename()).wstring()));
        expect(fs::remove(link) && fs::remove(child));
    }
    std::vector<std::wstring> recent(paths.begin(),paths.begin()+6);
    std::vector<std::wstring> frequent{paths[2],paths[0],paths[6],paths[7],paths[8],paths[9]};
    const auto both=taskbar::Documents(recent,frequent);
    expect(both.size()==6 && both.front().title==first.filename().wstring());
    for (size_t i=0;i<4;++i) expect(!both[i].frequent && both[i].path==paths[i]);
    expect(both[4].frequent && both[4].path==paths[6] && both[5].frequent && both[5].path==paths[7]);
    expect(taskbar::Documents(recent,recent).size()==6);
    expect(taskbar::Documents({},frequent).size()==6);
    frequent={paths[6],paths[6],nested.wstring(),L"relative.txt"};
    const auto one=taskbar::Documents(recent,frequent);
    expect(one.size()==6 && one[4].path==paths[4] && one[5].path==paths[6]);
    for (const auto& file:paths) expect(fs::remove(file));
    expect(taskbar::Documents(recent,frequent).empty());
    expect(fs::remove(nested) && fs::remove(root));
}
}

int main() {
    identities();
    response();
    stale();
    documentFilters();
    return 0;
}
