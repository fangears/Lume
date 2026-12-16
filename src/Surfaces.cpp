#include "App.h"
#include "TopPanels.h"
#include "ZoneMaterial.h"
#include <algorithm>
#include <cmath>

namespace lume {
namespace {
void clipSurface(const Surface& s,int w,int h,int d) {
    auto clip=CreateRoundRectRgn(0,0,w+1,h+1,d,d);
    if (clip && !SetWindowRgn(s.hwnd,clip,FALSE)) DeleteObject(clip);
}
void zoneOpacity(HWND hwnd,ZoneStyle style,const DockPalette& palette) {
    const BYTE want=ZoneMaterial(style,&palette).Opacity();
    BYTE current{};
    if (!GetLayeredWindowAttributes(hwnd,nullptr,&current,nullptr) || current!=want)
        SetLayeredWindowAttributes(hwnd,0,want,LWA_ALPHA);
}
} // namespace

void App::Position(Surface& s,Layout layout,bool force) {
    int dpi=s.Scale(dpi_);
    RECT r=layout.bounds.pixels(dpi);
    const auto& container=s.band.screen?s.band.bounds:work_;
    OffsetRect(&r,container.left,container.top);
    if (s.view==View::MenuBar && reserved_) r=menuBounds_;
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
            OffsetRect(&r,0,-PanelPose::Sample(value,dpi).lift);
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
    if ((resize || !visible || force) && s.view!=View::MenuBar)
        clipSurface(s,w,h,MulDiv(2*Radius(s.view,s.layout),dpi,96));
    if (!EqualRect(&r,&old) || !visible || force) {
        HWND after=HWND_TOPMOST;
        // 系统的“显示桌面”会把壁纸层临时抬到普通窗口上方。
        // 此时让分区浮在壁纸上，应用重新获得焦点后再放回桌面底层。
        if (s.view==View::Zone && !active_ && !zonesFront_) {
            if (GetWindowLongPtrW(s.hwnd,GWL_EXSTYLE)&WS_EX_TOPMOST)
                SetWindowPos(s.hwnd,HWND_NOTOPMOST,0,0,0,0,SWP_NOACTIVATE|SWP_NOMOVE|SWP_NOSIZE);
            after=drag_.source==&s?HWND_TOP:HWND_BOTTOM;
        }
        if (IsIconic(s.hwnd)) ShowWindow(s.hwnd,SW_SHOWNOACTIVATE);
        SetWindowPos(s.hwnd,after,r.left,r.top,w,h,SWP_NOACTIVATE|SWP_SHOWWINDOW);
    }
    if (!same || force || !visible) InvalidateRect(s.hwnd,nullptr,FALSE);
}

void App::SetZoneStyle(ZoneStyle style) {
    if (model_.zoneStyle==style) return;
    model_.zoneStyle=style;
    Changed(false);
    if (IsWindowVisible(board_.hwnd)) InvalidateRect(board_.hwnd,nullptr,FALSE);
    for (auto& [id,s]:zones_) {
        zoneOpacity(s->hwnd,style,palette_);
        if (IsWindowVisible(s->hwnd)) InvalidateRect(s->hwnd,nullptr,FALSE);
    }
}

void App::RenderZones() {
    if (drag_.source) return;
    for (auto it=zones_.begin();it!=zones_.end();) {
        if (model_.zones.contains(it->first)) {++it; continue;}
        DestroyWindow(it->second->hwnd);
        it=zones_.erase(it);
    }
    auto layouts=(active_ || model_.showZones)?model_.Zones():std::vector<Layout>{};
    for (auto& [id,s]:zones_) {
        if (std::none_of(layouts.begin(),layouts.end(),[&](const Layout& l){return l.zone==id;}))
            ShowWindow(s->hwnd,SW_HIDE);
    }
    for (auto& layout:layouts) {
        auto& s=zones_[layout.zone];
        const std::wstring title=L"Lume · "+model_.zones.at(layout.zone).title;
        if (!s) {
            s=std::make_unique<Surface>(this,View::Zone);
            if (!Create(*s,L"Lume.Zone",title.c_str())) { zones_.erase(layout.zone); continue; }
        } else SetWindowTextW(s->hwnd,title.c_str());
        Position(*s,std::move(layout),true);
    }
}

void App::Render(bool layoutBoard) {
    if (closing_ || inLayout_) return;
    inLayout_=true;
    ++renders_;
    const bool blocked=fullScreen_ && !active_;
    const bool change=model_.overlay!=active_;
    model_.stageMode=stage_.Enabled();
    model_.overlay=active_;
    if (active_) Position(board_,model_.Board(),layoutBoard);
    else if (IsWindowVisible(board_.hwnd)) {
        SetHot(board_,-1);
        ShowWindow(board_.hwnd,SW_HIDE);
    }
    // 桌面先获得焦点，旧窗口可能仍在收起。分区等主屏真正空出后再置前。
    const bool reveal=desktopFront_ && !rail_.strip.transition.Active() &&
        std::ranges::none_of(model_.windows,[&](const auto& w){
            return w.stillOnStage && !w.isMinimized &&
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
        if (reserved_) Position(bar_,model_.MenuBar(),layoutBoard);
        else ShowWindow(bar_.hwnd,SW_HIDE);
        InvalidateRect(bar_.hwnd,nullptr,FALSE);
        if (shell_.Peeking()) HideDock(dock_);
        else PlaceDock(dock_,model_.Dock(),layoutBoard || change);
    }
    EachRail([&](Surface& s){RenderRail(s,layoutBoard || previewsDirty_);});
    previewsDirty_=dockDirty_=false;
    inLayout_=false;
}

void App::Board(bool show,int frontZone) {
    if (drag_.source) EndDrag(true);
    active_=show;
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
