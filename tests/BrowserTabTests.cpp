#include "Services/BrowserTabs.h"
#include <algorithm>
#include <cstdio>
#include <source_location>
#include <stdexcept>
using namespace lume;
using namespace lume::tabs;
namespace {
void Check(bool ok,std::source_location pos=std::source_location::current()) {
    if (!ok) throw std::runtime_error("标签缓存检查失败，第 "+std::to_string(pos.line())+" 行");
}
void exercise() {
    const WindowIdentity a{reinterpret_cast<HWND>(UINT_PTR{2}),12,3};
    const WindowIdentity b{reinterpret_cast<HWND>(UINT_PTR{3}),12,3};
    const WindowIdentity recycled{a.handle,12,4};
    const auto image=std::make_shared<Image>();
    const auto other=std::make_shared<Image>();
    List list{a,{{{1},L"同一标题",true},{{2},L"同一标题"},{{3},L"未浏览"}}};
    Cache cache;
    cache.Remember(list,image);
    std::swap(list.items[0],list.items[1]);
    list.items[1].selected=false;
    list.items[0].selected=true;
    cache.Remember(list,other);
    auto look=[&](WindowIdentity w) {
        auto view=list;
        view.window=w;
        cache.Apply(view);
        return view.items;
    };
    Check(cache.Size()==2 && look(a)[0].image==other && look(a)[1].image==image && !look(a)[2].image);
    Check(!look(b)[0].image && !look(recycled)[1].image);
    list.items[1].selected=true;
    cache.Remember(list,other);
    Check(look(a)[1].image==image);
    list.items[1].selected=false;
    list.items.erase(list.items.begin()+1);
    Check(!look(a)[1].image && cache.Size()==1);
    list.items[0].title=L"已导航";
    Check(!look(a)[0].image && !cache.Size());
    for (int n=1;n<=100;++n) {
        list.items.front().key={n};
        cache.Remember(list,image);
    }
    Check(cache.Size()==Cache::limit);
    list.items.push_back({{1},L"已导航"});
    Check(!look(a).back().image && look(a).front().image==image);
    cache.Retain({&recycled,1});
    Check(!cache.Size());
    cache.Remember(list,image);
    cache.Forget(a);
    Check(!cache.Size());
    cache.Remember(list,image);
    cache.Clear();
    Check(!cache.Size());
    list.items[0].image=image;
    cache.SaveStrip(list,L"窗口标题",false);
    List saved{a};
    Check(!cache.LoadStrip(saved,L"窗口标题",true));
    Check(!cache.LoadStrip(saved,L"不同标题",false));
    List invalid{recycled};
    Check(!cache.LoadStrip(invalid,L"窗口标题",false));
    Check(cache.LoadStrip(saved,L"窗口标题",false) && saved.items[0].key==list.items[0].key &&
        !saved.items[0].image && saved.items[0].selected);
    cache.Retain({&b,1});
    saved.items.clear();
    Check(!cache.LoadStrip(saved,L"窗口标题",false));
    cache.SaveStrip(list,L"窗口标题",true);
    Check(cache.LoadStrip(saved,L"窗口标题",true) && !saved.items[0].image);
    cache.Clear();
    saved.items.clear();
    Check(!cache.LoadStrip(saved,L"窗口标题",true));
    WindowItem w;
    w.exePath=L"C:\\demo\\CHROME.EXE";
    Check(Supported(w));
    w.exePath=L"msedge.exe";
    Check(Supported(w));
    w.exePath=L"sample-chrome.exe";
    Check(!Supported(w));
}
}

int main() {
    try {exercise();}
    catch (const std::exception& e) {std::fprintf(stderr,"%s\n",e.what());return 1;}
    return 0;
}
