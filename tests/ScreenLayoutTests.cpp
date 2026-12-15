#include "src/Model.h"

#include <algorithm>
#include <set>
#include <source_location>
#include <stdexcept>

namespace {
using namespace lume;

void CheckScreen(bool value,std::source_location where=std::source_location::current()) {
    if (!value) throw std::runtime_error("分屏布局测试失败，第 "+std::to_string(where.line())+" 行");
}

WindowItem Window(UINT_PTR id,HMONITOR monitor,std::wstring path={}) {
    WindowItem w;
    w.handle=reinterpret_cast<HWND>(id);
    w.processId=static_cast<DWORD>(id);
    w.monitor=monitor;
    w.exePath=std::move(path);
    w.appName=L"测试应用";
    w.title=L"标题不应进入预览";
    return w;
}

std::vector<int> Switches(const Layout& layout) {
    std::vector<int> result;
    for (const auto& b:layout.buttons) if (b.action==Action::Switch) result.push_back(b.index);
    return result;
}

void CheckPage(const Layout& page,int height) {
    CheckScreen(page.bounds.x==0 && page.viewport.x==6);
    CheckScreen(page.bounds.y>=0 && page.bounds.bottom()<=height);
    CheckScreen(page.bounds.y==(height-page.bounds.h)/2);
    CheckScreen(page.offset>=0 && page.offset<=page.maxOffset);
    int bottom=0;
    for (int i=0;i<static_cast<int>(page.buttons.size());++i) {
        const auto& button=page.buttons[i];
        CheckScreen(button.action==Action::Switch && button.tip.empty());
        const auto card=button.box,preview=PreviewArea(card),badge=BadgeArea(card);
        CheckScreen(card.x==6 && card.y>=bottom && card.bottom()<=page.bounds.h && card.right()<=page.bounds.w);
        for (auto box:{preview,badge}) {
            CheckScreen(box.w>0 && box.h>0 && box.x>=card.x && box.y>=card.y);
            CheckScreen(box.right()<=card.right() && box.bottom()<=card.bottom());
            CheckScreen(page.Hit(box.x+box.w/2,box.y+box.h/2)==i);
        }
        if (height>=110) {
            CheckScreen(preview.w==160 && preview.h==96 && badge.w==30 && badge.h==30);
            CheckScreen(badge.x<preview.x && badge.right()>preview.x);
            CheckScreen(badge.y<preview.bottom() && badge.bottom()>preview.bottom());
        }
        bottom=card.bottom();
    }
}
} // namespace

