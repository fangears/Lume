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
    return item && item->Identity().Live();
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
        if (model_.stageMode && std::find(displays.begin()+1,displays.end(),it->first)!=displays.end()) {++it;continue;}
        it->second->strip.Clear();
        DestroyWindow(it->second->hwnd);
        it=sideRails_.erase(it);
    }
    if (!model_.stageMode) return;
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
        const auto reserved=bars_.Side(screen);
        if (!IsRectEmpty(&reserved)) {
            if (bars_.Right(screen)) bounds.right=reserved.right;
            else bounds.left=reserved.left;
        }
        s->band={screen,bounds,static_cast<int>(dpi)};
    }
    previewsDirty_=dockDirty_=true;
}

bool App::AnyRail() const {
    if (!stage_.Enabled()) return false;
    if (rail_.strip.open && rail_.layout.count) return true;
    return std::ranges::any_of(sideRails_,[](const auto& it){return it.second->strip.open && it.second->layout.count;});
}
void App::ClearPreviews() {
    EachRail([](Surface& s) {
        KillTimer(s.hwnd,RailHover);
        KillTimer(s.hwnd,RailLeave);
        s.pointer={};
        s.tracking=s.edgeLatched=false;
        s.strip.Clear();
        s.strip.slide.duration=0;
        s.strip.offset=0;
        s.layout={};
        if (s.hwnd) ShowWindow(s.hwnd,SW_HIDE);
    });
    previewsDirty_=true;
}

void App::RenderRail(Surface& s,bool force) {
    if (!stage_.Enabled()) return;
    auto& strip=s.strip;
    auto layout=model_.Rail(strip.open || strip.slide.duration,s.band.screen,bandHeight(s),strip.offset);
    if (!layout.count) {
        if (IsWindowVisible(s.hwnd)) ShowWindow(s.hwnd,SW_HIDE);
        if (s.layout.count || strip.Overlay()) strip.Clear();
        s.layout={};
        s.layout.rightRail=layout.rightRail;
        s.pointer={};
        s.tracking=s.edgeLatched=false;
        KillTimer(s.hwnd,RailHover);
        KillTimer(s.hwnd,RailLeave);
        strip.slide.duration=0;
        return;
    }
    if (s.layout.count && layout.rightRail!=s.layout.rightRail) {
        // 换边时终止旧屏幕位置的过渡，避免把整排缩略图横扫过前台窗口。
        KillTimer(s.hwnd,RailHover);
        KillTimer(s.hwnd,RailLeave);
        strip.transition.Stop();
        strip.Clear();
        strip.slide.duration=0;
        s.tracking=s.edgeLatched=false;
        if (!strip.open && !layout.collapsed)
            layout=model_.Rail(false,s.band.screen,bandHeight(s),strip.offset);
    }
    const bool changed=s.layout!=layout;
    if (!changed && !force && IsWindowVisible(s.hwnd)) return;
    if (changed) {
        s.pointer.pressed=-1;
        SetHot(s,-1);
        if (layout.collapsed!=s.layout.collapsed) {
            s.tracking=false;
            s.edgeLatched=layout.collapsed && s.layout.count && GetCursorPos(&s.edgeAt);
        }
    }
    strip.offset=layout.offset;
    s.layout=std::move(layout);
    const auto destination=s.layout.RailPosition(s.band.bounds,s.Scale(dpi_));
    if (!s.layout.collapsed) {
        auto r=s.band.bounds;
        const auto travel=MulDiv(s.layout.bounds.w,s.Scale(dpi_),96);
        if (s.layout.rightRail) {r.left=r.right;r.right+=travel;}
        else {r.right=r.left;r.left-=travel;}
        s.neighborEdge=MonitorFromRect(&r,MONITOR_DEFAULTTONULL)!=nullptr;
    }
    const bool animate=animations_ && model_.stageAnimations && !strip.slide.duration && !switchingSpace_ && !drag_.source;
    strip.Sync(s.hwnd,s.layout,model_,s.Scale(dpi_),s.pointer,palette_,destination,animate);
    if (strip.Moving()) clock_.Request();
    MoveRail(s,Clock::now());
    if (strip.open) strip.AlignCards();
}
void App::MoveRail(Surface& s,Clock::time_point now) {
    auto& state=s.strip;
    const auto& area=s.band.bounds;
    const double shown=state.slide.duration?state.slide.Value(now):1.;
    const auto at=s.layout.RailPosition(area,s.Scale(dpi_),shown);
    const auto width=MulDiv(s.layout.bounds.w,s.Scale(dpi_),96);
    const auto outside=s.layout.rightRail?at.x+width-area.right:area.left-at.x;
    state.Place(s.hwnd,at,s.neighborEdge?std::max(0L,outside):0);
}

