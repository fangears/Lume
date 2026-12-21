#include "src/SettingsView.h"
#include <source_location>
#include <stdexcept>

namespace {
using namespace lume;
using Page=SettingsView::Page;
using Option=SettingsView::Option;
constexpr int action=SettingsView::navCount;

void expect(bool ok,std::source_location loc=std::source_location::current()) {
    if (!ok) throw std::runtime_error("软件更新页检查失败，第 "+std::to_string(loc.line())+" 行");
}
void layouts() {
    using enum UpdatePhase;
    Model m;
    SettingsView view;
    view.Navigate(Page::Updates);
    expect(view.update.automatic);
    struct State {UpdatePhase phase;Option primary;bool version;};
    const State states[]={
        {Idle,Option::CheckUpdate,false},{Checking,Option::CancelUpdate,false},
        {Current,Option::CheckUpdate,false},{Available,Option::InstallUpdate,true},
        {Downloading,Option::CancelUpdate,true},{Ready,Option::InstallUpdate,true},
        {Applying,Option::InstallUpdate,true},{Failed,Option::CheckUpdate,false},
        {Failed,Option::InstallUpdate,true}
    };
    for (auto [phase,primary,version]:states) for (bool dark:{false,true}) {
        view.dark=dark;
        view.autoStart=dark;
        view.update.phase=phase;
        view.update.installed=dark;
        view.update.automatic=!dark;
        view.update.version=version?L"0.14.1":L"";
        view.update.detail=phase==Failed?L"暂时无法完成操作，请稍后重试。":L"";
        for (int w:{480,609,610,761,762,824,1280}) for (int h:{370,419,420,519,520,540,610,900}) {
            view.Arrange(m,w,h);
            expect(view.rows.size()==action+8 && view.rows[int(Page::Updates)].checked);
            expect(view.groups.size()==4 && view.groups.front().area==view.hero);
            expect(view.hero.bottom()<view.groups[1].area.y && view.groups[1].area.bottom()<view.groups[2].area.y &&
                   view.groups[2].area.bottom()<view.groups[3].area.y);
            expect(view.rows[action].option==primary && view.rows[action+1].option==Option::AutoStart);
            expect(view.rows[action+1].checked==dark);
            expect(view.rows[action+2].option==Option::AutoUpdate && view.rows[action+2].checked==view.update.automatic);
            expect(view.rows[action+3].option==Option::ReleaseNotes);
            expect(view.rows[action+4].option==Option::OpenSetup && view.rows[action+5].option==Option::ResetDefaults &&
                   view.rows[action+6].option==Option::ResetAll && view.rows[action+7].option==Option::ExportDiagnostics);
            if (h>=900) expect(!view.limit);
            for (int i=0;i<int(view.rows.size());++i) {
                const auto& row=view.rows[i];
                const auto b=row.area;
                expect(b.x>=0 && b.right()<=w && b.w>0 && b.h>=28);
                expect(row.enabled==(i<action || phase!=Applying));
                if (row.enabled) expect(view.Focus(i) && view.focus==i);
                else view.Scroll(b.y-view.scroll-12);
                const int y=b.y-(i<action?0:view.scroll);
                expect(y>=0 && y+b.h<=h);
                for (int dpi:{96,120,144,168,192}) {
                    const auto r=Box{b.x,y,b.w,b.h}.pixels(dpi);
                    const POINT center{MulDiv((r.left+r.right)/2,96,dpi),MulDiv((r.top+r.bottom)/2,96,dpi)};
                    expect(view.Hit(center)==(row.enabled?i:-1));
                }
            }
        }
    }
}
void stateChanges() {
    using enum UpdatePhase;
    Model m;
    SettingsView view;
    view.Navigate(Page::Updates);
    for (const int h:{370,540,610}) {
        view.update.phase=Available;
        view.autoStart=false;
        view.autoStartError=false;
        view.Arrange(m,480,h);
        expect(view.Focus(action));
        const auto button=view.rows[action].area;
        view.pressed=action;
        view.update.phase=Downloading;
        view.Arrange(m,480,h);
        expect(view.pressed==-1 && view.rows[action].area==button);
        view.pressed=view.hot=action;
        const auto before=view.rows;
        for (int progress=0;progress<=100;++progress) {
            view.update.progress=progress;
            view.Arrange(m,480,h);
            expect(view.rows==before && view.pressed==action && view.hot==action && view.focus==action);
        }
        // 下载期间也能切换登录启动，异常状态不应显示为关闭或挪动取消按钮。
        view.autoStart=true;
        view.Arrange(m,480,h);
        expect(view.rows[action+1].checked && view.rows[action].area==button);
        view.autoStartError=true;
        view.Arrange(m,480,h);
        expect(view.rows[action+1].enabled && view.rows[action+1].detail.find(L"重试")!=std::wstring::npos);
        view.autoStart.reset();
        view.Arrange(m,480,h);
        expect(!view.rows[action+1].enabled && view.rows[action+1].detail.find(L"同名")!=std::wstring::npos);
        expect(view.rows[action].area==button && view.rows[action+2].enabled);
        view.update.phase=Ready;
        view.Arrange(m,480,h);
        expect(view.pressed==-1 && view.hot==-1 && view.rows[action].area==button);
        view.update.phase=Applying;
        view.Arrange(m,480,h);
        expect(view.focus==int(Page::Updates) && view.Focus(action) && view.focus==0);
    }
    for (auto page:{Page::Dock,Page::Stage,Page::Zones,Page::Mission,Page::Updates}) {
        view.Navigate(page);
        view.update.phase=Available;
        view.Arrange(m,824,610);
        expect(view.rows[int(page)].checked && view.Focus(action));
        expect(view.focus==action && view.rows[view.focus].option!=Option::Navigate);
    }
    // 初始化向导页在不同尺寸和缩放下均可完整命中和键盘导航。
    view.EnterSetup();
    expect(view.setupMode && view.NavRows()==0);
    for (int w:{480,610,824,1280}) for (int h:{370,520,610,900}) {
        view.Arrange(m,w,h);
        expect(view.sidebar==0 && view.groups.size()==1 && view.rows.size()==6);
        expect(view.rows[0].option==Option::Dock && view.rows[0].checked==m.showDock);
        expect(view.rows[1].option==Option::SystemBar && view.rows[1].checked==m.HideNativeTaskbar());
        expect(view.rows[2].option==Option::Zones && view.rows[2].checked==m.showZones);
        expect(view.rows[3].option==Option::Stage && view.rows[3].checked==m.stageMode);
        expect(view.rows[4].option==Option::EnterSettings && view.rows[5].option==Option::FinishSetup);
        if (h>=610) expect(!view.limit);
        for (int i=0;i<int(view.rows.size());++i) {
            expect(view.Focus(i) && view.focus==i);
            const auto b=view.rows[i].area;
            const int y=b.y-view.scroll;
            expect(b.x>=0 && b.right()<=w && y>=0 && y+b.h<=h);
            expect(view.Hit({b.x+b.w/2,y+b.h/2})==i);
        }
    }
    view.Navigate(Page::Dock);
    expect(!view.setupMode && view.NavRows()==action);
}
}
void TestUpdateView() {
    layouts();
    stateChanges();
}