void TestScreenLayout() {
    using namespace lume;
    const auto first=reinterpret_cast<HMONITOR>(UINT_PTR{1});
    const auto second=reinterpret_cast<HMONITOR>(UINT_PTR{2});
    const auto third=reinterpret_cast<HMONITOR>(UINT_PTR{3});
    Model m;
    m.displays={first,second,third};
    std::vector<WindowItem> apps{
        Window(1,second,L"C:\\A.exe"),Window(2,first,L"C:\\A.exe"),
        Window(3,first,L"c:\\a.EXE"),Window(4,second,L"C:\\B.exe"),
        Window(5,second,L"c:\\A.exe"),Window(6,first),Window(7,nullptr),
        Window(8,second,L"C:\\Windows\\explorer.exe")
    };
    apps[2].isActive=true;
    m.SetWindows(apps);
    CheckScreen(m.FrontOn(first)==&m.windows[2] && m.FrontOn(second)==&m.windows[0] && !m.FrontOn(third));
    {
        // 点击壁纸后先失焦，稍后才最小化。同一应用的其他同屏窗口也不能抢占空位。
        Model test=m;
        auto lost=apps;
        lost[2].isActive=false;
        test.PreserveFront(lost,nullptr);
        test.SetWindows(lost);
        CheckScreen(test.FrontOn(first)==&test.windows[2]);
        CheckScreen(Switches(test.Rail(true,first,800))==std::vector<int>{5,6});
        CheckScreen(Switches(test.Rail(true,second,800))==std::vector<int>{0,3,7});
        auto pending=apps;
        pending[2].isActive=false;
        test.PreserveFront(pending,first);
        test.SetWindows(pending);
        CheckScreen(Switches(test.Rail(true,first,800))==std::vector<int>{6});
        CheckScreen(Switches(test.Rail(true,second,800))==std::vector<int>{0,3,7});
        auto done=apps;
        done[2].isActive=false;
        for (auto& item:done) if (item.monitor==first) item.isMinimized=true;
        test.PreserveFront(done,nullptr);
        test.SetWindows(done);
        CheckScreen(!test.FrontOn(first) && test.FrontOn(second)==&test.windows[0]);
        CheckScreen(Switches(test.Rail(true,first,800))==std::vector<int>{2,5,6});
    }
    CheckScreen(m.OnScreen(apps[6],nullptr) && !m.OnScreen(apps[6],second));
    CheckScreen(m.explorer==-1 && Switches(m.Dock())==std::vector<int>{2,5,6});
    for (bool automatic:{false,true}) {
        m.stageMode=automatic;
        // 同应用的另一扇窗口不能代替前台出现在预览中。副屏同应用仍可见。
        CheckScreen(Switches(m.Rail(true,first,800))==std::vector<int>{5,6});
        CheckScreen(Switches(m.Rail(true,second,800))==std::vector<int>{0,3,7});
    }
    apps[2].isMinimized=true;
    m.SetWindows(apps);
    for (bool automatic:{false,true}) {
        m.stageMode=automatic;
        // 系统可能先报告最小化、再撤掉活动标志，期间就应重新列出该应用。
        CheckScreen(Switches(m.Rail(true,first,800))==std::vector<int>{2,5,6});
    }
    apps[2].isActive=false;
    apps[3].isMinimized=true;
    apps[4].isActive=true;
    m.SetWindows(apps);
    const auto mainDock=m.Dock();
    CheckScreen(Switches(mainDock)==std::vector<int>{2,5,6});
    for (const auto& b:mainDock.buttons)
        if (b.action==Action::Switch && b.index==2) CheckScreen(b.tip.find(L"2 个窗口")!=b.tip.npos);
    const auto order=m.order,recent=m.recent;
    for (bool automatic:{false,true}) {
        m.stageMode=automatic;
        CheckScreen(Switches(m.Rail(true,nullptr,800))==std::vector<int>{2,5,6});
        CheckScreen(Switches(m.Rail(true,second,800))==std::vector<int>{3,7});
        // 预测恢复已最小化的应用，原前台按最近记录排在第一位。
        const auto predicted=m.Rail(true,second,800,0,apps[3].handle);
        CheckScreen(Switches(predicted)==std::vector<int>{4,7});
        CheckScreen(Switches(m.Rail(true,second,800,0,reinterpret_cast<HWND>(UINT_PTR{99})))==
                    std::vector<int>{3,7});
        // 跨屏预测指向同应用的另一成员时，原前台所在屏不再排除它。
        CheckScreen(Switches(m.Rail(true,first,800,0,apps[1].handle))==std::vector<int>{5,6});
        CheckScreen(Switches(m.Rail(true,second,800,0,apps[1].handle))==std::vector<int>{4,3,7});
        CheckScreen(m.windows==apps && m.recent==recent && m.order==order);
        Model committed=m;
        auto restored=apps;
        restored[4].isActive=false;
        restored[3].isMinimized=false;
        restored[3].isActive=true;
        committed.SetWindows(std::move(restored));
        CheckScreen(predicted==committed.Rail(true,second,800));
    }
    for (bool expanded:{false,true}) {
        const auto empty=m.Rail(expanded,third,900);
        CheckScreen(empty.bounds==Box{} && empty.buttons.empty() && !empty.count);
    }
    m.displays={second,first,third};
    CheckScreen(Switches(m.Dock())==std::vector<int>{7,4,3,6} && m.explorer==7);
    m.SetWindows({apps[0],apps[4]});
    for (bool automatic:{false,true}) {
        m.stageMode=automatic;
        for (bool expanded:{false,true}) {
            CheckScreen(m.Rail(expanded,second,800).bounds==Box{});
            CheckScreen(m.Rail(expanded,second,800,0,apps[0].handle).bounds==Box{});
        }
    }

    m.displays={first,second,third};
    m.stageMode=false;
    apps.clear();
    for (UINT_PTR i=0;i<39;++i) apps.push_back(Window(100+i,i<32?first:second));
    m.SetWindows(apps);
    CheckScreen(m.Rail(true,first,0).bounds==Box{});
    for (int h:{1,88,109,110,225,226,390,780,1000,2160}) {
        const auto hot=m.Rail(false,first,h);
        CheckScreen(hot.collapsed && hot.bounds.x==0 && hot.bounds.w==4 && hot.buttons.empty());
        std::set<int> seen;
        for (int offset=-1;offset<=34;++offset) {
            const auto page=m.Rail(true,first,h,offset);
            CheckPage(page,h);
            CheckScreen(page.count==32 && page.bounds.y==hot.bounds.y && page.bounds.h==hot.bounds.h);
            CheckScreen(page.offset==std::clamp(offset,0,page.maxOffset));
            for (int index:Switches(page)) {
                CheckScreen(index>=0 && index<32);
                seen.insert(index);
            }
        }
        CheckScreen(seen.size()==32);
        CheckScreen(m.Rail(true,second,h).offset==0 && m.Rail(true,second,h).count==7);
    }
    m.displays.clear();
    CheckScreen(m.Rail(true,nullptr,800).count==39);
    m.Dock();
    CheckScreen(m.dockApps.size()==39);
    m.SetWindows({});
    CheckScreen(m.Rail(false,nullptr,800).bounds==Box{} && m.dockApps.empty());
}
