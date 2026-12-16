#include "Services/TaskbarMenu.h"
#include <cstdio>
#include <cstdlib>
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
    item.processId=GetCurrentProcessId();
    expect(!ShowTaskbarMenu(item));
    item.handle=reinterpret_cast<HWND>(UINT_PTR(-1));
    expect(!ShowTaskbarMenu(item));
}
}

int main() {
    identities();
    response();
    stale();
    return 0;
}
