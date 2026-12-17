#include "DockPreview.h"
#include <algorithm>
#include <windowsx.h>

namespace lume {
namespace {
constexpr int previous=-2,next=-3,toggleTabs=-4;
bool validSource(WindowIdentity id) {
    DWORD affinity{};
    return id.Live() && IsWindowVisible(id.handle) &&
           (!GetWindowDisplayAffinity(id.handle,&affinity) || affinity==WDA_NONE);
}
RECT fitPicture(RECT area,int width,int height) {
    if (width<1 || height<1) return area;
    const int w=area.right-area.left,h=area.bottom-area.top;
    const auto scale=std::min(double(w)/width,double(h)/height);
    const int x=std::max(1,int(width*scale+.5)),y=std::max(1,int(height*scale+.5));
    area.left+=(w-x)/2;
    area.top+=(h-y)/2;
    area.right=area.left+x;
    area.bottom=area.top+y;
    return area;
}
}

bool DockPreview::Show(HWND owner,const Model& model,int index,POINT anchor,RECT work,int dpi,bool dark,FontCache& fonts) {
    Hide();
    if (!owner || dpi<=0 || size_t(index)>=model.windows.size()) return false;
    source_=model.windows[index].Identity();
    if (!validSource(source_) || !Collect(model,index)) return false;
    WNDCLASSW wc{};
    wc.hInstance=GetModuleHandleW(nullptr);
    wc.lpfnWndProc=Procedure;
    wc.lpszClassName=L"Lume.Dock.Preview";
    wc.style=CS_DROPSHADOW;
    wc.hCursor=LoadCursorW(nullptr,IDC_ARROW);
    if (!RegisterClassW(&wc) && GetLastError()!=ERROR_CLASS_ALREADY_EXISTS) return false;
    owner_=owner;
    host_=CreateWindowExW(WS_EX_TOPMOST|WS_EX_NOACTIVATE|WS_EX_TOOLWINDOW,
        wc.lpszClassName,L"",WS_POPUP,0,0,1,1,owner,nullptr,wc.hInstance,this);
    if (!host_) return false;
    if (++token_==0) ++token_;
    dpi_=dpi;
    anchor_=anchor;
    work_=work;
    dark_=dark;
    font_=fonts.Get(Px(13),false,false,false);
    if (!Arrange(true) || !Valid()) {Hide();return false;}
    ShowWindow(host_,SW_SHOWNOACTIVATE);
    UpdateWindow(host_);
    if (IsWindowVisible(host_)) return true;
    Hide();
    return false;
}

// 沿用程序坞从左到右的顺序，包含翻页箭头后的窗口。其他桌面和不允许捕获的窗口不取图。
bool DockPreview::Collect(const Model& model,int index) {
    const auto& app=model.windows[index];
    std::vector<WindowItem> items;
    auto add=[&](int i) {
        if (size_t(i)>=model.windows.size()) return;
        const auto& item=model.windows[i];
        if (!SameApp(app,item) || !validSource(item.Identity())) return;
        auto& entry=items.emplace_back(item);
        wchar_t title[512]{};
        if (GetWindowTextW(item.handle,title,512)>0) entry.title=title;
        if (entry.title.empty()) entry.title=entry.appName.empty()?L"未命名窗口":entry.appName;
    };
    add(model.explorer);
    for (int slot=0;slot<model.DockCount();++slot) add(model.DockWindow(slot));
    for (int i:model.minimized) add(i);
    const auto it=std::ranges::find(items,source_,&WindowItem::Identity);
    if (it==items.end()) return false;
    sourceIndex_=int(it-items.begin());
    windows_=std::move(items);
    return true;
}

bool DockPreview::Valid() const {
    return validSource(source_) && std::ranges::all_of(visible_,[&](const auto& cell) {
        const auto id=windows_[cell.index].Identity();
        return id==source_ || validSource(id);
    });
}

void DockPreview::Refresh(const Model& model) {
    if (!host_ || pending_>=0) return;
    const auto it=std::ranges::find(model.windows,source_,&WindowItem::Identity);
    auto before=std::move(windows_);
    if (it==model.windows.end() || !Collect(model,int(it-model.windows.begin()))) {Hide();return;}
    // 仅标题或图标变化时复用现有缩略图，保留当前页。不让按下时的目标漂移到相邻窗口。
    const bool same=std::ranges::equal(windows_,before,{},&WindowItem::Identity,&WindowItem::Identity);
    if (!same) {
        if (!Arrange(true)) Hide();
    } else if (windows_!=before) InvalidateRect(host_,nullptr,FALSE);
}

void DockPreview::SetTabs(UINT_PTR token,tabs::List list) {
    if (!host_ || !token || token!=token_ || list.window!=source_ || list.items.size()<2 ||
        pending_>=0 || pressed_!=-1 || inTabs_ || !validSource(source_) ||
        std::ranges::count(list.items,true,&tabs::Tab::selected)!=1) return;
    // 异步查询完成后只增加标题行入口，不重排窗口，不改变任何已显示的画面。
    tabs_=std::move(list.items);
    TabButton();
    InvalidateRect(host_,nullptr,FALSE);
}

int DockPreview::Selected() const {
    if (!inTabs_) return sourceIndex_;
    return int(std::ranges::find(tabs_,true,&tabs::Tab::selected)-tabs_.begin());
}

void DockPreview::TabButton() {
    toggle_={};
    if (tabs_.size()<2) return;
    for (const auto& cell:visible_) if (cell.index==sourceIndex_) {
        toggle_=cell.label;
        toggle_.left=std::max<LONG>(toggle_.left,toggle_.right-Px(68));
        return;
    }
}

bool DockPreview::Arrange(bool locate) {
    // 每页最多注册六个系统画面，失败的兄弟窗口不会留下空白卡片。
    while (Total()>0) {
        visible_.clear();
        rows_.clear();
        hot_=pressed_=-1;
        back_=forward_=toggle_={};
        const int margin=Px(7),gap=Px(5),header=Px(32);
        const int room=work_.right-work_.left-4*margin;
        const int space=anchor_.y-work_.top-4*margin;
        if (room<Px(120) || space<header+Px(48)) return false;
        const int count=Total();
        const int wide=std::min(room,Px(count>1?246:282));
        const int step=Px(34);
        if (inTabs_) {
            perPage_=std::min({count,6,(space-header)/step});
            if (perPage_<count) perPage_=std::min(perPage_,(space-header-Px(33))/step);
            if (perPage_<1) return false;
        } else perPage_=std::clamp((room+gap)/(wide+gap),1,std::min(count,6));
        const bool pages=perPage_<count;
        const int footer=pages?Px(33):0;
        const int high=std::min<int>(Px(count>1?140:160),space-header-footer);
        if (high<Px(36)) return false;
        if (locate) page_=Selected()/perPage_;
        page_=std::clamp(page_,0,(count-1)/perPage_);
        const int start=page_*perPage_,shown=std::min(count-start,perPage_);
        int w{},h{};
        auto card=[&](int i,int left,int width,int height) {
            const int right=left+width;
            const RECT picture{left+margin,margin+header,right-margin,margin+header+height};
            visible_.push_back({{left,margin,right,picture.bottom+margin},picture,
                                {left+margin,margin,right-margin,margin+header},i});
        };
        if (!inTabs_) {
            w=perPage_*(wide+gap)-gap+margin*2;
            h=high+header+margin*3+footer;
            const int indent=(perPage_-shown)*(wide+gap)/2;
            for (int i=0;i<shown;++i) card(start+i,indent+margin+i*(wide+gap),wide,high);
            TabButton();
        } else {
            // 已访问页面可以在左侧看缩图。未访问页面始终是紧凑的可点选行，绝不猜测它的画面。
            const bool picture=room>=Px(416);
            const int width=std::min(room,Px(picture?556:320));
            const int preview=picture?std::min(wide,(width-gap)/2):0;
            const int x=margin+(picture?preview+gap:0);
            const int body=std::max({preview?high:0,perPage_*step,tabHeight_-header-3*margin-footer});
            w=width+2*margin;
            h=body+header+3*margin+footer;
            if (picture) card(sourceIndex_,margin,preview,body);
            toggle_={x,margin,x+Px(64),margin+header};
            for (int i=0;i<shown;++i) {
                const int y=margin+header+i*step;
                rows_.push_back({{x,y,w-margin,y+step},start+i});
            }
        }
        if (pages) {
            back_={margin,h-footer-margin,w/3,h-margin};
            forward_={w-w/3,h-footer-margin,w-margin,h-margin};
        }
        // 从一排最边缘的窗口展开时，面板仍留在指针下，避免刚展开就被离开计时器收回。
        const int left=inTabs_?tabCenter_-(toggle_.left+toggle_.right)/2:anchor_.x-w/2;
        const int x=std::clamp<int>(left,work_.left+margin,work_.right-w-margin);
        const int y=anchor_.y-margin-h;
        bounds_={x,y,x+w,y+h};
        if (!host_) return true;
        const int failed=Present();
        if (failed==-1) return true;
        if (failed<0 || failed==sourceIndex_) return false;
        windows_.erase(windows_.begin()+failed);
        if (sourceIndex_>failed) --sourceIndex_;
    }
    return false;
}

// 返回未能显示的来源序号。缩略图句柄由卡片持有，离开当前页就随卡片释放。
int DockPreview::Present() {
    const int w=bounds_.right-bounds_.left,h=bounds_.bottom-bounds_.top;
    const int radius=Px(24);
    auto region=CreateRoundRectRgn(0,0,w+1,h+1,radius,radius);
    if (region && !SetWindowRgn(host_,region,FALSE)) DeleteObject(region);
    if (!SetWindowPos(host_,HWND_TOPMOST,bounds_.left,bounds_.top,w,h,SWP_NOACTIVATE|SWP_NOOWNERZORDER)) return -2;
    for (auto& cell:visible_) {
        const auto id=windows_[cell.index].Identity();
        HTHUMBNAIL thumb{};
        if (!validSource(id) || FAILED(DwmRegisterThumbnail(host_,id.handle,&thumb)) || !thumb) return cell.index;
        cell.thumb.reset(thumb);
        SIZE size{};
        if (FAILED(DwmQueryThumbnailSourceSize(thumb,&size)) || size.cx<2 || size.cy<2) return cell.index;
        DWM_THUMBNAIL_PROPERTIES p{};
        p.dwFlags=DWM_TNP_VISIBLE|DWM_TNP_RECTDESTINATION;
        p.rcDestination=fitPicture(cell.picture,size.cx,size.cy);
        p.fVisible=TRUE;
        if (FAILED(DwmUpdateThumbnailProperties(thumb,&p))) return cell.index;
    }
    InvalidateRect(host_,nullptr,FALSE);
    return -1;
}

void DockPreview::Paint(HWND window) {
    PAINTSTRUCT ps{};
    const auto target=BeginPaint(window,&ps);
    RECT all{};
    GetClientRect(window,&all);
    const auto back=CreateCompatibleDC(target);
    const auto buffer=back?CreateCompatibleBitmap(target,all.right,all.bottom):nullptr;
    const auto oldBitmap=buffer?SelectObject(back,buffer):nullptr;
    const auto dc=oldBitmap?back:target;
    Draw(dc,all);
    if (oldBitmap) {
        BitBlt(target,0,0,all.right,all.bottom,dc,0,0,SRCCOPY);
        SelectObject(back,oldBitmap);
    }
    if (buffer) DeleteObject(buffer);
    if (back) DeleteDC(back);
    EndPaint(window,&ps);
}

void DockPreview::Draw(HDC dc,RECT all) const {
    const COLORREF base=dark_?RGB(35,36,40):RGB(247,248,251);
    const COLORREF ink=dark_?RGB(246,247,249):RGB(28,32,39);
    const COLORREF focus=dark_?RGB(62,79,104):RGB(215,232,254);
    const COLORREF accent=dark_?RGB(151,203,255):RGB(16,98,198);
    const COLORREF quiet=dark_?RGB(54,56,62):RGB(231,234,240);
    const auto brush=SelectObject(dc,GetStockObject(DC_BRUSH));
    const auto pen=SelectObject(dc,GetStockObject(NULL_PEN));
    const auto font=SelectObject(dc,font_);
    SetBkMode(dc,TRANSPARENT);
    auto fill=[&](RECT r,COLORREF c,int d) {
        SetDCBrushColor(dc,c);
        RoundRect(dc,r.left,r.top,r.right,r.bottom,Px(d),Px(d));
    };
    auto text=[&](const std::wstring& s,RECT r,COLORREF c,UINT flags=DT_CENTER|DT_VCENTER|DT_SINGLELINE) {
        SetTextColor(dc,c);
        DrawTextW(dc,s.c_str(),-1,&r,flags|DT_END_ELLIPSIS|DT_NOPREFIX);
    };
    SetDCBrushColor(dc,base);
    FillRect(dc,&all,static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
    for (const auto& slot:visible_) {
        const auto& item=windows_[slot.index];
        const int cached=Cached();
        if (!inTabs_ && (hot_==slot.index || (windows_.size()>1 && slot.index==sourceIndex_)))
            fill(slot.area,hot_==slot.index?focus:quiet,16);
        auto label=slot.label;
        const int size=Px(16);
        if (item.icon && DrawIconEx(dc,label.left,(label.top+label.bottom-size)/2,item.icon,size,size,
                                   0,nullptr,DI_NORMAL)) label.left+=size+Px(6);
        if (!inTabs_ && slot.index==sourceIndex_ && !IsRectEmpty(&toggle_)) {
            label.right=toggle_.left-Px(3);
            auto pill=toggle_;
            InflateRect(&pill,0,-Px(4));
            fill(pill,hot_==toggleTabs?focus:base,12);
            text(L"标签 "+std::to_wstring(tabs_.size())+L" ›",pill,accent);
        }
        text(cached>=0?tabs_[cached].title:item.title,label,ink,DT_VCENTER|DT_SINGLELINE|DT_LEFT);
        if (cached>=0) {
            const auto& img=*tabs_[cached].image;
            const auto dest=fitPicture(slot.picture,img.width,img.height);
            BITMAPINFO info{};
            info.bmiHeader={sizeof(BITMAPINFOHEADER),img.width,-img.height,1,32,BI_RGB};
            SetStretchBltMode(dc,HALFTONE);
            SetBrushOrgEx(dc,0,0,nullptr);
            StretchDIBits(dc,dest.left,dest.top,dest.right-dest.left,dest.bottom-dest.top,
                0,0,img.width,img.height,img.pixels.data(),&info,DIB_RGB_COLORS,SRCCOPY);
        }
    }
    if (inTabs_) {
        if (hot_==toggleTabs) fill(toggle_,focus,12);
        text(L"‹ 返回",toggle_,accent);
        text(std::to_wstring(tabs_.size())+L" 个标签页",
            {toggle_.right,toggle_.top,all.right-Px(12),toggle_.bottom},ink,DT_VCENTER|DT_SINGLELINE|DT_RIGHT);
        for (const auto& row:rows_) {
            const auto& tab=tabs_[row.index];
            auto r=row.area;
            if (hot_==row.index || tab.selected) fill(r,hot_==row.index?focus:quiet,12);
            if (tab.selected) {
                const auto y=(r.top+r.bottom)/2;
                fill({r.left+Px(6),y-Px(3),r.left+Px(13),y+Px(4)},accent,7);
            }
            r.left+=Px(19);
            r.right-=Px(8);
            text(tab.title,r,ink,DT_VCENTER|DT_SINGLELINE|DT_LEFT);
        }
    }
    if (Total()>perPage_) {
        const int pages=(Total()+perPage_-1)/perPage_;
        if (hot_==previous || hot_==next) fill(hot_==previous?back_:forward_,focus,14);
        text(L"‹  上一页",back_,page_?ink:RGB(133,138,145));
        text(L"下一页  ›",forward_,page_+1<pages?ink:RGB(133,138,145));
        text(std::to_wstring(page_+1)+L" / "+std::to_wstring(pages),
             {back_.right,back_.top,forward_.left,back_.bottom},ink);
    }
    SelectObject(dc,font);
    SelectObject(dc,pen);
    SelectObject(dc,brush);
}

int DockPreview::Cached() const {
    return inTabs_ && size_t(hot_)<tabs_.size() && !tabs_[hot_].selected &&
        tabs_[hot_].image?hot_:-1;
}

void DockPreview::Hover(int index) {
    if (hot_==index) return;
    const bool cached=Cached()>=0;
    hot_=index;
    if (!visible_.empty() && cached!=(Cached()>=0)) {
        DWM_THUMBNAIL_PROPERTIES p{};
        p.dwFlags=DWM_TNP_VISIBLE;
        p.fVisible=cached;
        if (FAILED(DwmUpdateThumbnailProperties(visible_.front().thumb.get(),&p))) {Hide();return;}
    }
    InvalidateRect(host_,nullptr,FALSE);
}

int DockPreview::Hit(POINT p) const {
    if (page_>0 && PtInRect(&back_,p)) return previous;
    if ((page_+1)*perPage_<Total() && PtInRect(&forward_,p)) return next;
    if (PtInRect(&toggle_,p)) return toggleTabs;
    if (inTabs_) {
        for (const auto& row:rows_) if (PtInRect(&row.area,p)) return row.index;
        return -1;
    }
    for (const auto& slot:visible_) if (PtInRect(&slot.area,p)) return slot.index;
    return -1;
}
bool DockPreview::Scroll(int delta) {
    if (!host_ || pending_>=0 || Total()<=perPage_) return false;
    wheel_+=delta;
    const int step=wheel_/WHEEL_DELTA;
    wheel_%=WHEEL_DELTA;
    if (step) {
        const int target=std::clamp(page_+step,0,(Total()-1)/perPage_);
        if (target!=page_) {
            page_=target;
            if (!Arrange(false)) Hide();
        }
    }
    return true;
}
bool DockPreview::Contains(POINT screen) const {
    RECT r{};
    return host_ && IsWindowVisible(host_) && GetWindowRect(host_,&r) && PtInRect(&r,screen);
}
bool DockPreview::Pick(UINT_PTR token,WindowIdentity& window,tabs::Key& key) {
    if (!host_ || !token || token!=token_ || pending_<0 || pending_>=Total()) return false;
    window=inTabs_?source_:windows_[pending_].Identity();
    key=inTabs_?tabs_[pending_].key:tabs::Key{};
    Hide();
    return validSource(window);
}
void DockPreview::Hide() {
    visible_.clear();
    if (host_ && IsWindow(host_)) DestroyWindow(host_);
    host_=owner_=nullptr;
    source_={};
    windows_.clear();
    tabs_.clear();
    rows_.clear();
    inTabs_=false;
    pressed_=hot_=pending_=-1;
    wheel_=page_=0;
}

LRESULT CALLBACK DockPreview::Procedure(HWND h,UINT msg,WPARAM w,LPARAM l) {
    if (msg==WM_NCCREATE) {
        const auto create=reinterpret_cast<CREATESTRUCTW*>(l);
        SetWindowLongPtrW(h,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(create->lpCreateParams));
    }
    const auto self=reinterpret_cast<DockPreview*>(GetWindowLongPtrW(h,GWLP_USERDATA));
    if (!self) return DefWindowProcW(h,msg,w,l);
    const POINT point{GET_X_LPARAM(l),GET_Y_LPARAM(l)};
    switch (msg) {
    case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: self->Paint(h);return 0;
    case WM_MOUSEMOVE: {
        const auto hot=self->Hit(point);
        if (self->hot_!=hot) {
            self->Hover(hot);
            if (!self->host_) return 0;
            TRACKMOUSEEVENT track{sizeof(track),TME_LEAVE,h,0};
            TrackMouseEvent(&track);
        }
        SetCursor(LoadCursorW(nullptr,hot==-1?IDC_ARROW:IDC_HAND));
        return 0;
    }
    case WM_MOUSELEAVE:
        self->pressed_=-1;
        self->Hover(-1);
        return 0;
    case WM_MOUSEWHEEL: case WM_MOUSEHWHEEL:
        self->Scroll((msg==WM_MOUSEWHEEL?-1:1)*GET_WHEEL_DELTA_WPARAM(w));
        return 0;
    case WM_LBUTTONDOWN: self->pressed_=self->Hit(point);return 0;
    case WM_LBUTTONUP: {
        const int target=self->Hit(point);
        const int pressed=self->pressed_;
        self->pressed_=-1;
        if (target==-1 || target!=pressed || self->pending_>=0) return 0;
        if (target==toggleTabs) {
            if (!self->inTabs_) {
                self->tabCenter_=self->bounds_.left+(self->toggle_.left+self->toggle_.right)/2;
                self->tabHeight_=self->bounds_.bottom-self->bounds_.top;
            }
            self->inTabs_=!self->inTabs_;
            self->wheel_=0;
            if (!self->Arrange(true)) self->Hide();
        } else if (target==previous || target==next) self->Scroll(target==previous?-WHEEL_DELTA:WHEEL_DELTA);
        else if (PostMessageW(self->owner_,previewPicked,self->token_,0)) self->pending_=target;
        return 0;
    }
    case WM_CANCELMODE: case WM_CAPTURECHANGED: self->pressed_=-1;break;
    case WM_NCDESTROY: SetWindowLongPtrW(h,GWLP_USERDATA,0);break;
    }
    return DefWindowProcW(h,msg,w,l);
}
} // namespace lume
