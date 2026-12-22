#include "src/DockMotion.h"
#include <algorithm>
#include <chrono>
#include <stdexcept>

namespace {
using namespace lume;
using namespace std::chrono_literals;

#define EXPECT_DOCK(test) do { if (!(test)) throw std::runtime_error( \
    "dock " + std::to_string(__LINE__) + " " #test); } while (false)

int X(const Layout& l, size_t i) {
    const auto r = l.buttons[i].box;
    return l.bounds.x + r.x + r.w / 2;
}

void CheckFrame(const Layout& base, const Layout& frame, int width) {
    EXPECT_DOCK(frame.bounds.x >= 0 && frame.bounds.right() <= width);
    EXPECT_DOCK(frame.bounds.bottom() == base.bounds.bottom());
    EXPECT_DOCK(frame.viewport.h == base.bounds.h && frame.viewport.w == base.bounds.w);
    EXPECT_DOCK(frame.viewport.y + frame.bounds.y == base.bounds.y);
    EXPECT_DOCK(frame.viewport.x + frame.bounds.x == base.bounds.x);
    for (int dpi : {96, 120, 144, 168, 192, 240}) {
        auto plate = frame.viewport;
        plate.x += frame.bounds.x;
        plate.y += frame.bounds.y;
        auto before = base.bounds.pixels(dpi), after = plate.pixels(dpi);
        EXPECT_DOCK(EqualRect(&before, &after));
    }
    EXPECT_DOCK(frame.buttons.size() == base.buttons.size());
    EXPECT_DOCK(frame.maxOffset == base.maxOffset && frame.offset == base.offset);
    int right = 0;
    for (size_t i = 0; i < frame.buttons.size(); ++i) {
        const auto& b = frame.buttons[i];
        const auto& a = base.buttons[i];
        const Box r = b.box, icon = b.icon;
        EXPECT_DOCK(b.tip == a.tip && b.index == a.index && b.action == a.action);
        EXPECT_DOCK(r.x >= right && r.right() <= frame.bounds.w && r.y >= 0);
        EXPECT_DOCK(r.bottom() + frame.bounds.y == a.box.bottom() + base.bounds.y);
        const int center = icon.w ? icon.x + icon.w / 2 : r.x + r.w / 2;
        EXPECT_DOCK(center >= frame.viewport.x && center < frame.viewport.right());
        if (b.action == Action::Next || b.action == Action::Previous) {
            EXPECT_DOCK(!icon.w && r.w == a.box.w && r.h == a.box.h);
        } else {
            EXPECT_DOCK(icon.w >= a.icon.w && icon.h >= a.icon.h);
            if (b.action==Action::RestoreWindow) {
                EXPECT_DOCK(std::abs(icon.w*a.icon.h-icon.h*a.icon.w)<=std::max(a.icon.h,a.icon.w));
            } else EXPECT_DOCK(icon.w==icon.h);
            EXPECT_DOCK(icon.x >= r.x && icon.right() <= r.right());
            EXPECT_DOCK(icon.y >= r.y && icon.bottom() <= r.bottom());
            EXPECT_DOCK(icon.bottom() + frame.bounds.y <= a.icon.bottom() + base.bounds.y);
            EXPECT_DOCK(icon.right() > frame.viewport.x && icon.x < frame.viewport.right());
        }
        right = r.right();
    }
}

void Sweep(const Layout& base, int width, int zoom) {
    DockMotion motion;
    Layout frame = base;
    const auto pointer = frame.buttons.data();
    motion.SetBase(frame, width, zoom);
    auto now = DockMotion::Time{};
    Box expanded{};
    for (size_t i = 0; i < base.buttons.size(); ++i) {
        const Box box = base.buttons[i].box;
        for (int dx : {0, box.w / 2, box.w - 1}) {
            const int x = base.bounds.x + box.x + dx;
            motion.Aim(x, false, now);
            motion.Tick(frame, now);
            CheckFrame(base, frame, width);
            if (!expanded.w) expanded = frame.bounds;
            EXPECT_DOCK(expanded == frame.bounds);
            EXPECT_DOCK(!motion.Active() && frame.buttons.data() == pointer);
            EXPECT_DOCK(frame.Hit(x - frame.bounds.x, frame.viewport.y + base.bounds.h / 2) == static_cast<int>(i));
            if (base.buttons[i].icon.w && dx == box.w / 2) {
                EXPECT_DOCK(frame.buttons[i].icon.w > base.buttons[i].icon.w);
                EXPECT_DOCK(std::abs(X(frame, i) - x) <= 1);
            }
        }
    }
    motion.Leave(false, now);
    motion.Tick(frame, now);
    EXPECT_DOCK(frame == base && !motion.Active());

    // 入场、快速反向和离开期间窗口仅切换两次大小，底板不改变任何一条边。
    for (int tick = 0; tick < 100; ++tick) {
        if (tick <= 45) {
            const auto i = tick % 2 ? 0 : base.buttons.size() - 1;
            motion.Aim(X(base, i), true, now);
        } else if (tick == 46) motion.Leave(true, now);
        now += 7ms;
        motion.Tick(frame, now);
        CheckFrame(base, frame, width);
        if (!motion.Active() && tick > 45) break;
        EXPECT_DOCK(frame.bounds == expanded);
    }
    EXPECT_DOCK(!motion.Active() && frame == base);
}

void CheckContinuousWave(const Layout& base, int width, int zoom = defaultDockZoom) {
    DockMotion motion;
    Layout frame = base;
    motion.SetBase(frame, width, zoom);
    std::vector<int> sizes;
    for (const auto& b : base.buttons) sizes.push_back(b.icon.w);
    const int first = X(base, 0), last = X(base, frame.buttons.size() - 1);
    for (int x = first; x <= last; ++x) {
        motion.Aim(x, false, {});
        motion.Tick(frame, {});
        for (size_t i = 0; i < sizes.size(); ++i) {
            const int size = frame.buttons[i].icon.w;
            if (x > first) {
                EXPECT_DOCK(std::abs(size - sizes[i]) <= 1);
                if (x <= X(base, i)) EXPECT_DOCK(size >= sizes[i]);
                if (x > X(base, i) + 1) EXPECT_DOCK(size <= sizes[i]);
            }
            sizes[i] = size;
        }
    }
}
void Bounce() {
    Model m;
    WindowItem app;
    app.handle=reinterpret_cast<HWND>(UINT_PTR{42});
    app.processId=42;
    app.previewSize={1100,1500};
    for (bool preview:{false,true}) for (int zoom:{0,125,200}) {
        app.isMinimized=preview;
        m.SetWindows({app});
        m.dockMagnify=zoom!=0;
        const auto base=m.Dock();
        auto frame=base;
        const auto it=std::ranges::find(frame.buttons,preview?Action::RestoreWindow:Action::Switch,&Button::action);
        EXPECT_DOCK(it!=frame.buttons.end());
        const size_t i=size_t(it-frame.buttons.begin());
        const auto reserve=DockMotion::BufferSize(base,zoom);
        DockMotion motion;
        motion.SetBase(frame,m.width,zoom);
        for (bool hover:{false,true}) {
            if (hover && zoom) motion.Aim(X(base,i),false,{});
            motion.Tick(frame,{});
            const auto rest=frame;
            for (short step:{short(1),short(855),short(960),short(0)}) {
                it->bounce64=step;
                it->bouncing=step!=0;
                EXPECT_DOCK(motion.Tick(frame,{},true));
                CheckFrame(base,frame,m.width);
                EXPECT_DOCK(frame.bounds.h+6<=reserve.cy);
                EXPECT_DOCK(it->icon.y>=0 && frame.bounds.y+frame.viewport.y==base.bounds.y);
                const auto& prior=rest.buttons[i];
                EXPECT_DOCK((frame.bounds.y+it->icon.y)*64+it->fine.y+step==
                    (rest.bounds.y+prior.icon.y)*64+prior.fine.y);
                if (!hover && step) {
                    EXPECT_DOCK(frame.viewport.y>=18);
                    EXPECT_DOCK(frame.buttons.front().box.y>=frame.viewport.y);
                }
            }
            EXPECT_DOCK(frame==rest);
        }
    }
}
void BounceHits() {
    for (int width:{480,1024}) for (int zoom:{0,defaultDockZoom}) for (int count:{1,2}) {
        Model m;
        m.width=width;
        m.dockMagnify=zoom!=0;
        auto layout=m.Dock();
        DockMotion motion;
        motion.SetBase(layout,width,zoom);
        for (int i=0;i<count;++i) layout.buttons[i].bounce64=960;
        EXPECT_DOCK(motion.Tick(layout,{},true));
        const int plate=layout.viewport.y;
        for (int i=0;i<count;++i) {
            const auto& b=layout.buttons[i];
            const int x=b.icon.x+b.icon.w/2;
            EXPECT_DOCK(layout.Hit(x,std::min(plate,b.icon.y)-1)==-1);
            EXPECT_DOCK(layout.Hit(x,b.icon.y)==i);
            for (int y=0;y<plate;++y) EXPECT_DOCK(layout.Hit(b.box.right()-1,y)==-1);
            if (width==1024) EXPECT_DOCK(b.icon.y<plate && layout.Hit(x,plate-1)==i);
        }
    }
}
void VariableTiles() {
    Model m;
    std::vector<WindowItem> windows;
    for (int i=0;i<14;++i) {
        auto& w=windows.emplace_back();
        w.handle=reinterpret_cast<HWND>(UINT_PTR(i+1));
        w.processId=77;
        w.isMinimized=true;
        w.previewSize={i%3==0?2560:i%3==1?580:1280,1024};
    }
    m.SetWindows(windows);
    for (const int width:{280,320,400,460,580,768,960,1440,2560,3840}) {
        m.width=width;
        m.dockZoom=dockZoomLevels.back();
        for (int i=0;i<int(windows.size());++i) {
            m.RevealMinimized(i);
            const auto l=m.Dock();
            const auto at=std::ranges::find_if(l.buttons,[&](const Button& b){
                return b.action==Action::RestoreWindow && b.index==i;
            });
            EXPECT_DOCK(at!=l.buttons.end() && at->icon.h==l.bounds.h);
            if (width>=960) EXPECT_DOCK(at->icon.w==MulDiv(60,windows[i].previewSize[0],1024));
            for (int j=0;j<int(l.buttons.size());++j) CheckFrame(l,m.Dock(1.,j),width);
        }
    }
}
} // namespace

