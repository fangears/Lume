#include "src/DockGlass.h"
#include "src/DockMotion.h"
#include "src/DockReorder.h"
#include <objidl.h>
#include <gdiplus.h>
#include <algorithm>
#include <stdexcept>
#include <string>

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
    void Clear() {
        GdiFlush();
        std::fill_n(pixels,count,0xff1e4057u);
    }
};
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
    auto check=[&](const Layout& visible,int i,PointerState pointer={}) {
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
    };
    for (int i=0;i<=42;++i) {
        if (i==29) motion.Leave(true,time);
        else if (i<29) motion.Aim(bounds.x+14+(bounds.w-28)*(i<22?i:43-i)/21.,true,time);
        if (i==15 || i==30) {palette.dark=!palette.dark;++palette.revision;}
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
}
}
void TestDockGlass() {
    ULONG_PTR token{};
    Gdiplus::GdiplusStartupInput input;
    if (Gdiplus::GdiplusStartup(&token,&input,nullptr)!=Gdiplus::Ok)
        throw std::runtime_error("初始化图形库失败");
    try {
        compare(96,false);
        compare(120,true);
        compare(144,false);
        compare(192,true);
    } catch (...) {
        Gdiplus::GdiplusShutdown(token);
        throw;
    }
    Gdiplus::GdiplusShutdown(token);
}
