#include "src/DockGlass.h"
#include "src/DockMotion.h"
#include "src/DockReorder.h"
#include "src/ZoneMaterial.h"
#include <objidl.h>
#include <gdiplus.h>
#include <algorithm>
#include <stdexcept>
#include <string>

namespace lume {
// 模拟系统缩略图占据的上层矩形，只统计实际露在外框右侧的像素。
struct PreviewSample {
    static void BounceHits() {
        for (int width:{480,1024}) for (bool zoom:{false,true}) for (int count:{1,2}) {
            Model model;
            model.width=width;
            model.dockMagnify=zoom;
            auto layout=model.Dock();
            DockMotion motion;
            motion.SetBase(layout,width,zoom?defaultDockZoom:0);
            // 用无投影的开始图标采样，避免把真实阴影误作透明命中层。
            for (int i=0;i<2;++i) {
                layout.buttons[i].action=Action::Start;
                if (i<count) layout.buttons[i].bounce64=960;
            }
            motion.Tick(layout,{},true);
            DockGlass glass;
            DockPalette palette;
            if (!glass.Compose({},96,model,layout,{},palette,true)) throw std::runtime_error("跳跃绘制失败");
            const auto alpha=[&](int x,int y){return glass.canvas_[y*glass.stride_+x]>>24;};
            for (int i=0;i<count;++i) {
                const auto& b=layout.buttons[i];
                bool exposed=false;
                for (int y=0;y<layout.viewport.y;++y) {
                    if (alpha(b.box.right()-1,y) || (y<b.icon.y && alpha(b.icon.x+b.icon.w/2,y)))
                        throw std::runtime_error("跳跃图标上方或间隙拦截点击");
                    for (int x=b.icon.x;x<b.icon.right();++x)
                        if (alpha(x,y)>128 && layout.Hit(x,y)==i) exposed=true;
                }
                if (width==1024 && !exposed) throw std::runtime_error("露出的图标不可点击");
            }
        }
    }
    static void Alert(int dpi) {
        Model model;
        WindowItem item;
        item.handle=reinterpret_cast<HWND>(UINT_PTR{1});
        item.processId=1;
        item.isMinimized=true;
        item.previewSize={800,600};
        model.SetWindows({item});
        auto layout=model.Dock();
        auto it=std::ranges::find(layout.buttons,Action::RestoreWindow,&Button::action);
        if (it==layout.buttons.end()) throw std::runtime_error("缺少缩略图");
        DockMotion motion;
        motion.SetBase(layout,model.width);
        it->bounce64=15*64;
        motion.Tick(layout,{},true);
        const auto icon=it->icon.pixels(dpi);
        DockThumbnails previews;
        auto& card=previews.cards_.emplace_back();
        card.source=item.Identity();
        card.tile=DockThumbnails::Fit({icon.left,icon.top,icon.right-icon.left,icon.bottom-icon.top},{800,600});
        const auto frame=card.tile.frame;
        DockGlass glass;
        DockPalette palette;
        auto draw=[&](bool alert,bool full) {
            it->alert=alert;
            if (!glass.Compose({},dpi,model,layout,{},palette,full,0,&previews))
                throw std::runtime_error("缩略图通知绘制失败");
            int red=0;
            for (int y=frame.y;y<frame.y+MulDiv(12,dpi,96);++y)
                for (int x=frame.right();x<frame.right()+MulDiv(10,dpi,96);++x)
                    red+=glass.canvas_[y*glass.stride_+x]==0xffff3b30u;
            return red;
        };
        const int index=int(it-layout.buttons.begin());
        const POINT center{frame.right()+MulDiv(3,dpi,96),frame.y+MulDiv(5,dpi,96)};
        const POINT air{center.x+MulDiv(8,dpi,96),center.y};
        const auto hit=[&](POINT p) {
            return layout.Hit(MulDiv(p.x,96,dpi),MulDiv(p.y,96,dpi),glass.PreviewAlertAt(p));
        };
        if (draw(false,true) || hit(center)!=-1 || draw(true,false)<10 ||
            glass.canvas_[center.y*glass.stride_+center.x]!=0xffff3b30u || hit(center)!=index)
            throw std::runtime_error("缩略图通知点被遮挡或圆心不可点击");
        if (glass.canvas_[air.y*glass.stride_+air.x] || hit(air)!=-1 ||
            hit({center.x+MulDiv(4,dpi,96),center.y})!=-1)
            throw std::runtime_error("缩略图通知点外的透明像素或阴影拦截点击");
        if (dpi==96 && (layout.Hit(center.x,center.y)!=index || layout.Hit(air.x,air.y)!=-1))
            throw std::runtime_error("缩略图通知点逻辑命中与绘制不一致");
        if (draw(false,false) || hit(center)!=-1)
            throw std::runtime_error("缩略图通知点或点击区未清除");
    }
};
}

