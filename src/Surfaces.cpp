#include "App.h"
#include "TopPanels.h"
#include "ZoneMaterial.h"
#include <algorithm>
#include <cmath>

namespace lume {
namespace {
void zoneOpacity(HWND hwnd,ZoneStyle style,const DockPalette& palette) {
    const BYTE want=ZoneMaterial(style,&palette).Opacity();
    BYTE current{};
    if (!GetLayeredWindowAttributes(hwnd,nullptr,&current,nullptr) || current!=want)
        SetLayeredWindowAttributes(hwnd,0,want,LWA_ALPHA);
}
} // namespace

// 逐像素透明窗口没有普通的重绘区域，首次显示和局部更新都必须主动提交。
bool App::PresentStatus(const RECT* dirty) {
    RECT r{};
    if (!IsWindowVisible(bar_.hwnd) || !GetWindowRect(bar_.hwnd,&r) || IsRectEmpty(&r)) return false;
    ++paints_;
    return bar_.glass.PresentStatus(bar_.hwnd,r,bar_.Scale(dpi_),model_,bar_.layout,bar_.pointer,
                                    logo_,fonts_,palette_,dirty);
}

void App::RedrawButton(Surface& s,int index) {
    if (index<0 || size_t(index)>=s.layout.buttons.size()) return;
    const auto group=s.view==View::MenuBar?s.layout.QuickSettingsGroup(index):Box{};
    const auto r=(group.w?group:s.layout.buttons[index].box).pixels(s.Scale(dpi_));
    if (s.view==View::MenuBar) PresentStatus(&r);
    else InvalidateRect(s.hwnd,&r,FALSE);
}

void App::Position(Surface& s,Layout layout,bool force) {
    int dpi=s.Scale(dpi_);
    RECT r=layout.bounds.pixels(dpi);
    const auto& container=s.band.screen?s.band.bounds:work_;
    OffsetRect(&r,container.left,container.top);
    if (s.view==View::MenuBar && model_.showMenuBar && !IsRectEmpty(&menuBounds_)) r=menuBounds_;
    const bool visible=IsWindowVisible(s.hwnd);
    if (s.view==View::Zone && (force || !visible)) zoneOpacity(s.hwnd,model_.zoneStyle,palette_);
    if (s.view==View::Control || s.view==View::Calendar) {
        s.resting={r.left,r.top};
        if (!visible) {
            s.appear.Begin(0.,1.,animations_?PanelPose::duration:0);
            SetLayeredWindowAttributes(s.hwnd,0,animations_?PanelPose::initial:PanelPose::finalAlpha,LWA_ALPHA);
            if (s.appear.duration) clock_.Request();
        }
        if (s.appear.duration) {
            const double value=s.appear.Value(Clock::now());
            const auto lift=PanelPose::Sample(value,dpi).lift;
            OffsetRect(&r,0,model_.StatusAtDock()?lift:-lift);
        }
    }
    RECT old{};
    GetWindowRect(s.hwnd,&old);
    const bool same=s.layout==layout;
    if (!same && drag_.source!=&s) {
        s.pointer.pressed=-1;
        SetHot(s,-1);
    }
    const int w=r.right-r.left,h=r.bottom-r.top;
    if (w<=0 || h<=0) return;
    s.layout=std::move(layout);
    const bool resize=w!=old.right-old.left || h!=old.bottom-old.top;
    if ((resize || !visible || force) && s.view!=View::MenuBar) s.Clip(w,h,dpi);
    if (!EqualRect(&r,&old) || !visible || force) {
        HWND after=HWND_TOPMOST;
        UINT flags=SWP_NOACTIVATE|SWP_SHOWWINDOW;
        // 系统的“显示桌面”会把壁纸层临时抬到普通窗口上方。
        // 此时让分区浮在壁纸上，应用重新获得焦点后再放回桌面底层。
        if (s.view==View::Zone && !active_ && !zonesFront_) {
            if (GetWindowLongPtrW(s.hwnd,GWL_EXSTYLE)&WS_EX_TOPMOST)
                SetWindowPos(s.hwnd,HWND_NOTOPMOST,0,0,0,0,SWP_NOACTIVATE|SWP_NOMOVE|SWP_NOSIZE);
            after=drag_.source==&s?HWND_TOP:HWND_BOTTOM;
        } else if (s.view==View::MenuBar && visible && (GetWindowLongPtrW(s.hwnd,GWL_EXSTYLE)&WS_EX_TOPMOST)) {
            // 已显示且已置顶的状态栏在托盘/时间刷新时保持现有置顶次序，不抢占其他置顶悬浮工具栏之上。
            flags|=SWP_NOZORDER|SWP_NOOWNERZORDER;
        }
        if (IsIconic(s.hwnd)) ShowWindow(s.hwnd,SW_SHOWNOACTIVATE);
        SetWindowPos(s.hwnd,after,r.left,r.top,w,h,flags);
    }
    if (s.view==View::MenuBar) {
        if ((!same || force || !visible || !EqualRect(&r,&old)) && !PresentStatus())
            ShowWindow(s.hwnd,SW_HIDE);
    } else if (!same || force || !visible) InvalidateRect(s.hwnd,nullptr,FALSE);
}

void App::SetZoneStyle(ZoneStyle style) {
    if (model_.zoneStyle==style) return;
    model_.zoneStyle=style;
    Changed(false);
    SyncZoneStyle();
}

void App::SyncZoneStyle() {
    if (IsWindowVisible(board_.hwnd)) InvalidateRect(board_.hwnd,nullptr,FALSE);
    for (auto& [id,s]:zones_) {
        zoneOpacity(s->hwnd,model_.zoneStyle,palette_);
        if (IsWindowVisible(s->hwnd)) InvalidateRect(s->hwnd,nullptr,FALSE);
    }
}

void App::RenderZones(const Surface* adjusted) {
    if (closing_ || preparing_!=Preparing::Ready || drag_.source) return;
    for (auto it=zones_.begin();it!=zones_.end();) {
        if (model_.zones.contains(it->first)) {++it; continue;}
        DestroyWindow(it->second->hwnd);
        it=zones_.erase(it);
    }
    auto layouts=(active_ || (model_.showZones && model_.desktopReady))?model_.Zones():std::vector<Layout>{};
    for (auto& [id,s]:zones_) {
        if (std::none_of(layouts.begin(),layouts.end(),[&](const Layout& l){return l.zone==id;}))
            ShowWindow(s->hwnd,SW_HIDE);
    }
    for (auto& layout:layouts) {
        auto& s=zones_[layout.zone];
        // 移动或调整大小期间文件快照被冻结。松手后只更新有几何变化的邻居，
        // 避免给整张桌面重设标题、裁剪区域和层级。
        if (adjusted && s && s.get()!=adjusted) {
            Position(*s,std::move(layout));
            continue;
        }
        const std::wstring title=L"Lume · "+model_.ZoneTitle(layout.zone);
        if (!s) {
            s=std::make_unique<Surface>(this,View::Zone);
            if (!Create(*s,L"Lume.Zone",title.c_str())) { zones_.erase(layout.zone); continue; }
        } else SetWindowTextW(s->hwnd,title.c_str());
        Position(*s,std::move(layout),true);
    }
    // 必须先有可见且可操作的替代分区。创建失败不能让桌面只剩壁纸。
    if (model_.showZones && model_.desktopReady && board_.hwnd && watchingFiles_) {
        const bool ready=!model_.files.empty() && !layouts.empty() &&
            std::ranges::all_of(layouts,[&](const Layout& l) {
                const auto it=zones_.find(l.zone);
                return it!=zones_.end() && IsWindowVisible(it->second->hwnd);
            });
        if (ready && zoneRetry_.pending && !shell_.IconsHidden()) return;
        if (ready!=shell_.IconsHidden()) ApplyIcons(ready);
        if (ready && !shell_.IconsHidden() && zoneRetry_.Schedule(board_.hwnd)) return;
        zoneRetry_.Cancel(board_.hwnd);
        if (!model_.files.empty() && (!ready || !shell_.IconsHidden())) {
            model_.Suspend(&Model::showZones);
            active_=false;
            SyncDesktop();
            ApplyIcons(false);
            for (auto& [id,s]:zones_) ShowWindow(s->hwnd,SW_HIDE);
            ShowWindow(board_.hwnd,SW_HIDE);
            NotifyProblem(L"桌面分区未就绪，已保留系统桌面。可在设置中重试。");
            RefreshSettings();
        }
    }
}

void App::Render(bool layoutBoard) {
    if (closing_ || inLayout_ || preparing_!=Preparing::Ready || mission_.Active()) return;
    inLayout_=true;
    ++renders_;
    const bool blocked=fullScreen_ && !active_;
    const bool change=model_.overlay!=active_;
    model_.overlay=active_;
    if (active_) Position(board_,model_.Board(),layoutBoard);
    else if (IsWindowVisible(board_.hwnd)) {
        SetHot(board_,-1);
        ShowWindow(board_.hwnd,SW_HIDE);
    }
    // 桌面先获得焦点，旧窗口可能仍在收起。分区等主屏真正空出后再置前。
    const bool reveal=desktopFront_ && !parkResults_.Pending() && !rail_.strip.transition.Active() &&
        std::ranges::none_of(model_.windows,[&](const auto& w){
            return !w.isMinimized &&
                   (model_.displays.empty() || w.monitor==model_.displays.front());
        });
    const bool raised=zonesFront_!=reveal;
    zonesFront_=reveal;
    if (change || layoutBoard || raised) RenderZones();
    if (layoutBoard && calendar_.hwnd && IsWindowVisible(calendar_.hwnd)) Position(calendar_,CalendarPanel(model_),true);
    if (layoutBoard && IsWindowVisible(control_.hwnd)) Position(control_,model_.Control(),true);
    if (layoutBoard && IsWindowVisible(downloads_.hwnd)) Position(downloads_,model_.Downloads(stackCenter_),true);
    if (trayPanel_.hwnd && IsWindowVisible(trayPanel_.hwnd) && (blocked || layoutBoard || active_))
        TrayPanel(!blocked && !active_,trayPanel_.layout.offset);
    if (blocked) {
        HideDock(dock_);
        ShowWindow(bar_.hwnd,SW_HIDE);
    } else {
        const bool dock=model_.showDock && !IsRectEmpty(&dockBounds_) && !shell_.Peeking();
        if ((model_.showMenuBar && !IsRectEmpty(&menuBounds_)) || (model_.StatusAtDock() && dock)) {
            Position(bar_,model_.MenuBar(),layoutBoard || (model_.showMenuBar && dockDirty_));
            if (!IsWindowVisible(bar_.hwnd)) {
                if (model_.StatusAtDock()) FailDock();
                else {
                    SuspendBar(false);
                    NotifyProblem(L"顶部状态栏无法显示，已暂停。可在设置中重试。");
                    SetTimer(board_.hwnd,DisplayRefresh,100,nullptr);
                }
            }
        } else ShowWindow(bar_.hwnd,SW_HIDE);
        if (!dock || !model_.showDock) HideDock(dock_);
        else PlaceDock(dock_,model_.Dock(),layoutBoard || change);
    }
    if (stage_.Enabled()) EachRail([&](Surface& s){RenderRail(s,layoutBoard || previewsDirty_);});
    previewsDirty_=dockDirty_=false;
    inLayout_=false;
}

void App::Board(bool show,int frontZone) {
    if (show) mission_.Close();
    if (drag_.source) EndDrag(true);
    active_=show;
    SyncDesktop();
    model_.selectedFile.clear();
    if (show) {
        StackDownloads(false);
        Calendar(false);
        Control(false);
        RefreshWindows();
        SetForegroundWindow(board_.hwnd);
        // 分区挤在一起时，创建、重命名和定位都应立即露出目标，保留原有布局。
        if (auto it=zones_.find(frontZone);it!=zones_.end())
            SetWindowPos(it->second->hwnd,HWND_TOPMOST,0,0,0,0,SWP_NOACTIVATE|SWP_NOMOVE|SWP_NOSIZE);
    } else {
        Render();
        QueueRefresh();
    }
    AutoRails();
}

} // namespace lume