void App::ArmRail(Surface& s,bool show,bool hover) {
    if (!stage_.Enabled()) return;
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
    if (!stage_.Enabled()) return;
    if (!hover) desktopRevealed_=false;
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
    if (!stage_.Enabled()) return;
    desktopRevealed_=false;
    const bool show=!s.strip.open;
    if (show) RefreshWindows(false);
    s.strip.pinned=show;
    ArmRail(s,show);
    if (stage_.Enabled()) UpdateStageSpace();
    else Render(false);
}

bool App::OverlapsStage(const Surface& s,HWND foreground) const {
    if (fullScreenMonitor_==s.band.screen) return !fullScreenFitted_;
    if (active_) return false;
    // 临时弹窗、隐藏的托盘宿主和别屏窗口都不改变本屏主窗口的遮挡范围。
    const auto item=std::ranges::find(model_.windows,foreground,&WindowItem::handle);
    const auto* local=model_.FrontOn(s.band.screen);
    if (desktopFront_ || (local && local->handle!=foreground) ||
        (item!=model_.windows.end() && !item->stageEligible) || !IsWindowVisible(foreground) ||
        MonitorFromWindow(foreground,MONITOR_DEFAULTTONULL)!=s.band.screen) {
        if (!valid(local) || !IsWindowVisible(local->handle)) return false;
        foreground=local->handle;
    }
    RECT area{};
    if (!foreground || IsIconic(foreground)) return false;
    if (FAILED(DwmGetWindowAttribute(foreground,DWMWA_EXTENDED_FRAME_BOUNDS,&area,sizeof(area))) &&
        !GetWindowRect(foreground,&area)) return false;
    const auto side=bars_.Side(s.band.screen);
    const int slack=MulDiv(12,s.band.dpi,96);
    if (!IsRectEmpty(&side) && IsZoomed(foreground) &&
        (bars_.Right(s.band.screen)?area.right<=side.left+slack:area.left>=side.right-slack)) return false;
    const auto& band=s.band.bounds;
    const int inner=MulDiv(181,s.band.dpi,96),outer=MulDiv(6,s.band.dpi,96);
    const auto start=s.layout.rightRail?band.right-inner:band.left+outer;
    const auto end=s.layout.rightRail?band.right-outer:band.left+inner;
    return area.left<end && area.right>start && area.top<band.bottom && area.bottom>band.top;
}

void App::AutoRails() {
    if (!stage_.Enabled() || drag_.source || menuOpen_) return;
    bool changed=false;
    const auto foreground=GetForegroundWindow();
    EachRail([&](Surface& s) {
        if (inside(s)) return;
        const bool show=desktopRevealed_ || (s.strip.pinned && !OverlapsStage(s,foreground));
        if (s.strip.open==show) return;
        ArmRail(s,show);
        changed=true;
    });
    if (changed) Render(false);
}
void App::RevealEdge(Surface& s,POINT cursor) {
    if (!stage_.Enabled() || s.strip.open || !s.layout.count || !s.layout.collapsed || !IsWindowVisible(s.hwnd)) return;
    // 允许从细条稍稍向屏内回移，穿过接缝进入另一块屏幕则取消。
    RECT target{};
    if (!GetWindowRect(s.hwnd,&target)) return;
    const int reach=MulDiv(14,s.Scale(dpi_),96);
    if (s.layout.rightRail) target.left-=reach;
    else target.right+=reach;
    if (!PtInRect(&target,cursor)) return;
    // 直接用本屏最近的窗口快照起动。窗口复核不阻塞首帧，也无需重画其他屏幕。
    ArmRail(s,true,true);
    RenderRail(s,false);
    QueueRefresh();
}