namespace {
using namespace lume;
struct Host {
    HDC dc{CreateCompatibleDC(nullptr)};
    HBITMAP bitmap{};
    HGDIOBJ old{};
    Pixel* pixels{};
    size_t count{};
    explicit Host(int w,int h) {
        BITMAPINFO fmt{};
        fmt.bmiHeader={sizeof(BITMAPINFOHEADER),w,-h,1,32,BI_RGB};
        void* data{};
        bitmap=CreateDIBSection(dc,&fmt,DIB_RGB_COLORS,&data,nullptr,0);
        if (!bitmap || !data) throw std::runtime_error("创建测试缓冲区失败");
        old=SelectObject(dc,bitmap);
        count=size_t(w)*h;
        pixels=static_cast<Pixel*>(data);
    }
    ~Host() { SelectObject(dc,old); DeleteObject(bitmap); DeleteDC(dc); }
    void Clear(Pixel color=0xff1e4057u) {
        GdiFlush();
        std::fill_n(pixels,count,color);
    }
};
void appearance(int dpi) {
    Model m;
    m.width=900;
    m.height=160;
    DockGlass glass,statusGlass;
    DockPalette palette;
    const auto layout=m.Dock();
    const auto bar=m.MenuBar();
    FontCache fonts;
    const int width=MulDiv(m.width,dpi,96);
    Host host(width,MulDiv(m.height,dpi,96));
    const auto draw=[&](const Layout& frame,Pixel color) {
        const auto box=frame.bounds.pixels(dpi);
        host.Clear(color);
        if (!glass.DrawTo(host.dc,{box.left,box.top},dpi,m,frame,{},palette))
            throw std::runtime_error("程序坞外观渲染失败");
        GdiFlush();
        const auto x=MulDiv(layout.bounds.x+8,dpi,96),y=MulDiv(layout.bounds.y+30,dpi,96);
        return host.pixels[y*width+x]&0xffffff;
    };
    auto status=[&](Pixel color) {
        host.Clear(color);
        if (!statusGlass.DrawStatusTo(host.dc,{},dpi,m,bar,{},nullptr,fonts,palette))
            throw std::runtime_error("状态栏外观渲染失败");
        GdiFlush();
        return host.pixels[MulDiv(m.barHeight/2,dpi,96)*width+width/2]&0xffffff;
    };
    // 复用同一个底板与图标缓存，比较黑白底图上的空白处，验证切换模式立即生效。
    for (bool dark:{false,true}) {
        palette.dark=dark;
        ++palette.revision;
        for (const bool effects:{true,false}) {
            palette.transparent=effects;
            ++palette.revision;
            for (auto style:{DockStyle::Transparent,DockStyle::Frosted,DockStyle::Opaque}) {
                m.dockStyle=style;
                const auto a=draw(layout,0xff000000),b=draw(layout,0xffffffff);
                const auto top=status(0xff000000),white=status(0xffffffff);
                if (style==DockStyle::Frosted && effects) {
                    if (!top || top==white || white==0xffffff || (white-top)!=(b-a))
                        throw std::runtime_error("两栏毛玻璃应使用相同的透光率");
                } else if (top!=a || white!=b) throw std::runtime_error("两栏背景不一致");
                if (style==DockStyle::Transparent) {
                    if (a || b<0xfefefe) throw std::runtime_error("全透明模式不应残留底板");
                } else if (style==DockStyle::Frosted && effects) {
                    if (!a || a==b || b==0xffffff) throw std::runtime_error("毛玻璃应保留部分透光");
                } else if (a!=b || a!=(dark?0x20242au:0xe6ebf2u))
                    throw std::runtime_error("普通背景应跟随明暗主题且不透光");
            }
        }
    }
    // 同色的单色托盘图标需要反差底板。用中心横线和透明的上下留白分别采样。
    const auto handle=LoadIconW(nullptr,IDI_APPLICATION);
    m.trayItems.emplace_back().icon=handle;
    auto& glyph=fonts.icons.try_emplace(handle,handle).first->second;
    glyph.w=glyph.h=16;
    const auto tray=m.MenuBar();
    const auto item=std::find_if(tray.buttons.begin(),tray.buttons.end(),[](const Button& b){
        return b.action==Action::Tray;
    });
    if (item==tray.buttons.end()) throw std::runtime_error("未显示测试托盘图标");
    const auto r=item->box.pixels(dpi);
    const int x=(r.left+r.right)/2,y=(r.top+r.bottom)/2;
    for (bool dark:{false,true}) {
        palette.dark=dark;
        ++palette.revision;
        glyph.darkGlyph=dark;
        glyph.lightGlyph=!dark;
        glyph.pixels.assign(16*16*4,0);
        for (int i=16*5;i<16*11;++i) {
            if (!dark) std::fill_n(glyph.pixels.data()+i*4,3,BYTE{255});
            glyph.pixels[i*4+3]=255;
        }
        host.Clear();
        if (!statusGlass.DrawStatusTo(host.dc,{},dpi,m,tray,{},nullptr,fonts,palette))
            throw std::runtime_error("托盘图标绘制失败");
        GdiFlush();
        const int center=host.pixels[y*width+x]&255;
        const int plate=host.pixels[(y+MulDiv(6,dpi,96))*width+x]&255;
        if ((dark?plate-center:center-plate)<160) throw std::runtime_error("单色托盘图标与底板对比不足");
    }
    for (int zoom:dockZoomLevels) {
        m.dockZoom=zoom;
        draw(layout,0xff000000);
        const auto before=glass.BufferBytes();
        draw(m.Dock(1.,2.),0xff000000);
        if (glass.BufferBytes()!=before) throw std::runtime_error("首次放大图标不应重建合成缓冲区");
    }
}
void dots(int dpi,bool dark) {
    Model m;
    m.stageMode=true;
    m.width=900;
    m.height=140;
    m.AddPin({L"C:\\Demo\\Exit.exe",{},L"已退出"});
    m.AddPin({L"C:\\Demo\\Pin.exe",{},L"常驻"});
    std::vector<WindowItem> apps;
    for (const auto* exe:{L"explorer",L"Pin",L"Running",L"Front",L"Small"}) {
        auto& w=apps.emplace_back();
        w.processId=static_cast<DWORD>(apps.size());
        w.handle=reinterpret_cast<HWND>(apps.size());
        w.exePath=L"C:\\Demo\\"+std::wstring(exe)+L".exe";
        w.stageParked=apps.size()<4;
        w.isMinimized=w.stageParked || apps.size()==5;
        w.isActive=apps.size()==4;
    }
    m.SetWindows(apps);
    DockGlass glass;
    DockPalette palette;
    palette.transparent=false;
    palette.dark=dark;
    const auto w=MulDiv(m.width,dpi,96),h=MulDiv(m.height,dpi,96);
    Host host(w,h);
    auto draw=[&](int expected) {
        const auto l=m.Dock();
        const auto rect=l.bounds.pixels(dpi);
        host.Clear();
        if (!glass.DrawTo(host.dc,{rect.left,rect.top},dpi,m,l,{},palette))
            throw std::runtime_error("运行标记绘制失败");
        GdiFlush();
        const int y=rect.bottom-MulDiv(6,dpi,96);
        int count=0;
        for (auto& b:l.buttons) {
            const int x=MulDiv(l.bounds.x+b.icon.x+b.icon.w/2,dpi,96);
            const bool white=(host.pixels[y*w+x]&0xffffff)==0xffffff;
            if (white!=(b.action==Action::Switch)) throw std::runtime_error("运行中的应用应各有一个白点");
            count+=white;
        }
        if (count!=expected) throw std::runtime_error("运行标记数量错误");
    };
    draw(4);
    apps.erase(apps.begin(),apps.begin()+2);
    m.SetWindows(apps);
    draw(2);
}

void compare(int dpi,bool crowded) {
    Model m;
    m.width=crowded?760:920;
    m.height=145;
    std::vector<WindowItem> apps;
    for (int i=0;i<(crowded?15:4);++i) {
        WindowItem app{};
        app.processId=800+i;
        app.exePath=L"C:\\Demo\\Test"+std::to_wstring(i)+L".exe";
        app.handle=reinterpret_cast<HWND>(UINT_PTR{100}+i);
        app.icon=LoadIconW(nullptr,i%2?IDI_INFORMATION:IDI_APPLICATION);
        apps.push_back(app);
    }
    m.SetWindows(std::move(apps));
    const auto w=MulDiv(m.width,dpi,96),h=MulDiv(m.height,dpi,96);
    Host cache(w,h),full(w,h);
    DockGlass glass;
    DockPalette palette;
    std::vector<Pixel> colors(32*120);
    for (int i=0;i<32*120;++i) colors[i]=0xff182553u+(i%120)*0x11201;
    palette.Replace({GlassSource::Blur({0,0,w,h},MulDiv(8,dpi,96),32,120,std::move(colors))});
    DockMotion motion;
    auto layout=m.Dock();
    const auto bounds=layout.bounds;
    motion.SetBase(layout,m.width);
    auto time=DockMotion::Time{};
    auto check=[&](const Layout& visible,int i,PointerState pointer={},bool settled=false) {
        auto rect=visible.bounds.pixels(dpi);
        auto at=POINT{rect.left,rect.top};
        cache.Clear();
        full.Clear();
        DockGlass fresh;
        if (!glass.DrawTo(cache.dc,at,dpi,m,visible,pointer,palette) ||
            !fresh.DrawTo(full.dc,at,dpi,m,visible,pointer,palette))
            throw std::runtime_error("程序坞渲染失败");
        GdiFlush();
        auto mismatch=std::mismatch(cache.pixels,cache.pixels+cache.count,full.pixels);
        if (mismatch.first!=cache.pixels+cache.count) {
            auto pixel=mismatch.first-cache.pixels;
            throw std::runtime_error("局部与完整渲染不一致，缩放 "+std::to_string(dpi)+"，帧 "+std::to_string(i)+
                "，坐标 "+std::to_string(pixel%w)+","+std::to_string(pixel/w));
        }
        if (cache.pixels[at.y*w+at.x]!=0xff1e4057u)
            throw std::runtime_error("程序坞圆角外应透明");
        if (!std::ranges::any_of(visible.buttons,[](const auto& b){
            return b.action==Action::DockGap || b.action==Action::None;
        })) return;
        // 在实际合成结果上核验分隔线的对比度。拖动时下载区不应再出现第二条线。
        auto hasLine=[&](int split) {
            const int x=MulDiv(visible.bounds.x+split,dpi,96);
            const int y=MulDiv(visible.bounds.y+visible.viewport.y+30,dpi,96);
            const auto row=cache.pixels+y*w;
            const int side=MulDiv(4,dpi,96);
            auto difference=[&](int dx) {
                int largest=0;
                for (int c:{0,8,16})
                    largest=std::max(largest,std::abs(int(row[x]>>c&255)-int(row[x+dx]>>c&255)));
                return largest;
            };
            return std::min(difference(-side),difference(side))>=26;
        };
        const auto split=DockReorder::Divider(visible);
        if (split.visible<=0 || !hasLine(split.visible))
            throw std::runtime_error("拖动分隔线不清晰，帧 "+std::to_string(i));
        if (!settled) return;
        int lines=0;
        for (size_t j=1;j<visible.buttons.size();++j) {
            const int left=visible.buttons[j-1].box.right(),right=visible.buttons[j].box.x;
            if (right-left>=dockDivider && hasLine((left+right)/2)) ++lines;
        }
        if (lines!=1) throw std::runtime_error("程序坞拖动时应只展示常驻区分隔线");
    };
    auto app=std::ranges::find(layout.buttons,Action::Switch,&Button::action);
    if (app==layout.buttons.end()) throw std::runtime_error("未找到提醒测试图标");
    auto reds=[&] {return std::count(cache.pixels,cache.pixels+cache.count,0xffff3b30u);};
    check(layout,-4);
    const auto baseline=reds();
    app->alert=true;
    check(layout,-3);
    if (reds()<=baseline+8) throw std::runtime_error("通知红点未绘制");
    app->alert=false;
    check(layout,-2);
    if (reds()!=baseline) throw std::runtime_error("局部刷新残留通知红点");
    app->alert=true;
    app->bounce64=15*64;
    motion.Tick(layout,time,true);
    check(layout,-1);
    if (reds()<=baseline+8) throw std::runtime_error("跳跃时红点被裁切");
    app->bounce64=0;
    motion.Tick(layout,time,true);
    for (int i=0;i<=42;++i) {
        if (i==29) motion.Leave(true,time);
        else if (i<29) motion.Aim(bounds.x+14+(bounds.w-28)*(i<22?i:43-i)/21.,true,time);
        if (i==15 || i==30) {palette.dark=!palette.dark;++palette.revision;}
        if (i==5) m.dockStyle=DockStyle::Transparent;
        if (i==18) m.dockStyle=DockStyle::Opaque;
        if (i==28) m.dockStyle=DockStyle::Frosted;
        if (i==24) {m.firstDock=1;layout=m.Dock();motion.SetBase(layout,m.width);}
        if (i==38) {palette.transparent=false;++palette.revision;}
        time+=std::chrono::milliseconds(16);
        motion.Tick(layout,time);
        check(layout,i,{i%4,i==19?3:-1});
    }
    if (motion.Active() || layout.bounds!=bounds) throw std::runtime_error("退出后未恢复初始布局");
    // 快速跨越分隔线并多次反向。局部刷新应完全抹去旧阴影、运行指示点和插入标记。
    DockReorder drag;
    auto magnified=m.Dock(1.,4.);
    const int slot=layout.offset+2;
    if (!drag.Begin(m,magnified,slot,time)) throw std::runtime_error("无法测试程序坞拖动");
    for (int i=0;i<38;++i) {
        const auto pos=i<4 || (i>=12 && i<17) ? 1u : i<22 ? layout.buttons.size()-1 : 2u;
        const auto& cell=layout.buttons[pos].box;
        drag.Aim({bounds.x+cell.x+cell.w/2,bounds.y+30},true,time);
        time+=std::chrono::milliseconds(12);
        drag.Tick(time);
        check(drag.Preview(),43+i);
    }
    check(layout,81);
    // 从无常驻到全部常驻，检查跨线、原路返回、取消以及页面两端。
    for (int pins:{0,2,m.DockCount()}) {
        while (m.PinnedCount()<pins)
            if (!m.MoveDockItem(m.PinnedCount(),{m.PinnedCount(),true})) throw std::runtime_error("常驻应用失败");
        auto base=m.Dock();
        const int index=base.offset;
        if (!drag.Begin(m,base,index,time)) throw std::runtime_error("无法启动跨组测试");
        for (int side:{-1,1,-1,1}) {
            const auto line=DockReorder::Divider(drag.Preview()).visible;
            drag.Aim({base.bounds.x+line+side*6,base.bounds.y+30},false,time);
            check(drag.Preview(),82+pins,{},true);
        }
        check(base,83+pins);
    }
    m.SetWindows({});
    auto stopped=m.Dock();
    if (!drag.Begin(m,stopped,stopped.offset,time)) throw std::runtime_error("未运行的常驻图标不可拖动");
    drag.Aim({stopped.bounds.right(),stopped.bounds.y+30},false,time);
    check(drag.Preview(),110,{},true);
    check(stopped,111);
}
void compareZones(int dpi) {
    Model model;
    model.desktopReady=true;
    model.files={{L"样本",L"旅行计划",L"文件夹",{}}};
    model.autoZones=true;
    model.Classify();
    auto& z=model.zones.at(1);
    FontCache fonts;
    DockPalette palette;
    const int step=MulDiv(7,dpi,96),cols=165,rows=125;
    const RECT screen{-step*80,-step*40,step*(cols-80),step*(rows-40)};
    std::vector<Pixel> pixels(cols*rows);
    for (int y=0;y<rows;++y) for (int x=0;x<cols;++x)
        pixels[y*cols+x]=0xff000000u|((y<60?214u:14u)<<16)|((x*7u%251)<<8)|(y<60?7u:232u);
    palette.Replace({GlassSource::Blur(screen,step,rows,cols,std::move(pixels))});
    const auto layout=model.ZoneView(z,{13,17,363,146});
    const auto rect=layout.bounds.pixels(dpi);
    const int w=rect.right-rect.left,h=rect.bottom-rect.top;
    Host cache(w,h),full(w,h);
    const POINT above{screen.left+step*5,screen.top+step*8},below{above.x,step*31};
    const auto button=std::ranges::find(layout.buttons,Action::File,&Button::action);
    if (button==layout.buttons.end()) throw std::runtime_error("找不到分区测试项");
    const int index=static_cast<int>(button-layout.buttons.begin());
    auto draw=[&](Host& host,POINT origin,int hot=-1,bool partial=false) {
        const auto state=SaveDC(host.dc);
        if (partial) {
            const auto clip=button->box.pixels(dpi);
            IntersectClipRect(host.dc,clip.left,clip.top,clip.right,clip.bottom);
        } else host.Clear();
        PaintContent(host.dc,dpi,View::Zone,model,layout,{hot},nullptr,fonts,&palette,origin);
        RestoreDC(host.dc,state);
        GdiFlush();
        if (host.pixels[0]!=0xff1e4057u) throw std::runtime_error("分区圆角外应保持透明");
        return host.pixels[h/2*w+w/2]&0xffffff;
    };
    for (bool dark:{false,true}) {
        palette.dark=dark;
        for (const auto style:{ZoneStyle::Frosted,ZoneStyle::Light,ZoneStyle::Dark}) {
            model.zoneStyle=style;
            const ZoneMaterial material(style,&palette);
            const auto a=draw(cache,above),b=draw(full,below);
            const bool glass=style==ZoneStyle::Frosted;
            if (glass!=(a!=b) || glass!=(material.Opacity()!=255))
                throw std::runtime_error("分区位置与透明度没有遵循外观偏好");
            if ((!glass && a!=(style==ZoneStyle::Dark?0x272932u:0xfafbfeu)) ||
                (glass && ((a>>16)<(b>>16) || (a&255)>(b&255))))
                throw std::runtime_error("分区底色与壁纸采样位置不符");
            draw(cache,above,index,true);
            draw(full,above,index);
            if (!std::equal(cache.pixels,cache.pixels+cache.count,full.pixels))
                throw std::runtime_error("分区局部重绘与整幅结果不一致，缩放 "+std::to_string(dpi));
            const auto r=button->box.pixels(dpi);
            const int width=r.right-r.left;
            Host tile(width,r.bottom-r.top);
            tile.Clear();
            const auto state=SaveDC(tile.dc);
            SetViewportOrgEx(tile.dc,-r.left,-r.top,nullptr);
            PaintContent(tile.dc,dpi,View::Zone,model,layout,{index},nullptr,fonts,&palette,above);
            RestoreDC(tile.dc,state);
            GdiFlush();
            for (int y=r.top;y<r.bottom;++y) {
                const auto first=tile.pixels+(y-r.top)*width;
                if (!std::equal(first,first+width,full.pixels+y*w+r.left))
                    throw std::runtime_error("分区小缓冲区偏移，缩放 "+std::to_string(dpi));
            }
        }
        palette.transparent=false;
        model.zoneStyle=ZoneStyle::Frosted;
        if (ZoneMaterial(model.zoneStyle,&palette).Opacity()!=255 || draw(full,above)!=(dark?0x272932u:0xfafbfeu))
            throw std::runtime_error("系统关闭透明效果时应回退到普通外观");
        palette.transparent=true;
    }
}
}
void TestDockGlass() {
    ULONG_PTR token{};
    Gdiplus::GdiplusStartupInput input;
    if (Gdiplus::GdiplusStartup(&token,&input,nullptr)!=Gdiplus::Ok)
        throw std::runtime_error("初始化图形库失败");
    try {
        for (int dpi:{96,120,144,192}) {
            appearance(dpi);
            PreviewSample::Alert(dpi);
            for (bool dark:{false,true}) dots(dpi,dark);
        }
        PreviewSample::BounceHits();
        compare(96,false);
        compare(120,true);
        compare(144,false);
        compare(192,true);
        for (const auto dpi:{96,120,144,192}) compareZones(dpi);
    } catch (...) {
        Gdiplus::GdiplusShutdown(token);
        throw;
    }
    Gdiplus::GdiplusShutdown(token);
}
