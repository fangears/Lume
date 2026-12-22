#include "App.h"
#include <algorithm>
#include <cmath>
#include <objbase.h>

namespace lume {
void App::SyncTabs(std::span<const WindowItem> windows) {
    WindowIdentity next;
    if (agentLookup_ && agentLookup_->tabs && (!model_.showDock || !model_.tabPreviews ||
        std::ranges::none_of(windows,[&](const auto& w){return w.Identity()==agentLookup_->window;})))
        ClearAgentLookup();
    if (!closing_ && model_.showDock && model_.tabPreviews) {
        tabs_.Watch(board_.hwnd,tabsReady,windows);
        const auto fg=GetForegroundWindow();
        for (const auto& w:windows) {
            if (w.handle==fg && !w.isMinimized && tabs::Supported(w)) {next=w.Identity();break;}
        }
    } else tabs_.Stop();
    if (browser_==next) return;
    KillTimer(board_.hwnd,RecordTab);
    if (selectionHook_) {UnhookWinEvent(selectionHook_);selectionHook_=nullptr;}
    browser_=next;
    if (!browser_.handle || !browser_.Live()) return;
    // 标题完全相同的两个标签切换时可能没有标题通知。仅跟踪前台浏览器所属线程。
    selectionHook_=SetWinEventHook(EVENT_OBJECT_SELECTION,EVENT_OBJECT_SELECTION,nullptr,OnEvent,
        browser_.process,browser_.thread,WINEVENT_OUTOFCONTEXT|WINEVENT_SKIPOWNPROCESS);
    SetTimer(board_.hwnd,RecordTab,390,nullptr);
}

void App::CheckPreview() {
    if (!dockPreview_.Window()) return;
    const auto source=dockPreview_.Source();
    POINT screen{};
    if (closing_ || switchingSpace_ || menuOpen_ || mission_.Active() || drag_.source ||
        !IsWindowVisible(dock_.hwnd) || !dockPreview_.Valid() ||
        !GetCursorPos(&screen)) {dockPreview_.Hide();return;}
    bool over=dockPreview_.Contains(screen);
    POINT client=screen;
    RECT r{};
    if (!over && ScreenToClient(dock_.hwnd,&client) && GetClientRect(dock_.hwnd,&r) && PtInRect(&r,client)) {
        const int i=IndexAt(dock_,client);
        if (i>=0) {
            const auto& b=dock_.layout.buttons[i];
            if (b.action==Action::Switch || b.action==Action::RestoreWindow) {
                const auto* w=model_.DockItem(b.index);
                over=w && w->Identity()==source;
            }
        }
    }
    // 穿过图标与预览之间的留白时不抢先关闭。仅面板可见时进行短时检查。
    const auto now=GetTickCount64();
    if (over) previewLeaveAt_=0;
    else if (!previewLeaveAt_) previewLeaveAt_=now;
    else if (now-previewLeaveAt_>=240) {dockPreview_.Hide();return;}
    SetTimer(board_.hwnd,PreviewLeave,80,nullptr);
}

void App::PickPreview(UINT_PTR token) {
    WindowIdentity selected;
    tabs::Key key;
    const auto anchor=dockPreview_.Source();
    if (closing_ || switchingSpace_ || menuOpen_ || mission_.Active() || drag_.source ||
        !dockPreview_.Pick(token,selected,key)) return;
    const auto it=std::ranges::find_if(model_.windows,[&](const auto& w){return w.Identity()==selected;});
    if (it==model_.windows.end()) return;
    const auto index=int(it-model_.windows.begin());
    // 点到同应用的兄弟窗口时，它自己的图标可能在另一页。只借用悬停图标的动画起点。
    Box origin{};
    for (const auto& b:dock_.layout.buttons) {
        if ((b.action!=Action::Switch && b.action!=Action::RestoreWindow) ||
            size_t(b.index)>=model_.windows.size()) continue;
        if (b.index==index) {origin=b.box;break;}
        if (model_.windows[b.index].Identity()==anchor && SameApp(*it,model_.windows[b.index])) origin=b.box;
    }
    if (!origin.w) return;
    KillTimer(board_.hwnd,PreviewLeave);
    SetHot(dock_,-1);
    if (SwitchTo(dock_,index,origin,false,true) && model_.tabPreviews && !key.empty()) {
        tabs_.Select(selected,std::move(key));
        SetTimer(board_.hwnd,RecordTab,480,nullptr);
    }
}

void App::LoadPinIcons() {
    if (closing_ || !model_.showDock || iconWorker_.joinable()) return;
    for (auto& pin:model_.pins) {
        if (pin.icon || pin.requested) continue;
        pin.requested=true;
        pendingPins_.push_back({pin.target});
    }
    if (pendingPins_.empty()) return;
    if (!StartWorker(iconWorker_,[this] {
        for (auto& entry:pendingPins_) {
            try {if (auto icon=entry.target.LoadIcon()) entry.icon.reset(icon,DestroyIcon);}
            catch (const std::exception&) {entry.icon.reset();}
        }
        PostMessageW(board_.hwnd,pinIconsReady,0,0);
    })) {
        pendingPins_.clear();
        for (auto& pin:model_.pins) if (!pin.icon) pin.requested=false;
    }
}
void App::PinIconsReady() {
    if (!iconWorker_.joinable()) return;
    iconWorker_.join();
    bool changed=false;
    // 读取期间可能已经取消常驻或重排，按应用身份接回结果。
    for (auto& pin:model_.pins) if (!pin.icon) {
        for (auto& ready:pendingPins_) if (ready.icon && ready.target.Same(pin.target)) {
            pin.icon=std::move(ready.icon);
            changed=true;
            break;
        }
    }
    pendingPins_.clear();
    if (changed && IsWindowVisible(dock_.hwnd)) PresentDock(dock_);
    LoadPinIcons();
}

void App::MoveDockItem(int slot,DockDrop drop) {
    const bool save=drop.pin || model_.Pinned(slot);
    if (!model_.MoveDockItem(slot,drop)) return;
    if (save) {
        Changed(false);
        LoadPinIcons();
        palette_.art.Retain(model_);
    }
}

void App::RefreshGlass() {
    if (glassWorker_.joinable()) {refreshGlass_=true; return;}
    if (!palette_.transparent || closing_) return;
    const bool withStage=model_.stageMode && model_.stageAnimations && animations_;
    const bool withDock=(model_.showDock && model_.dockStyle==DockStyle::Frosted) ||
                        (model_.HasStatus() && model_.dockStyle!=DockStyle::Opaque);
    if (!withDock && !model_.showZones && !active_ && !withStage) {
        if (!palette_.bands.empty()) palette_.Replace({});
        return;
    }
    // 无法启动取色时继续使用已有底图，下一次桌面变化时重新取色。
    StartWorker(glassWorker_,[this,withStage] {
        const auto hr=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
        pendingStage_.clear();
        try {pendingBands_=GlassSource::Load(withStage?&pendingStage_:nullptr);}
        catch (...) {pendingBands_.clear();pendingStage_.clear();}
        if (SUCCEEDED(hr)) CoUninitialize();
        PostMessageW(board_.hwnd,glassReady,0,0);
    });
}

void App::FailDock() {
    if (!model_.showDock || closing_) return;
    SetBarRunning(true,false);
    ApplyVisibility();
    NotifyProblem(L"程序坞无法显示，已交还系统任务栏。可在设置中重试。");
    SetTimer(board_.hwnd,DisplayRefresh,100,nullptr);
}

RECT App::MinimizedIcon(HWND source) const {
    if (!source || !model_.showDock || !IsWindowVisible(dock_.hwnd)) return {};
    const auto& l=dock_.layout;
    for (const auto& b:l.buttons) {
        if ((b.action!=Action::RestoreWindow && b.action!=Action::Switch) ||
            size_t(b.index)>=model_.windows.size() || model_.windows[b.index].handle!=source ||
            !model_.MinimizedInDock(model_.windows[b.index])) continue;
        // 常驻应用和首个文件夹仍用固定图标，收起和还原都以同一位置为端点。
        const auto tile=dockThumbnails_.Find(source);
        if (tile.frame.w>0) {
            auto r=tile.frame.pixels(96);
            const auto bounds=l.bounds.pixels(dock_.Scale(dpi_));
            OffsetRect(&r,work_.left+bounds.left,work_.top+bounds.top);
            return r;
        }
        const auto& icon=b.icon;
        const int dpi=dock_.Scale(dpi_);
        auto absolute=[dpi](int at,int fine){return MulDiv(at*64+fine,dpi,96*64);};
        const int x=l.bounds.x+icon.x,y=l.bounds.y+icon.y;
        return {work_.left+absolute(x,b.fine.x),work_.top+absolute(y,b.fine.y),
                work_.left+absolute(x+icon.w,b.fine.x+b.fine.size),
                work_.top+absolute(y+icon.h,b.fine.y+b.fine.size)};
    }
    return {};
}

void App::AnimateMinimize(int index,RECT frame) {
    if (size_t(index)>=model_.windows.size()) return;
    const auto& app=model_.windows[index];
    StopTransition(app.monitor);
    if (!animations_ || !model_.genieEffect || !model_.showDock || app.stageParked || !app.isMinimized || switchingSpace_) return;
    const auto dest=MinimizedIcon(app.handle);
    if (!IsRectEmpty(&dest) && genie_.Start(app.handle,app.processId,frame,dest,animations_)) {
        if (frameScreen_) {frameScreen_=nullptr;clock_.Refresh();}
        clock_.Request();
    }
}

void App::PresentDock(Surface& s) {
    const auto& area=work_;
    const int dpi=s.Scale(dpi_);
    const auto r=s.layout.bounds.pixels(dpi);
    if (r.right<=r.left || r.bottom<=r.top) return;
    const POINT position{r.left+area.left,r.top+area.top};
    ++presents_;
    const int edge=dockBounds_.bottom;
    const int footer=std::clamp<int>(edge-area.top-r.bottom,0,MulDiv(6,dpi,96));
    const auto& layout=drag_.dock?drag_.dock->Preview():s.layout;
    dockThumbnails_.Sync(s.hwnd,position,dpi,model_,layout,s.pointer,palette_.art);
    if (!s.glass.Present(s.hwnd,position,dpi,model_,layout,s.pointer,palette_,footer,&dockThumbnails_)) {
        dockThumbnails_.Clear();
        ++presentFailures_;
        if (!IsWindowVisible(s.hwnd)) FailDock();
    } else {
        dockThumbnails_.Show();
        if (genie_.Active() && !genie_.SetLanding(MinimizedIcon(genie_.Source()))) genie_.Stop();
    }
}

void App::PlaceDock(Surface& s,Layout layout,bool force) {
    const bool visible=IsWindowVisible(s.hwnd);
    if (drag_.source==&s) return;
    alerts_.Reconcile(model_);
    UpdateAlerts(layout,Clock::now());
    if (alertFrame_.moving) clock_.Request();
    s.motion.SetBase(layout,model_.DockWidth(),model_.dockZoom);
    const bool changed=layout!=s.layout;
    if (changed) {
        dockBackgroundPressed_=false;
        s.pointer.pressed=-1;
        SetHot(s,-1);
    }
    if (!changed && !force && !dockDirty_ && visible) return;
    s.layout=std::move(layout);
    PresentDock(s);
    if (!model_.showDock) return;
    const bool needTop=!visible || !(GetWindowLongPtrW(s.hwnd,GWL_EXSTYLE)&WS_EX_TOPMOST);
    if (needTop && (!SetWindowPos(s.hwnd,HWND_TOPMOST,0,0,0,0,
            SWP_NOMOVE|SWP_NOSIZE|SWP_NOACTIVATE|SWP_SHOWWINDOW) || !IsWindowVisible(s.hwnd))) {
        FailDock();
        return;
    }
    if (!visible) dockThumbnails_.Show();
    if (changed || force || !visible) DockEdges(true);
    if (changed && s.tracking) {
        POINT p{};
        if (GetCursorPos(&p) && ScreenToClient(s.hwnd,&p)) SetHot(s,IndexAt(s,p));
    }
}
void App::DockEdges(bool show) {
    // 只覆盖实际预留的底栏空白。图标放大的透明外框不会挪动热区，图标本身仍最先命中。
    const auto& layout=dock_.layout;
    const int start=work_.left+MulDiv(layout.bounds.x+layout.viewport.x,dpi_,96);
    const int end=work_.left+MulDiv(layout.bounds.x+layout.viewport.right(),dpi_,96);
    const auto bar=dockBounds_;
    auto place=[&](Surface& s,int left,int right) {
        if (!show || !model_.showDock || right<=left || IsRectEmpty(&bar)) {
            if (s.hwnd && IsWindowVisible(s.hwnd)) {
                SetHot(s,-1);
                s.tracking=false;
                s.pointer={};
                ShowWindow(s.hwnd,SW_HIDE);
            }
            return;
        }
        if (!s.hwnd && !Create(s,L"Lume.DockEdge",L"")) return;
        const RECT next{left,bar.top,right,bar.bottom};
        RECT old{};
        if (GetWindowRect(s.hwnd,&old) && EqualRect(&old,&next) && IsWindowVisible(s.hwnd)) return;
        s.pointer.pressed=-1;
        s.layout.buttons={Button{{0,0,right-left,int(bar.bottom-bar.top)},Action::ShowDesktop}};
        // 两侧空白热区保持在非置顶底层，避免透明窗口覆盖右下角/左下角的置顶悬浮工具栏（如录屏条、画中画）或普通窗口。
        SetWindowPos(s.hwnd,HWND_BOTTOM,left,bar.top,right-left,bar.bottom-bar.top,
                     SWP_NOACTIVATE|SWP_SHOWWINDOW|SWP_NOOWNERZORDER);
    };
    place(leftEdge_,bar.left,std::min<int>(bar.right,start));
    const int right=model_.StatusAtDock()?std::min<LONG>(bar.right,work_.left+MulDiv(model_.DockWidth(),dpi_,96)):bar.right;
    place(rightEdge_,std::max<int>(bar.left,end),right);
}

void App::HideDock(Surface& s) {
    if (alertFrame_.wake!=Clock::time_point{}) KillTimer(board_.hwnd,DockAlertWake);
    alertFrame_={};
    if (model_.StatusAtDock() && IsWindowVisible(bar_.hwnd)) {
        SetHot(bar_,-1);
        bar_.pointer={};
        ShowWindow(bar_.hwnd,SW_HIDE);
    }
    genie_.Stop();
    dockThumbnails_.Clear();
    dockBackgroundPressed_=false;
    dockPreview_.Hide();
    DockEdges(false);
    if (s.pointer.hot>=0) SetHot(s,-1);
    s.motion.Clear();
    s.tracking=false;
    s.pointer={};
    if (IsWindowVisible(s.hwnd)) ShowWindow(s.hwnd,SW_HIDE);
}

void App::AimDock(Surface& s,const POINT* client) {
    if (!model_.dockMagnify) return;
    const int dpi=s.Scale(dpi_);
    const auto now=Clock::now();
    if (client) {
        POINT pos=*client;
        if (!ClientToScreen(s.hwnd,&pos)) return;
        const auto& area=work_;
        s.motion.Aim(double(pos.x-area.left)*96./dpi,animations_,now);
    } else s.motion.Leave(animations_,now);
    if (!s.motion.Active()) return;
    if (!animations_) {AdvanceDock(s,now);return;}
    if (frameScreen_!=s.band.screen) {
        frameScreen_=s.band.screen;
        clock_.Refresh(frameScreen_);
    }
    clock_.Request();
}

bool App::UpdateAlerts(Layout& layout,Clock::time_point now) {
    const auto previous=alertFrame_.wake;
    alertFrame_=alerts_.Apply(model_,layout,now,animations_);
    if (previous!=alertFrame_.wake) {
        if (previous!=Clock::time_point{}) KillTimer(board_.hwnd,DockAlertWake);
        if (alertFrame_.wake>now) {
            const auto delay=std::chrono::ceil<std::chrono::milliseconds>(alertFrame_.wake-now);
            SetTimer(board_.hwnd,DockAlertWake,UINT(delay.count()),nullptr);
        }
    }
    return alertFrame_.changed;
}

void App::AlertChanged() {
    if (closing_ || drag_.dock || !IsWindowVisible(dock_.hwnd)) return;
    AdvanceDock(dock_,Clock::now(),true);
    if (alertFrame_.moving) clock_.Request();
}

void App::AdvanceDock(Surface& s,Clock::time_point now,bool alertChanged) {
    if (drag_.dock) {
        if (drag_.dock->Tick(now)) PresentDock(s);
        return;
    }
    const bool sample=alertChanged || alertFrame_.moving;
    if (!sample && !s.motion.Active()) return;
    if (!IsWindowVisible(s.hwnd)) {s.motion.Clear();alertFrame_.moving=false;return;}
    const bool changed=sample && UpdateAlerts(s.layout,now);
    if (!s.motion.Tick(s.layout,now,changed) && !changed) return;
    PresentDock(s);
    if (s.tracking && s.pointer.pressed<0) {
        POINT p{};
        if (GetCursorPos(&p) && ScreenToClient(s.hwnd,&p)) SetHot(s,IndexAt(s,p));
    }
}

// 面板只动画外层透明度和位置。文字与日期在静止位图上一次绘制。
void App::AdvancePanel(Surface& panel,Clock::time_point now) {
    auto& motion=panel.appear;
    if (!motion.duration) return;
    if (!panel.hwnd || !IsWindowVisible(panel.hwnd)) {motion.duration=0;return;}
    const auto value=animations_?motion.Value(now):1.;
    const auto pose=PanelPose::Sample(value,dpi_);
    SetLayeredWindowAttributes(panel.hwnd,0,pose.alpha,LWA_ALPHA);
    SetWindowPos(panel.hwnd,nullptr,panel.resting.x,panel.resting.y+(model_.StatusAtDock()?pose.lift:-pose.lift),0,0,
                 SWP_NOZORDER|SWP_NOOWNERZORDER|SWP_NOSIZE|SWP_NOACTIVATE);
    if (!pose.lift && pose.alpha==PanelPose::finalAlpha) motion.duration=0;
}

bool App::Animating() const {
    if (alertFrame_.moving && !drag_.dock && IsWindowVisible(dock_.hwnd)) return true;
    if (genie_.Active() || mission_.Moving()) return true;
    if (drag_.dock && drag_.dock->Moving()) return true;
    if (control_.appear.duration || calendar_.appear.duration) return true;
    if (rail_.strip.transition.Active() || dock_.motion.Active() || rail_.strip.slide.duration || rail_.strip.Moving()) return true;
    for (auto& [screen,s]:sideRails_) if (s->strip.transition.Active() || s->strip.slide.duration || s->strip.Moving()) return true;
    return false;
}
void App::Frame() {
    const auto now=Clock::now();
    ++frameCount_;
    if (mission_.Moving()) mission_.Tick(now);
    AdvancePanel(control_,now);
    AdvancePanel(calendar_,now);
    if (drag_.source && drag_.moved && drag_.button.action==Action::Move &&
        model_.zoneStyle==ZoneStyle::Frosted && palette_.transparent)
        InvalidateRect(drag_.source->hwnd,nullptr,FALSE);
    bool reveal=false;
    EachRail([&](Surface& s) {
        auto& effect=s.strip.transition;
        const bool active=effect.Active(),moving=s.strip.Moving();
        if (active || moving) {
            if (active) effect.Tick(now);
            s.strip.Advance(s.hwnd,now);
            if (active && !effect.Active() && &s==&rail_ && desktopFront_ && !zonesFront_ && !active_) reveal=true;
            if (moving && !s.strip.Moving()) s.strip.Repaint(s.pointer,palette_);
        }
        if (!s.strip.slide.duration) return;
        if (s.strip.slide.Progress(now)<1.) MoveRail(s,now);
        else {
            s.strip.slide.duration=0;
            if (s.strip.open) MoveRail(s,now);
            else RenderRail(s,true);
        }
    });
    AdvanceDock(dock_,now);
    if (genie_.Active()) genie_.Tick(now);
    if (reveal) Render(false);
    if (Animating()) clock_.Request();
    const auto ms=std::chrono::duration<double,std::milli>(Clock::now()-now).count();
    frameTimeMs_+=ms;
    frameWorstMs_=std::max(frameWorstMs_,ms);
}
} // namespace lume