void TestDockMotion() {
    Bounce();
    BounceHits();
    VariableTiles();
    Model model;
    const auto screen = reinterpret_cast<HMONITOR>(UINT_PTR{7});
    model.displays = {screen};
    for (int count : {0, 3, 48}) {
        std::vector<WindowItem> windows;
        for (int i = 1; i <= count; ++i) {
            auto& item = windows.emplace_back();
            item.handle = reinterpret_cast<HWND>(static_cast<UINT_PTR>(i));
            item.monitor = screen;
            item.processId = i;
            item.appName = L"用于验证布局不重建的应用程序 " + std::to_wstring(i);
        }
        model.SetWindows(std::move(windows));
        for (int width : {280, 320, 400, 460, 579, 580, 768, 1024, 1440, 2560}) {
            model.width = width;
            model.firstDock = count / 2;
            const auto dock = model.Dock();
            for (int zoom:dockZoomLevels) {
                model.dockZoom=zoom;
                Sweep(dock,width,zoom);
                for (size_t i=0;i<dock.buttons.size();++i)
                    CheckFrame(dock,model.Dock(1.,static_cast<double>(i)),width);
                if (count==48 && (width==320 || width==768)) CheckContinuousWave(dock,width,zoom);
            }
        }
    }

    model.width = 1440;
    model.firstDock = 0;
    const Layout base = model.Dock();
    CheckContinuousWave(base, model.width);
    auto frame = base;
    DockMotion motion;
    motion.SetBase(frame, model.width);
    auto now = DockMotion::Time{};
    constexpr size_t index = 8;
    const int center = X(base, index);
    for (int zoom:dockZoomLevels) {
        model.dockZoom=zoom;
        const auto enlarged=model.Dock(1.,double(index));
        EXPECT_DOCK(enlarged.buttons[index].icon.w==MulDiv(base.buttons[index].icon.w,zoom,100));
        auto sample=base;
        DockMotion live;
        live.SetBase(sample,model.width,zoom);
        const auto box=base.buttons[index].box;
        live.Aim(base.bounds.x+box.x+box.w*.5,false,now);
        live.Tick(sample,now);
        EXPECT_DOCK(sample==enlarged);
        model.dockMagnify=false;
        EXPECT_DOCK(model.Dock(1.,double(index))==base);
        model.dockMagnify=true;
    }
    model.dockZoom=defaultDockZoom;
    for (int dpi : {96, 120, 144, 168, 192, 240}) {
        constexpr int left = -3840;
        const int physical = left + MulDiv(center, dpi, 96);
        motion.Aim((physical - left) * 96. / dpi, true, now);
        now += 210ms;
        motion.Tick(frame, now);
        EXPECT_DOCK(frame.buttons[index].icon.w >= 72 && frame.buttons[index].icon.w <= 76 && !motion.Active());
        EXPECT_DOCK(frame.buttons[index].icon.w > frame.buttons[index + 1].icon.w);
        EXPECT_DOCK(frame.buttons[index + 1].icon.w > frame.buttons[index + 2].icon.w);
        EXPECT_DOCK(frame.buttons[index + 2].icon.w > frame.buttons[index + 4].icon.w);
        EXPECT_DOCK(!motion.Tick(frame, now));
    }
    // 同一个按钮内移动也应有连续变化，不能只按按钮序号跳变。
    const int neighbor = frame.buttons[index + 1].icon.w;
    motion.Aim(center + 18, false, now);
    EXPECT_DOCK(motion.Tick(frame, now) && frame.buttons[index + 1].icon.w > neighbor);
    for (int step = 0; step < 120; ++step) {
        const size_t i = step % 2 ? 0 : frame.buttons.size() - 1;
        const int x = X(base, i);
        motion.Aim(x, true, now);
        now += 5ms;
        motion.Tick(frame, now);
        CheckFrame(base, frame, model.width);
        EXPECT_DOCK(std::abs(X(frame, i) - x) <= 1);
    }
    motion.Leave(true, now);
    for (int n = 0; n < 30 && motion.Active(); ++n) {
        now += 8ms;
        motion.Tick(frame, now);
    }
    EXPECT_DOCK(frame == base && !motion.Active());
    motion.Aim(center, true, now);
    now += 24ms;
    motion.Tick(frame, now);
    EXPECT_DOCK(motion.Active() && frame != base);
    auto replacement = model.Dock();
    motion.SetBase(replacement, model.width);
    EXPECT_DOCK(replacement == frame);
    motion.Clear();
    EXPECT_DOCK(!motion.Active());
}
