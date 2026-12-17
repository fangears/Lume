#pragma once
#include "src/DockGlass.h"
#include "SampleScene.h"

// 仅以示例图案填充系统合成器负责的画面。布局、缩放、标题、翻页和图标均使用产品代码。
namespace lume {
struct PreviewSample:private PixelSurface {
    std::shared_ptr<const tabs::Image> Picture(int which) {
        if (!Buffer(320,192,96)) return {};
        sample::Miniature(dc_,{0,0,w_,h_},which,false);
        GdiFlush();
        auto pic=std::make_shared<tabs::Image>();
        pic->width=w_;
        pic->height=h_;
        pic->pixels.resize(size_t(w_)*h_);
        for (int y=0;y<h_;++y) std::copy_n(canvas_+y*stride_,w_,pic->pixels.begin()+y*w_);
        return pic;
    }
    bool Draw(HDC target,POINT origin,int dpi,const Model& model,const Layout& dock,int hot,
              DockPalette& palette,FontCache& fonts) {
        DockGlass glass;
        DockThumbnails preview;
        const auto rect=dock.bounds.pixels(dpi);
        for (const auto& b:dock.buttons) {
            if (b.action!=Action::RestoreWindow) continue;
            const auto& item=model.windows.at(b.index);
            const auto r=Box{dock.bounds.x+b.icon.x,dock.bounds.y+b.icon.y,b.icon.w,b.icon.h}.pixels(dpi);
            auto& c=preview.cards_.emplace_back();
            c.source=item.Identity();
            c.icon=item.icon;
            c.size={item.previewSize[0],item.previewSize[1]};
            c.tile=DockThumbnails::Fit({r.left-rect.left,r.top-rect.top,r.right-r.left,r.bottom-r.top},c.size);
        }
        if (preview.cards_.size()!=2 || !glass.Compose(origin,dpi,model,dock,{hot},palette,true,0,&preview) ||
            !glass.CopyTo(target,origin) || !Buffer(rect.right-rect.left,rect.bottom-rect.top,dpi)) return false;
        std::fill_n(canvas_,stride_*h_,0u);
        for (const auto& c:preview.cards_) {
            auto frame=c.tile.frame.pixels(96);
            OffsetRect(&frame,origin.x,origin.y);
            sample::Miniature(target,frame,int(c.source.process)-1,true,c.tile.corner*2);
            const auto& b=c.tile.badge;
            Stamp(palette.art.Get(Action::Switch,c.icon,dpi),{b.x*64,b.y*64,b.w*64},false);
        }
        if (!CopyTo(target,origin)) return false;
        const auto& b=dock.buttons.at(hot);
        DockPreview panel;
        panel.dark_=palette.dark;
        panel.dpi_=dpi;
        panel.font_=fonts.Get(panel.Px(13),false,false,false);
        panel.work_={0,0,panel.Px(model.width),panel.Px(model.height+96)};
        panel.anchor_={origin.x+panel.Px(b.icon.x+b.icon.w/2),origin.y+panel.Px(b.icon.y)};
        const auto& item=model.windows.at(b.index);
        panel.windows_={item,item,item};
        panel.sourceIndex_=1;
        panel.windows_[0].title=L"项目笔记";
        panel.windows_[1].title=L"本月概览";
        panel.windows_[2].title=L"旅行相册";
        panel.tabs_={{{1},L"本月概览",true,Picture(0)},{{2},L"项目笔记",false,Picture(1)},
                     {{3},L"旅行相册",false,Picture(2)},{{4},L"新项目 · 待办清单"}};
        if (panel.dark_) {
            panel.inTabs_=true;
            panel.tabCenter_=panel.anchor_.x;
        }
        if (!panel.Arrange(true)) return false;
        if (panel.inTabs_) panel.hot_=1;
        auto area=panel.bounds_;
        const int width=area.right-area.left,height=area.bottom-area.top;
        if (area.top<panel.Px(28) || area.bottom>origin.y+panel.Px(dock.viewport.y) ||
            area.left<0 || area.right>panel.work_.right) return false;
        const int state=SaveDC(target);
        SetViewportOrgEx(target,area.left,area.top,nullptr);
        const int radius=panel.Px(24);
        HRGN clip=CreateRoundRectRgn(area.left,area.top,area.right+1,area.bottom+1,radius,radius);
        SelectClipRgn(target,clip);
        DeleteObject(clip);
        panel.Draw(target,{0,0,width,height});
        for (const auto& slot:panel.visible_) {
            if (panel.Cached()>=0) continue;
            auto r=slot.picture;
            int h=(r.right-r.left)*3/5;
            r.top+=(r.bottom-r.top-h)/2;
            r.bottom=r.top+h;
            sample::Miniature(target,r,slot.index==0?1:slot.index==1?0:2,false);
        }
        RestoreDC(target,state);
        return true;
    }
};
} // namespace lume