void App::RailTimer(Surface& s,UINT_PTR id) {
    KillTimer(s.hwnd,id);
    if (!stage_.Enabled() || menuOpen_ || drag_.source) return;
    if (id==RailHover) {
        POINT p{};
        if (GetCursorPos(&p) && !(GetAsyncKeyState(VK_LBUTTON)&0x8000) &&
            !(GetAsyncKeyState(VK_RBUTTON)&0x8000)) RevealEdge(s,p);
    } else if (id==RailLeave && !desktopRevealed_ && s.strip.open && !inside(s) && (!s.strip.pinned || OverlapsStage(s))) {
        ArmRail(s,false);
        RenderRail(s,false);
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
    auto layout=model_.Rail(true,band.screen,bandHeight(*s),s->strip.offset,target);
    const Button* found=nullptr;
    for (const auto& b:layout.buttons) {
        if (b.action!=Action::Switch) continue;
        if (SameStageCard(model_.windows[b.index],item)) {found=&b;break;}
    }
    if (!found && !layout.buttons.empty()) found=&layout.buttons.front();
    if (!found) layout.bounds={0,(bandHeight(*s)-110)/2,180,110};
    const auto card=found?found->box:Box{layout.rightRail?0:6,0,174,110};
    auto dest=PreviewArea(card,layout.rightRail).pixels(band.dpi);
    const auto at=layout.RailPosition(band.bounds,band.dpi);
    OffsetRect(&dest,at.x,at.y);
    return dest;
}
RECT App::DockOrigin(const Surface& s,const WindowItem& app,Box fallback) const {
    for (const auto& b:s.layout.buttons) {
        if (b.action==Action::Switch && b.index>=0 && size_t(b.index)<model_.windows.size() &&
            model_.windows[b.index].Identity()==app.Identity()) {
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
    if (!stage_.Enabled() || !animations_ || !model_.stageAnimations || switchingSpace_) return;
    auto leaving=valid(old)?old->handle:nullptr;
    auto entering=valid(next)?next->handle:nullptr;
    const auto monitor=entering?next->monitor:leaving?old->monitor:nullptr;
    auto* rail=RailFor(monitor);
    if (!rail || !monitor || (monitor==fullScreenMonitor_ && !fullScreenFitted_)) return;
    // 分屏由系统保持多扇窗口的相对位置，单窗动效会在交接时遮住其余成员。
    if ((old && old->snapGroup) || (next && next->snapGroup)) {StopTransition(monitor);return;}
    auto& effect=rail->strip.transition;
    const bool continuing=effect.Active();
    const GlassBand* background=nullptr;
    if (stage_.Enabled() && (entering || leaving)) {
        MONITORINFO info{sizeof(info)};
        // 手动组合中继续留在台前的窗口不能被壁纸过渡层盖住。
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
    // 找到当前最底层的可见壳窗口（程序坞/状态栏/侧栏），将转场宿主锚定在其正下方，
    // 防止转场画面或底部遮罩压盖程序坞和侧栏。
    HWND shellFloor=nullptr;
    auto pickFloor=[&](HWND candidate) {
        if (!candidate || !IsWindowVisible(candidate) ||
            !(GetWindowLongPtrW(candidate,GWL_EXSTYLE)&WS_EX_TOPMOST)) return;
        if (!shellFloor) {shellFloor=candidate;return;}
        for (HWND probe=GetWindow(shellFloor,GW_HWNDNEXT);probe;probe=GetWindow(probe,GW_HWNDNEXT))
            if (probe==candidate) {shellFloor=candidate;return;}
    };
    const bool primary=!model_.displays.empty() && monitor==model_.displays.front();
    if (primary) {
        pickFloor(dock_.hwnd);
        pickFloor(bar_.hwnd);
    }
    pickFloor(rail->hwnd);
    pickFloor(rail->strip.Overlay());
    const bool coverBottom=primary && model_.HideNativeTaskbar() && IsWindowVisible(dock_.hwnd);
    if (effect.Start(leaving,from,entering,to,previousFrame,background,shellFloor,coverBottom)) {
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
void App::AnimateStageChange(WindowIdentity previous,RECT previousFrame,RECT arrival,bool wasMinimized) {
    const auto& apps=model_.windows;
    const auto old=std::ranges::find(apps,previous,&WindowItem::Identity);
    const auto next=std::ranges::find_if(apps,[](const auto& item) {return item.isActive && !item.isMinimized;});
    const auto monitor=next!=apps.end()?next->monitor:old!=apps.end()?old->monitor:nullptr;
    if (const auto* rail=RailFor(monitor);rail && rail->strip.transition.Active()) {
        const auto& current=rail->strip.transition;
        // 系统先报告正在退场的窗口最小化，随后才报告新焦点。只去重同一次切换。
        if ((next!=apps.end() && next->handle==current.Arriving()) ||
            (next==apps.end() && old!=apps.end() && previous.handle==current.Departing())) return;
    }
    const bool parked=old!=apps.end() && stage_.Enabled() && stage_.JustParked(*old,space_.id);
    // 仅替台前调度自己收起的窗口播放侧栏转场。主动最小化由程序坞处理。
    const bool minimize=old!=apps.end() && (parked || (old->isMinimized && old->stageParked));
    const bool restore=next!=apps.end() && (wasMinimized || parked);
    if (!minimize && !restore) return;
    const auto* leaving=minimize?&*old:nullptr;
    const auto* entering=restore?&*next:nullptr;
    if (entering && IsRectEmpty(&arrival)) arrival=CardFor(*entering);
    TransitionTo(leaving,leaving?CardFor(*leaving,leaving->stillOnStage?GetShellWindow():nullptr):RECT{},
                 entering,arrival,previousFrame);
}
} // namespace lume
