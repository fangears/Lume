#include "App.h"
#include <algorithm>
#include <cstdlib>

namespace lume {
namespace {
constexpr UINT filesReady=WM_APP+5;
}
App::CardTarget App::PickCard(const Surface& s,POINT client) const {
    if (switchingSpace_ || s.view!=View::Rail || s.layout.collapsed) return {};
    const auto index=s.strip.Target(client,model_);
    if (index<0) return {};
    const auto& item=model_.windows[index];
    DWORD pid{};
    const auto thread=GetWindowThreadProcessId(item.handle,&pid);
    if (!thread || pid!=item.processId || (item.threadId && item.threadId!=thread) || item.monitor!=s.band.screen)
        return {};
    return {item.handle,pid,thread,item.monitor,space_.id,item.snapGroup};
}

int App::CardIndex(const CardTarget& target) const {
    if (!target.window || switchingSpace_ || target.desktop!=space_.id) return -1;
    DWORD pid{};
    if (GetWindowThreadProcessId(target.window,&pid)!=target.thread || pid!=target.pid ||
        !IsWindowVisible(target.window) || MonitorFromWindow(target.window,MONITOR_DEFAULTTONEAREST)!=target.screen)
        return -1;
    const auto& items=model_.windows;
    const auto it=std::ranges::find(items,target.window,&WindowItem::handle);
    if (it==items.end() || it->processId!=pid || (it->threadId && it->threadId!=target.thread) ||
        it->monitor!=target.screen ||
        it->snapGroup!=target.group || model_.MinimizedInDock(*it)) return -1;
    return static_cast<int>(it-items.begin());
}

void App::Press(Surface& s,POINT p) {
    if (drag_.source) EndDrag(true);
    int index=s.pointer.pressed=IndexAt(s,p);
    if (s.view==View::Zone && !model_.selectedFile.empty()) {
        model_.selectedFile.clear();
        for (auto& [id,z]:zones_) InvalidateRect(z->hwnd,nullptr,FALSE);
    }
    if (index<0 || size_t(index)>=s.layout.buttons.size()) {s.pointer.pressed=-1;return;}
    const auto& b=s.layout.buttons[index];
    if (s.view==View::MenuBar) RedrawButton(s,index);
    else InvalidateRect(s.hwnd,nullptr,FALSE);
    const bool dock=s.view==View::Dock && b.dockSlot>=0;
    if (!dock && b.action!=Action::File && b.action!=Action::Move && b.action!=Action::Resize &&
        !(b.action==Action::Switch && s.view==View::Rail)) return;
    drag_.source=&s;
    drag_.button=b;
    if (s.view==View::Rail) {
        drag_.card=PickCard(s,p);
        if (!drag_.card.window) {EndDrag(true);return;}
    }
    if ((dock || s.view==View::Rail) && ClientToScreen(s.hwnd,&p)) drag_.point=p;
    else GetCursorPos(&drag_.point);
    if (b.action==Action::File) {
        drag_.path=model_.files[b.index].path;
        model_.selectedFile=drag_.path;
    }
    SetCapture(s.hwnd);
}

void App::DragDock(POINT cursor) {
    auto& s=dock_;
    const int dpi=s.Scale(dpi_);
    const auto now=Clock::now();
    const bool beginning=!drag_.moved;
    if (beginning) {
        drag_.previous=GetForegroundWindow();
        if (!active_) SetForegroundWindow(s.hwnd);
        if (drag_.source!=&s) return;
        SetCapture(s.hwnd);
        if (drag_.source!=&s) return;
        const int slot=drag_.button.dockSlot;
        auto order=std::make_unique<DockReorder>();
        if (!order->Begin(model_,s.layout,slot,now)) {
            EndDrag(true);
            return;
        }
        s.motion.Clear();
        s.pointer.pressed=-1;
        SetHot(s,-1);
        drag_.moved=true;
        drag_.dock=std::move(order);
        drag_.ghost=std::make_unique<DockGhost>();
    }
    auto& order=*drag_.dock;
    const POINT point{MulDiv(cursor.x-work_.left,96,dpi),MulDiv(cursor.y-work_.top,96,dpi)};
    if (order.Aim(point,animations_,now) || beginning) {
        PresentDock(s);
        if (order.Moving()) clock_.Request();
    }
    const auto drop=order.Drop();
    const int badge=drop.position<0?0:int(drop.pin)-int(order.WasPinned());
    drag_.ghost->Move(order.Lift(cursor,work_.top,dpi),dpi,model_.DockIcon(order.Slot()),badge,palette_);
    SetCursor(LoadCursorW(nullptr,drop.position>=0?IDC_SIZEALL:IDC_NO));
}

void App::DragMotion(POINT p) {
    auto& s=*drag_.source;
    const int dpi=s.Scale(dpi_);
    const int dx=MulDiv(p.x-drag_.point.x,96,dpi),dy=MulDiv(p.y-drag_.point.y,96,dpi);
    if (!drag_.moved && std::abs(dx)<5 && std::abs(dy)<5) return;
    if (s.view==View::Dock) {DragDock(p);return;}
    const auto action=drag_.button.action;
    if (!drag_.moved && (action==Action::File || action==Action::Switch)) {
        // 跨窗口拖动需要前台线程拥有鼠标捕获。单击时不抢走应用焦点。
        if (action==Action::Switch && !active_) {
            drag_.previous=GetForegroundWindow();
            SetForegroundWindow(s.hwnd);
            if (drag_.source!=&s) return;
            SetCapture(s.hwnd);
            if (drag_.source!=&s) return;
        }
        const int index=action==Action::Switch?CardIndex(drag_.card):drag_.button.index;
        if (index<0) {EndDrag(true);return;}
        HICON icon=action==Action::File?model_.files[index].icon.get():model_.windows[index].icon;
        const int size=MulDiv(32,dpi,96);
        auto list=icon?ImageList_Create(size,size,ILC_COLOR32|ILC_MASK,1,0):nullptr;
        if (list) {
            if (ImageList_AddIcon(list,icon)>=0 && ImageList_BeginDrag(list,0,-10,-10)) {
                if (ImageList_DragEnter(nullptr,p.x,p.y)) drag_.icon=list;
                else ImageList_EndDrag();
            }
            if (!drag_.icon) ImageList_Destroy(list);
        }
    }
    drag_.moved=true;
    SetHot(s,-1);
    if (drag_.icon) ImageList_DragMove(p.x,p.y);
    if (action==Action::Switch) {
        const int inward=s.layout.rightRail?drag_.point.x-p.x:p.x-drag_.point.x;
        drag_.target=inward>=MulDiv(70,dpi,96)?1:0;
        SetCursor(LoadCursorW(nullptr,drag_.target?IDC_HAND:IDC_SIZEALL));
    } else if (action==Action::File) {
        int target=0;
        HWND under=WindowFromPoint(p);
        for (auto& [id,z]:zones_) {
            if (z->hwnd==under && z.get()!=&s && IsWindowVisible(under)) target=id;
            if (z->pointer.drop!=(target==id)) {
                z->pointer.drop=target==id;
                InvalidateRect(z->hwnd,nullptr,FALSE);
            }
        }
        drag_.target=target;
        SetCursor(LoadCursorW(nullptr,target?IDC_HAND:IDC_NO));
    } else {
        const int hit=action==Action::Resize?drag_.button.index:HTCAPTION;
        if (!drag_.snap) {
            auto snap=std::make_unique<ZoneSnap>(model_,s.layout,hit);
            for (const auto& [id,other]:zones_)
                if (other.get()!=&s && IsWindowVisible(other->hwnd)) snap->Include(other->layout);
            drag_.snap=std::move(snap);
        }
        const auto box=drag_.snap->Preview(dx,dy);
        SetCursor(LoadCursorW(nullptr,ZoneResizeCursor(hit)));
        if (s.layout.bounds==box) return;
        if (action==Action::Move) {
            const RECT r=box.pixels(dpi);
            const int width=r.right-r.left,height=r.bottom-r.top;
            // 非整数缩放时，两端各自取整可能让同宽高的预览相差一个像素。
            // 只有实际尺寸变化时才更新裁剪，保证松手前后四条边都在原处。
            bool resize=false;
            if (dpi%96) {
                const auto prev=s.layout.bounds.pixels(dpi);
                resize=width!=prev.right-prev.left || height!=prev.bottom-prev.top;
            }
            s.layout.bounds=box;
            if (resize) s.Clip(width,height,dpi);
            SetWindowPos(s.hwnd,active_?HWND_TOPMOST:HWND_TOP,work_.left+r.left,work_.top+r.top,
                         width,height,SWP_NOACTIVATE|(resize?0:SWP_NOSIZE));
            // 移动即时跟手，同一帧内的多次移动只更新一次壁纸取色。
            if (model_.zoneStyle==ZoneStyle::Frosted && palette_.transparent) clock_.Request();
            else if (resize) InvalidateRect(s.hwnd,nullptr,FALSE);
        } else Position(s,model_.ZoneView(model_.zones.at(s.layout.zone),box));
    }
}

void App::EndDrag(bool cancel) {
    if (!drag_.source) return;
    Drag drag=std::move(drag_);
    drag_={};
    if (drag.icon) {
        ImageList_DragLeave(nullptr);
        ImageList_EndDrag();
        ImageList_Destroy(drag.icon);
    }
    auto& s=*drag.source;
    s.pointer.pressed=-1;
    if (GetCapture()==s.hwnd) ReleaseCapture();
    for (auto& [id,z]:zones_) if (z->pointer.drop) {
        z->pointer.drop=false;
        InvalidateRect(z->hwnd,nullptr,FALSE);
    }
    InvalidateRect(s.hwnd,nullptr,FALSE);
    const auto action=drag.button.action;
    bool switched=false;
    if (drag.dock) {
        drag.ghost.reset();
        if (!closing_) {
            const auto drop=drag.dock->Drop();
            if (!cancel && drop.position>=0) MoveDockItem(drag.dock->Slot(),drop);
            if (IsWindowVisible(s.hwnd)) {
                PlaceDock(s,model_.Dock(),true);
                POINT p{};
                RECT area{};
                if (GetCursorPos(&p) && GetWindowRect(s.hwnd,&area) && PtInRect(&area,p) &&
                    ScreenToClient(s.hwnd,&p)) Move(s,p);
            }
            if (GetForegroundWindow()==s.hwnd && drag.previous &&
                std::ranges::any_of(model_.windows,[&](const auto& item) {
                    DWORD pid{};
                    return item.handle==drag.previous && GetWindowThreadProcessId(item.handle,&pid) &&
                           item.processId==pid && !IsIconic(item.handle) && IsWindowVisible(item.handle);
                })) SetForegroundWindow(drag.previous);
        }
    } else if (drag.snap) {
        if (drag.snap->Finish(model_,cancel)) Changed(false);
        RenderZones(&s);
    } else if (!cancel && drag.moved && drag.target) {
        if (action==Action::File && model_.Assign(drag.path,drag.target)) Changed();
        if (action==Action::Switch) {
            const auto index=CardIndex(drag.card);
            if (index>=0) switched=SwitchTo(s,index,drag.button.box,true);
        }
    }
    if (action==Action::Switch && !switched && !closing_ && GetForegroundWindow()==s.hwnd && drag.previous &&
        std::ranges::any_of(model_.windows,[&](const auto& item) {
            DWORD pid{};
            return item.handle==drag.previous && GetWindowThreadProcessId(item.handle,&pid) &&
                   item.processId==pid && !IsIconic(item.handle) && IsWindowVisible(item.handle);
        })) SetForegroundWindow(drag.previous);
    FlushDeferred();
    QueueRefresh();
}

void App::Release(Surface& s,POINT p) {
    int i=IndexAt(s,p);
    int pressed=s.pointer.pressed;
    s.pointer.pressed=-1;
    if (drag_.source==&s) {
        // 快速甩动时最后一个移动消息可能被合并，以实际释放位置为准。
        if (s.view==View::Dock) {
            POINT release=p;
            if (ClientToScreen(s.hwnd,&release)) DragMotion(release);
            if (drag_.source!=&s) return;
        } else if (drag_.moved || drag_.button.action==Action::Move || drag_.button.action==Action::Resize) {
            POINT release{};
            if (GetCursorPos(&release)) DragMotion(release);
            if (drag_.source!=&s) return;
        }
        const bool moved=drag_.moved;
        if (!moved && s.view==View::Dock && pressed>=0 && size_t(pressed)<s.layout.buttons.size() &&
            s.layout.buttons[pressed].dockSlot==drag_.button.dockSlot) i=pressed;
        // 补位过程中卡片可能滑过静止的指针。以按下时的具体窗口为准，分屏内也区分左右成员。
        if (!moved && s.view==View::Rail && drag_.button.action==Action::Switch) {
            const auto target=drag_.card;
            auto button=drag_.button;
            POINT release=p;
            const int tolerance=MulDiv(5,s.Scale(dpi_),96);
            const bool click=ClientToScreen(s.hwnd,&release) && std::abs(release.x-drag_.point.x)<tolerance &&
                             std::abs(release.y-drag_.point.y)<tolerance;
            EndDrag();
            if (!click || s.layout.collapsed) return;
            button.index=CardIndex(target);
            if (button.index>=0) Fire(s,button);
            return;
        }
        EndDrag();
        if (moved) return;
    }
    if (s.view==View::MenuBar) {
        RedrawButton(s,pressed);
        // 快速设置是一个点击区域，在相邻图标之间轻微移动松手仍可打开。
        if (pressed!=i) {
            const auto group=s.layout.QuickSettingsGroup(pressed);
            if (group.w && s.layout.QuickSettingsGroup(i)==group) i=pressed;
        }
    } else InvalidateRect(s.hwnd,nullptr,FALSE);
    if (s.view==View::Rail && s.layout.collapsed) {ToggleRail(s);return;}
    if (i<0 || pressed!=i || i>=static_cast<int>(s.layout.buttons.size())) return;
    auto button=s.layout.buttons[i];
    if (button.action==Action::File) return; // 单击选中，双击打开。
    if (button.action==Action::Move && s.layout.collapsed) button.action=Action::Fold;
    Fire(s,button);
}
} // namespace lume
