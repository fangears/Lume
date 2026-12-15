#include "App.h"
#include <shellscalingapi.h>
#include <algorithm>
#include <cmath>

namespace lume {
namespace {
bool inside(const Surface& s) {
    RECT r{};
    POINT pt{};
    return IsWindowVisible(s.hwnd) && GetCursorPos(&pt) && GetWindowRect(s.hwnd,&r) && PtInRect(&r,pt) &&
           WindowFromPoint(pt)==s.hwnd;
}
int bandHeight(const Surface& s) {
    const auto& b=s.band;
    return MulDiv(b.bounds.bottom-b.bounds.top,96,std::max(1,b.dpi));
}
bool valid(const WindowItem* item) {
    DWORD pid{};
    return item && GetWindowThreadProcessId(item->handle,&pid) && item->processId==pid;
}
}

Surface* App::RailFor(HMONITOR screen) {
    if (!screen || rail_.band.screen==screen) return &rail_;
    const auto it=sideRails_.find(screen);
    return it==sideRails_.end()?nullptr:it->second.get();
}

void App::CreateRails() {
    if (model_.displays.empty()) return;
    rail_.band={model_.displays.front(),work_,dpi_};
    const auto& displays=model_.displays;
    for (auto it=sideRails_.begin();it!=sideRails_.end();) {
        if (std::find(displays.begin()+1,displays.end(),it->first)!=displays.end()) {++it;continue;}
        it->second->strip.Clear();
        DestroyWindow(it->second->hwnd);
        it=sideRails_.erase(it);
    }
    for (size_t i=1;i<displays.size();++i) {
        const auto screen=displays[i];
        MONITORINFO info{sizeof(info)};
        if (!GetMonitorInfoW(screen,&info)) continue;
        auto& s=sideRails_[screen];
        if (!s) {
            s=std::make_unique<Surface>(this,View::Rail);
            if (!Create(*s,L"Lume.SideRail",L"Lume · 台前调度")) {sideRails_.erase(screen);continue;}
            s->strip.open=rail_.strip.open;
            s->strip.pinned=rail_.strip.pinned;
        }
        UINT dpi=96,y=96;
        GetDpiForMonitor(screen,MDT_EFFECTIVE_DPI,&dpi,&y);
        auto bounds=info.rcWork;
        const auto reserved=bars_.Left(screen);
        if (!IsRectEmpty(&reserved)) bounds.left=reserved.left;
        s->band={screen,bounds,static_cast<int>(dpi)};
    }
    EachRail([](Surface& s) {
        RECT r=s.band.bounds;
        r.right=r.left;
        r.left-=MulDiv(185,s.band.dpi,96);
        s.neighborLeft=MonitorFromRect(&r,MONITOR_DEFAULTTONULL)!=nullptr;
    });
    previewsDirty_=dockDirty_=true;
}

bool App::AnyRail() const {
    if (rail_.strip.open && rail_.layout.count) return true;
    return std::ranges::any_of(sideRails_,[](const auto& it){return it.second->strip.open && it.second->layout.count;});
}
void App::ClearPreviews() {
    EachRail([](Surface& s) {
        s.strip.Clear();
        s.strip.slide.duration=0;
        s.strip.offset=0;
        s.layout={};
        if (s.hwnd) ShowWindow(s.hwnd,SW_HIDE);
    });
    previewsDirty_=true;
}

void App::RenderRail(Surface& s,bool force) {
    auto& strip=s.strip;
    const bool blocked=fullScreenMonitor_ && fullScreenMonitor_==s.band.screen && !fullScreenFitted_ && !active_;
    auto layout=blocked?Layout{}:model_.Rail(strip.open || strip.slide.duration,s.band.screen,bandHeight(s),strip.offset);
    if (!layout.count) {
        if (IsWindowVisible(s.hwnd)) ShowWindow(s.hwnd,SW_HIDE);
        if (s.layout.count || strip.Overlay()) strip.Clear();
        s.layout={};
        s.pointer={};
        s.tracking=false;
        strip.slide.duration=0;
        return;
    }
    const bool changed=s.layout!=layout;
    if (!changed && !force && IsWindowVisible(s.hwnd)) return;
    if (changed) {
        s.pointer.pressed=-1;
        SetHot(s,-1);
    }
    strip.offset=layout.offset;
    s.layout=std::move(layout);
    const auto r=s.layout.bounds.pixels(s.Scale(dpi_));
    const POINT destination{s.band.bounds.left+r.left,s.band.bounds.top+r.top};
    const bool animate=animations_ && model_.stageAnimations && !strip.slide.duration && !switchingSpace_ && !drag_.source;
    strip.Sync(s.hwnd,s.layout,model_,s.Scale(dpi_),s.pointer,palette_,destination,animate);
    if (strip.Moving()) clock_.Request();
    MoveRail(s,Clock::now());
    if (strip.open) strip.AlignCards();
}
void App::MoveRail(Surface& s,Clock::time_point now) {
    auto& state=s.strip;
    const auto& area=s.band.bounds;
    const auto r=s.layout.bounds.pixels(s.Scale(dpi_));
    const double shown=state.slide.duration?state.slide.Value(now):1.;
    const int dx=static_cast<int>(std::lround((shown-1.)*r.right));
    const POINT at{area.left+r.left+dx,area.top+r.top};
    state.Place(s.hwnd,at,s.neighborLeft?std::max(0L,area.left-at.x):0);
}

void App::ArmRail(Surface& s,bool show,bool hover) {
    auto& strip=s.strip;
    KillTimer(s.hwnd,RailLeave);
    KillTimer(s.hwnd,RailHover);
    if (show!=strip.open) {
        auto now=Clock::now();
        const auto start=strip.slide.duration?strip.slide.Value(now):strip.open?1.:0.;
        strip.open=show;
        if (show) strip.offset=0;
        const int duration=animations_ && model_.stageAnimations && (show || s.layout.count)?
            static_cast<int>((show?218:171)*std::sqrt(std::abs(start-(show?1.:0.)))):0;
        strip.slide.Begin(start,show?1.:0.,duration);
        if (duration) {
            ++slides_;
            clock_.Request();
        }
    }
    if (show && (hover || OverlapsStage(s))) SetTimer(s.hwnd,RailLeave,hover?900:8000,nullptr);
}

void App::Rail(bool show,bool hover) {
    if (show) RefreshWindows(false);
    bool rearrange=false;
    EachRail([&](Surface& s) {
        if (!hover) {
            rearrange|=show!=s.strip.pinned;
            s.strip.pinned=show;
        }
        ArmRail(s,show,hover);
    });
    if (rearrange && stage_.Enabled()) UpdateStageSpace();
    else Render(false);
}
void App::ToggleRail(Surface& s) {
    const bool show=!s.strip.open;
    if (show) RefreshWindows(false);
    s.strip.pinned=show;
    ArmRail(s,show);
    if (stage_.Enabled()) UpdateStageSpace();
    else Render(false);
}

bool App::OverlapsStage(const Surface& s) const {
    if (fullScreenMonitor_==s.band.screen) return !fullScreenFitted_;
    if (active_ || desktopFront_) return false;
    const auto foreground=GetForegroundWindow();
    RECT area{};
    if (!foreground || IsIconic(foreground)) return false;
    if (FAILED(DwmGetWindowAttribute(foreground,DWMWA_EXTENDED_FRAME_BOUNDS,&area,sizeof(area))) &&
        !GetWindowRect(foreground,&area)) return false;
    const auto left=bars_.Left(s.band.screen);
    if (!IsRectEmpty(&left) && IsZoomed(foreground) && MonitorFromWindow(foreground,MONITOR_DEFAULTTONULL)==s.band.screen &&
        area.left>=left.right-MulDiv(12,s.band.dpi,96)) return false;
    const auto& band=s.band.bounds;
    return area.left<band.left+MulDiv(181,s.band.dpi,96) && area.right>band.left+MulDiv(6,s.band.dpi,96)
           && area.top<band.bottom && area.bottom>band.top;
}

void App::AutoRails() {
    if (drag_.source || menuOpen_) return;
    bool changed=false;
    EachRail([&](Surface& s) {
        if (inside(s)) return;
        auto show=s.strip.pinned && !OverlapsStage(s);
        if (s.strip.open==show) return;
        ArmRail(s,show);
        changed=true;
    });
    if (changed) Render(false);
}
void App::RailTimer(Surface& s,UINT_PTR id) {
    KillTimer(s.hwnd,id);
    if (menuOpen_ || drag_.source) return;
    if (id==RailHover && !s.strip.open && inside(s)) {
        RefreshWindows(false);
        ArmRail(s,true,true);
        Render(false);
    } else if (id==RailLeave && !inside(s) && (!s.strip.pinned || OverlapsStage(s))) {
        ArmRail(s,false);
        Render(false);
    }
}

// 在窗口列表重新排序之前保存入场来源。退场时以本屏最近项目的第一格为目标。
RECT App::CardFor(const WindowItem& item,HWND target) {
    auto* s=RailFor(item.monitor);
    if (!s) return {};
    if (!target) {
        auto r=s->strip.Origin(item.handle);
        if (!IsRectEmpty(&r)) return r;
    }
    const auto& band=s->band;
    const auto layout=model_.Rail(true,band.screen,bandHeight(*s),s->strip.offset,target);
    const Button* found=nullptr;
    for (const auto& b:layout.buttons) {
        if (SameApp(model_.windows[b.index],item)) {found=&b;break;}
    }
    if (!found && !layout.buttons.empty()) found=&layout.buttons.front();
    auto card=found?PreviewArea(found->box):Box{10,bandHeight(*s)/2-48,160,96};
    card.x+=layout.bounds.x;
    card.y+=layout.bounds.y;
    auto dest=card.pixels(band.dpi);
    OffsetRect(&dest,band.bounds.left,band.bounds.top);
    return dest;
}
RECT App::DockOrigin(const Surface& s,const WindowItem& app,Box fallback) const {
    for (const auto& b:s.layout.buttons) {
        if (b.action==Action::Switch && b.index>=0 && size_t(b.index)<model_.windows.size() &&
            SameApp(model_.windows[b.index],app)) {
            fallback=b.icon.w?b.icon:b.box;
            break;
        }
    }
    if (!fallback.w) return {};
    auto r=fallback.pixels(s.Scale(dpi_));
    MapWindowPoints(s.hwnd,nullptr,reinterpret_cast<LPPOINT>(&r),2);
    return r;
}
void App::StopTransition(HMONITOR screen) {
    EachRail([&](Surface& s) {
        if (screen && screen!=s.band.screen) return;
        s.strip.transition.Stop();
        s.strip.Handoff();
    });
}
void App::TransitionTo(const WindowItem* old,RECT from,const WindowItem* next,RECT to,RECT previousFrame) {
    if (!animations_ || !model_.stageAnimations || switchingSpace_) return;
    auto leaving=valid(old)?old->handle:nullptr;
    auto entering=valid(next)?next->handle:nullptr;
    const auto monitor=entering?next->monitor:leaving?old->monitor:nullptr;
    auto* rail=RailFor(monitor);
    if (!rail || !monitor || (monitor==fullScreenMonitor_ && !fullScreenFitted_)) return;
    auto& effect=rail->strip.transition;
    const bool continuing=effect.Active();
    const GlassBand* background=nullptr;
    if (stage_.Enabled() && (entering || leaving)) {
        MONITORINFO info{sizeof(info)};
        // 合组及同应用多窗口切换时，继续留在台前的窗口不能被壁纸过渡层盖住。
        const bool shared=std::ranges::any_of(model_.windows,[&](const auto& item) {
            return item.handle!=entering && item.handle!=leaving && item.monitor==monitor &&
                   !item.isMinimized && stage_.Together(entering?*next:*old,item,space_.id) && valid(&item) &&
                   !IsIconic(item.handle);
        });
        if (!shared && GetMonitorInfoW(monitor,&info)) for (const auto& image:stageBackgrounds_)
            if (EqualRect(&image.monitor,&info.rcMonitor)) {background=&image;break;}
    }
    // 无可靠底图、同组保留窗口等情况下，让系统直接完成切换。不能在真实窗口上再画一份。
    if (!background) {StopTransition(monitor);return;}
    if (effect.Start(leaving,from,entering,to,previousFrame,background)) {
        if (effect.Backed()) ++backed_;
        auto display=!model_.displays.empty() && monitor==model_.displays.front()?nullptr:monitor;
        if (frameScreen_!=display) {
            frameScreen_=display;
            clock_.Refresh(display);
        }
        ++switches_;
        if (leaving && entering && old->monitor==next->monitor) ++pairs_;
        if (continuing) ++redirected_;
        clock_.Request();
    }
    rail->strip.Handoff(effect.Compositing());
}
void App::AnimateStageChange(HWND previous,RECT previousFrame,RECT arrival,bool wasMinimized) {
    const auto& apps=model_.windows;
    const auto old=std::ranges::find(apps,previous,&WindowItem::handle);
    const auto next=std::ranges::find_if(apps,[](const auto& item) {return item.isActive && !item.isMinimized;});
    const auto monitor=next!=apps.end()?next->monitor:old!=apps.end()?old->monitor:nullptr;
    if (const auto* rail=RailFor(monitor);rail && rail->strip.transition.Active()) {
        const auto& current=rail->strip.transition;
        // 系统先报告正在退场的窗口最小化，随后才报告新焦点。只去重同一次切换。
        if ((next!=apps.end() && next->handle==current.Arriving()) ||
            (next==apps.end() && previous && previous==current.Departing())) return;
    }
    const bool parked=old!=apps.end() && stage_.Enabled() && stage_.JustParked(*old,space_.id);
    const bool minimize=old!=apps.end() && (parked || old->isMinimized);
    const bool restore=next!=apps.end() && (wasMinimized || parked);
    if (!minimize && !restore) return;
    const auto* leaving=minimize?&*old:nullptr;
    const auto* entering=restore?&*next:nullptr;
    if (entering && IsRectEmpty(&arrival)) arrival=CardFor(*entering);
    TransitionTo(leaving,leaving?CardFor(*leaving,leaving->stillOnStage?GetShellWindow():nullptr):RECT{},
                 entering,arrival,previousFrame);
}
} // namespace lume
