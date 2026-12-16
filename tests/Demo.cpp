// 离屏演示单独编译。只绘制项目自带的模拟应用，不录制桌面、光标或声音。
#include "src/DockMotion.h"
#include "src/Genie.h"
#include "src/MissionView.h"
#include "src/DockReorder.h"
#include "src/StageView.h"
#include "src/TopPanels.h"
#include "SampleScene.h"
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <wrl/client.h>
#include <array>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <source_location>
#include <stdexcept>

namespace {
using Microsoft::WRL::ComPtr;
using namespace lume;
constexpr int w=1024,h=576,fps=60,frames=fps*10,top=28;

void check(HRESULT result,std::source_location line=std::source_location::current()) {
    if (FAILED(result)) {
        std::fprintf(stderr,"演示生成失败，第 %u 行，错误 %08lx\n",line.line(),result);
        throw std::runtime_error("编码失败");
    }
}

struct Buffer {
    HDC dc=CreateCompatibleDC(nullptr);
    HBITMAP bitmap{};
    HGDIOBJ old{};
    BYTE* pixels{};
    Buffer(int width=w,int height=h) {
        BITMAPINFO format{};
        format.bmiHeader={sizeof(BITMAPINFOHEADER),width,-height,1,32,BI_RGB};
        void* data{};
        bitmap=CreateDIBSection(dc,&format,DIB_RGB_COLORS,&data,nullptr,0);
        if (!data || !bitmap) check(E_OUTOFMEMORY);
        old=SelectObject(dc,bitmap);
        pixels=static_cast<BYTE*>(data);
    }
    Buffer(const Buffer&)=delete;
    ~Buffer(){SelectObject(dc,old);DeleteObject(bitmap);DeleteDC(dc);}
};

ComPtr<IMFMediaType> video(const GUID& format) {
    ComPtr<IMFMediaType> t;
    check(MFCreateMediaType(&t));
    check(t->SetGUID(MF_MT_MAJOR_TYPE,MFMediaType_Video));
    check(t->SetGUID(MF_MT_SUBTYPE,format));
    check(t->SetUINT32(MF_MT_INTERLACE_MODE,MFVideoInterlace_Progressive));
    check(MFSetAttributeSize(t.Get(),MF_MT_FRAME_SIZE,w,h));
    check(MFSetAttributeRatio(t.Get(),MF_MT_FRAME_RATE,fps,1));
    check(MFSetAttributeRatio(t.Get(),MF_MT_PIXEL_ASPECT_RATIO,1,1));
    return t;
}
LONGLONG stamp(int frame) {return 10000000LL*frame/fps;}

struct Movie {
    ComPtr<IMFSinkWriter> writer;
    DWORD stream{};
    explicit Movie(const wchar_t* path) {
        ComPtr<IMFAttributes> options;
        check(MFCreateAttributes(&options,1));
        check(options->SetUINT32(MF_SINK_WRITER_DISABLE_THROTTLING,TRUE));
        check(MFCreateSinkWriterFromURL(path,nullptr,options.Get(),&writer));
        auto out=video(MFVideoFormat_H264);
        check(out->SetUINT32(MF_MT_AVG_BITRATE,4500000));
        check(writer->AddStream(out.Get(),&stream));
        auto in=video(MFVideoFormat_NV12);
        check(writer->SetInputMediaType(stream,in.Get(),nullptr));
        check(writer->BeginWriting());
    }
    void append(int i,BYTE* frame) {
        constexpr DWORD bytes=w*h*3/2;
        ComPtr<IMFMediaBuffer> data;
        check(MFCreateMemoryBuffer(bytes,&data));
        BYTE* yPlane{};
        check(data->Lock(&yPlane,nullptr,nullptr));
        auto* chroma=yPlane+w*h;
        for (int y=0;y<h;y+=2) for (int x=0;x<w;x+=2) {
            const int n=y*w+x;
            int r=0,g=0,b=0;
            for (const int p:{n,n+1,n+w,n+w+1}) {
                const BYTE* a=frame+p*4;
                yPlane[p]=static_cast<BYTE>(((66*a[2]+129*a[1]+25*a[0]+128)>>8)+16);
                b+=a[0];g+=a[1];r+=a[2];
            }
            *chroma++=static_cast<BYTE>(((-38*r-74*g+112*b+512)>>10)+128);
            *chroma++=static_cast<BYTE>(((112*r-94*g-18*b+512)>>10)+128);
        }
        check(data->Unlock());
        check(data->SetCurrentLength(bytes));
        ComPtr<IMFSample> sample;
        check(MFCreateSample(&sample));
        check(sample->AddBuffer(data.Get()));
        check(sample->SetSampleTime(stamp(i)));
        check(sample->SetSampleDuration(stamp(i+1)-stamp(i)));
        check(writer->WriteSample(stream,sample.Get()));
    }
};

// 仅将刚生成的演示帧解码，用于逐帧检查缩放和色彩。
void inspectFrame(IMFSample* sample,const wchar_t* file,int count) {
    if (count!=47 && count!=94 && count!=215 && count!=430 && count!=435 && count!=449 && count!=77 && count!=131 && count!=151 && count!=163 && count!=174 &&
        count!=212 && count!=265 && count!=298 && count!=307 && count!=317 && count!=371 && count!=425 &&
        count!=517 && count!=536 && count!=565 && count!=586) return;
    auto output=std::filesystem::path(file);
    output.replace_extension(std::to_wstring(count)+L".png");
    if (std::filesystem::exists(output)) return;
    ComPtr<IMFMediaBuffer> buffer;
    check(sample->ConvertToContiguousBuffer(&buffer));
    Buffer frame;
    BYTE* src{};
    DWORD bytes{};
    check(buffer->Lock(&src,nullptr,&bytes));
    if (bytes==w*h*3/2) {
        auto rgb=[](int value){return static_cast<BYTE>(std::clamp((value+128)>>8,0,255));};
        for (int y=0;y<h;++y) for(int x=0;x<w;++x) {
            const auto offset=y*w+x,uv=w*h+y/2*w+(x&~1);
            const int luma=298*(src[offset]-16),u=src[uv]-128,v=src[uv+1]-128;
            auto* px=frame.pixels+offset*4;
            px[0]=rgb(luma+516*u);
            px[1]=rgb(luma-100*u-208*v);
            px[2]=rgb(luma+409*v);
        }
    }
    check(buffer->Unlock());
    Gdiplus::Bitmap image(w,h,w*4,PixelFormat32bppRGB,frame.pixels);
    constexpr CLSID png{0x557cf406,0x1a04,0x11d3,{0x9a,0x73,0,0,0xf8,0x1e,0xf3,0x2e}};
    if (image.Save(output.c_str(),&png)!=Gdiplus::Ok) check(E_FAIL);
}
void verify(const wchar_t* file,bool showFrames) {
    ComPtr<IMFSourceReader> reader;
    check(MFCreateSourceReaderFromURL(file,nullptr,&reader));
    constexpr auto channel=static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM);
    ComPtr<IMFMediaType> type;
    check(reader->GetCurrentMediaType(channel,&type));
    UINT32 width{},height{},n{},d{};
    check(MFGetAttributeSize(type.Get(),MF_MT_FRAME_SIZE,&width,&height));
    check(MFGetAttributeRatio(type.Get(),MF_MT_FRAME_RATE,&n,&d));
    if (width!=w || height!=h || !d || n!=fps*d) check(E_UNEXPECTED);
    ComPtr<IMFMediaType> input;
    check(MFCreateMediaType(&input));
    check(input->SetGUID(MF_MT_MAJOR_TYPE,MFMediaType_Video));
    check(input->SetGUID(MF_MT_SUBTYPE,MFVideoFormat_NV12));
    check(reader->SetCurrentMediaType(channel,nullptr,input.Get()));
    int count=0;
    while (true) {
        DWORD flags{};
        LONGLONG t{};
        ComPtr<IMFSample> frame;
        check(reader->ReadSample(channel,0,nullptr,&flags,&t,&frame));
        if (flags&MF_SOURCE_READERF_ERROR) check(E_FAIL);
        if (frame) {
            if (std::abs(t-stamp(count))>1000) check(E_UNEXPECTED);
            DWORD bytes{};
            check(frame->GetTotalLength(&bytes));
            if (bytes<w*h*3/2) check(E_UNEXPECTED);
            if (showFrames) inspectFrame(frame.Get(),file,count);
            ++count;
        }
        if (flags&MF_SOURCE_READERF_ENDOFSTREAM) break;
    }
    if (count!=frames) check(E_UNEXPECTED);
    std::printf("已解码核验 %d 帧，%u × %u 像素，每秒 %d 帧，时长 %d 秒。\n",count,width,height,fps,count/fps);
}

constexpr RECT stage{274,71,874,431};

class Example {
    Buffer wallpaper;
    Buffer menu{352,352};
    std::array<Buffer,4> pictures;
    MissionView mission;
    std::array<HICON,3> icons{};
    HICON logo{};
    Model model;
    DockPalette palette;
    StageView strip;
    DockGlass glass;
    DockMotion dockMotion;
    DockReorder reorder;
    DockGhost ghost;
    Layout dock,rail,bar;
    FontCache fonts;
    int lead=0,old=-1;
    int switched=-100;
    HWND host{};
    GlassBand cover;
    Clock::time_point began{};
    static POINT center(RECT r) {return {(r.left+r.right)/2,(r.top+r.bottom)/2};}
    RECT card(int row) const {
        auto spot=PreviewArea(rail.buttons.at(row).box).pixels(96);
        OffsetRect(&spot,rail.bounds.x,top+rail.bounds.y);
        return spot;
    }
    void focus(int next) {
        auto list=model.windows;
        for (int i=0;i<3;++i) {
            list[i].isActive=i==next;
            list[i].stageParked=list[i].isMinimized=i!=next;
        }
        model.SetWindows(std::move(list));
        bar=model.MenuBar();
        rail=model.Rail(true,model.displays.front(),model.height);
    }
    HWND actor(int n) const {return n<0?nullptr:model.windows[n].handle;}
    RECT icon(int n) const {
        for (const auto& button:dock.buttons) if (button.action==Action::Switch && button.index==n) {
            auto r=(button.icon.w?button.icon:button.box).pixels(96);
            OffsetRect(&r,dock.bounds.x,dock.bounds.y+top);
            return r;
        }
        return {};
    }
    void arrange(bool animate) {
        POINT origin{rail.bounds.x,top+rail.bounds.y};
        strip.Sync(host,rail,model,96,{},palette,origin,animate);
        strip.Place(host,origin,0);
        strip.AlignCards();
    }
    void switchAt(int tick,int next,bool inDock=false) {
        old=lead;
        lead=next;
        if (lead==old) check(E_INVALIDARG);
        const auto arrival=inDock?strip.LaunchPoint(actor(lead),icon(lead)):strip.Origin(actor(lead));
        focus(lead);
        const auto dest=old>=0?card(0):RECT{};
        auto& motion=strip.transition;
        if (!motion.Start(actor(old),dest,actor(lead),arrival,{},&cover)) check(E_FAIL);
        strip.Handoff(motion.Compositing());
        switched=tick;
        began=Clock::now();
        arrange(true);
    }
    void drawMotion(int tick,POINT at) {
        auto& motion=strip.transition;
        if (tick>switched && (motion.Active() || strip.Moving())) {
            const auto t=began+std::chrono::nanoseconds(1000000000LL*(tick-switched)/fps);
            if (motion.Active()) motion.Tick(t);
            strip.Advance(host,t);
        }
        if (!motion.Active()) drawWindow(lead,stage);
        for (const auto& b:rail.buttons) {
            const auto source=actor(b.index);
            drawWindow(b.index,strip.Origin(source),strip.Visibility(source));
        }
        strip.Repaint({strip.Hit({at.x-rail.bounds.x,at.y-rail.bounds.y-top})},palette);
        if (!strip.CopyOverlay(frame.dc)) check(E_FAIL);
        if (!motion.Active()) return;
        auto layer=[&](int n) {
            if (n<0) return;
            const auto image=motion.Visible(actor(n));
            drawWindow(n,image.area,image.opacity);
        };
        for (int n=0;n<3;++n) if (n!=old && n!=lead) layer(n);
        layer(old);
        layer(lead);
    }
    void drawWindow(int which,RECT target,BYTE opacity=255) {
        if (!opacity || which<0) return;
        int d=std::min<long>(24,(target.right-target.left)/8);
        auto saved=SaveDC(frame.dc);
        auto clip=CreateRoundRectRgn(target.left,target.top,target.right+1,target.bottom+1,d,d);
        ExtSelectClipRgn(frame.dc,clip,RGN_AND);
        DeleteObject(clip);
        AlphaBlend(frame.dc,target.left,target.top,target.right-target.left,target.bottom-target.top,
            pictures[which].dc,0,0,600,360,{AC_SRC_OVER,0,opacity,0});
        RestoreDC(frame.dc,saved);
    }
    POINT position(int tick) const {
        const POINT rail1=center(card(0)),rail2=center(card(1));
        struct Mark {int tick;POINT point;};
        const std::array<Mark,32> spots{{
            {0,{311,453}},{24,{338,535}},{87,{686,535}},{111,{566,535}},{117,{566,535}},
            {127,{546,511}},{146,{414,513}},{160,{444,532}},{167,{444,532}},
            {198,rail1},{210,rail1},{244,rail2},{267,rail2},
            {284,center(icon(0))},{288,center(icon(0))},{295,center(icon(1))},{302,center(icon(2))},
            {309,center(icon(0))},{316,center(icon(2))},{324,center(icon(1))},{330,center(icon(1))},
            {364,{840,14}},{387,{840,14}},{405,{966,14}},{433,{966,14}},{464,{942,114}},{472,{942,114}},
            {506,{213,182}},{526,{213,182}},{551,{94,153}},{568,{94,153}},{600,{324,204}}
        }};
        for (size_t i=1;i<spots.size();++i) if (tick<=spots[i].tick) {
            auto a=spots[i-1],b=spots[i];
            const auto x=double(tick-a.tick)/(b.tick-a.tick);
            const auto f=x*x*(3.-2.*x);
            return {std::lround(std::lerp(a.point.x,b.point.x,f)),std::lround(std::lerp(a.point.y,b.point.y,f))};
        }
        return spots.back().point;
    }
    void pointer(POINT at) {
        using namespace Gdiplus;
        Graphics g(frame.dc);
        g.SetSmoothingMode(SmoothingModeAntiAlias);
        g.TranslateTransform(static_cast<REAL>(at.x),static_cast<REAL>(at.y));
        PointF arrow[]={{0,0},{0,18},{4.6f,13.7f},{8,20.5f},{11.4f,18.9f},{8,12.3f},{14.6f,12.1f}};
        SolidBrush body(Color(255,15,17,23));
        Pen outside(Color(255,255,255,255),1.5f);
        outside.SetLineJoin(LineJoinRound);
        g.FillPolygon(&body,arrow,7);
        g.DrawPolygon(&outside,arrow,7);
    }
    void panel(View view,const Layout& layout,int hot=-1) {
        auto saved=SaveDC(frame.dc);
        SetViewportOrgEx(frame.dc,layout.bounds.x,layout.bounds.y+top,nullptr);
        IntersectClipRect(frame.dc,0,0,layout.bounds.w,layout.bounds.h);
        PaintContent(frame.dc,96,view,model,layout,{hot},logo,fonts,&palette,{layout.bounds.x,layout.bounds.y+top});
        RestoreDC(frame.dc,saved);
    }
    void flyout(View view,const Layout& layout,int tick,POINT pointer) {
        Motion slide{{},PanelPose::duration,0.,1.};
        const auto time=Clock::time_point{}+std::chrono::nanoseconds(1000000000LL*tick/fps);
        const auto pose=PanelPose::Sample(slide.Value(time),96);
        const auto r=layout.bounds;
        const int x=r.x,y=r.y+top-pose.lift;
        PaintContent(menu.dc,96,view,model,layout,{layout.Hit(pointer.x-x,pointer.y-y)},logo,fonts);
        auto saved=SaveDC(frame.dc);
        const int d=2*Radius(view,layout);
        auto region=CreateRoundRectRgn(x,y,x+r.w+1,y+r.h+1,d,d);
        ExtSelectClipRgn(frame.dc,region,RGN_AND);
        DeleteObject(region);
        AlphaBlend(frame.dc,x,y,r.w,r.h,menu.dc,0,0,r.w,r.h,{AC_SRC_OVER,0,pose.alpha,0});
        RestoreDC(frame.dc,saved);
    }
public:
    Buffer frame;
    explicit Example(bool overview) {
        logo=static_cast<HICON>(LoadImageW(nullptr,L"src\\Lume.ico",IMAGE_ICON,32,32,LR_LOADFROMFILE));
        sample::Background(wallpaper.dc,w,h);
        GdiFlush();
        constexpr int step=7,rows=(h+step-1)/step,cols=(w+step-1)/step;
        std::vector<Pixel> colors;
        for (int row=0;row<rows;++row) for (int col=0;col<cols;++col) {
            const int y=std::max(0,h-rows*step+row*step+step/2),x=std::min(w-1,col*step+step/2);
            colors.push_back(reinterpret_cast<Pixel*>(wallpaper.pixels)[y*w+x]|0xff000000);
        }
        palette.bands.push_back(GlassSource::Blur({0,0,w,h},step,rows,cols,std::move(colors)));
        model.width=w;model.height=h-top-68;model.dockBottom=h-top;
        const auto main=MonitorFromPoint({0,0},MONITOR_DEFAULTTOPRIMARY);
        MONITORINFO info{sizeof(info)};
        if (!GetMonitorInfoW(main,&info)) check(E_FAIL);
        model.displays={main};
        model.stageDisplays={{main,1,L"主屏"}};
        cover={info.rcMonitor,8,90,160,std::vector<Pixel>(160*90,0xff143767)};
        host=CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP|WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE,
            L"STATIC",L"",WS_POPUP,0,0,1,1,nullptr,nullptr,nullptr,nullptr);
        if (!host) check(E_FAIL);
        model.stageMode=model.showZones=model.systemHidden=true;
        GetLocalTime(&model.calendarDate);
        for (int i=0;i<3;++i) {
            auto key=std::to_wstring(i+1);
            icons[i]=sample::AppIcon(i);
            sample::Miniature(pictures[i].dc,{0,0,600,360},i,false);
            auto handle=CreateWindowExW(WS_EX_LAYERED|WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE|WS_EX_TRANSPARENT,
                L"STATIC",L"",WS_POPUP,stage.left,stage.top,stage.right-stage.left,stage.bottom-stage.top,
                nullptr,nullptr,nullptr,nullptr);
            if (!handle || !SetLayeredWindowAttributes(handle,0,0,LWA_ALPHA)) check(E_FAIL);
            ShowWindow(handle,SW_SHOWNOACTIVATE);
            model.windows.push_back({handle,GetCurrentProcessId(),key,key,L"C:\\Demo\\"+key+L".exe",
                                      icons[i],false,false,model.displays.front()});
            TrayItem item;
            item.icon=icons[i];item.canInvoke=true;
            model.trayItems.push_back(std::move(item));
        }
        if (overview) {
            // 第四个窗口与第一个窗口同属一个应用，但拥有自己的预览与标题。
            auto second=model.windows.front();
            second.handle=CreateWindowExW(WS_EX_TOOLWINDOW,L"STATIC",L"",WS_POPUP,0,0,1,1,nullptr,nullptr,nullptr,nullptr);
            if (!second.handle) check(E_FAIL);
            model.windows.push_back(second);
            constexpr const wchar_t* titles[]{L"数据看板 · 本月趋势",L"备忘录 · 设计清单",L"照片 · 海岸日落",L"数据看板 · 年度汇总"};
            for (int i=0;i<4;++i) {
                auto& window=model.windows[i];
                window.title=titles[i];
                auto dc=pictures[i].dc;
                sample::Miniature(dc,{0,26,600,360},i,false);
                RECT header{0,0,600,26};
                SetDCBrushColor(dc,RGB(246,247,250));
                FillRect(dc,&header,static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
                SetBkMode(dc,TRANSPARENT);
                SetTextColor(dc,RGB(46,63,90));
                const auto face=SelectObject(dc,fonts.Get(13,true,false,false));
                DrawTextW(dc,window.title.c_str(),-1,&header,DT_CENTER|DT_VCENTER|DT_SINGLELINE);
                DrawIconEx(dc,9,5,window.icon,16,16,0,nullptr,DI_NORMAL);
                for (int j=0;j<3;++j) {
                    RECT hit{496+j*34,0,530+j*34,26};
                    DrawTextW(dc,j==0?L"—":j==1?L"□":L"×",-1,&hit,DT_CENTER|DT_VCENTER|DT_SINGLELINE);
                }
                SelectObject(dc,face);
            }
            mission.Backdrop({0,0,w,h},&palette.bands.front(),true);
            present(0,false);
        } else {
            focus(lead);
            arrange(false);
        }
        dock=model.Dock();
        dockMotion.SetBase(dock,w);
    }
    ~Example() {
        strip.transition.Stop();
        strip.Clear();
        if (host) DestroyWindow(host);
        for (const auto& window:model.windows) DestroyWindow(window.handle);
        for (auto image:icons) DestroyIcon(image);
        if (logo) DestroyIcon(logo);
    }
    void present(int next,bool minimized) {
        lead=next;
        auto list=model.windows;
        for (int i=0;i<int(list.size());++i) {
            list[i].isActive=i==next;
            list[i].isMinimized=i!=next;
            list[i].stageParked=i!=next && !(minimized && i==1);
        }
        model.SetWindows(std::move(list));
        rail=model.Rail(true,model.displays.front(),model.height);
        bar=model.MenuBar();
        dock=model.Dock();
        dockMotion.SetBase(dock,w);
    }

    void shrink(double progress) {
        const auto button=std::ranges::find(dock.buttons,Action::RestoreWindow,&Button::action);
        if (button==dock.buttons.end()) check(E_UNEXPECTED);
        auto target=button->icon.pixels(96);
        OffsetRect(&target,dock.bounds.x,dock.bounds.y+top);
        // 与合成器相同的分段采样、渐隐和轮廓。这里只把示例画面贴进每一段。
        const auto pose=Genie::Sample(stage,target,{0,0,600,360},progress,30);
        const auto clip=CreatePolygonRgn(pose.outline.data(),pose.points,WINDING);
        const int saved=SaveDC(frame.dc);
        ExtSelectClipRgn(frame.dc,clip,RGN_AND);
        DeleteObject(clip);
        for (int i=0;i<pose.count;++i) {
            const auto& band=pose.strips[i];
            const auto a=band.source,b=band.destination;
            AlphaBlend(frame.dc,b.left,b.top,b.right-b.left,b.bottom-b.top,
                pictures[1].dc,a.left,a.top,a.right-a.left,a.bottom-a.top,{AC_SRC_OVER,0,band.opacity,0});
        }
        RestoreDC(frame.dc,saved);
    }

    void drawMission(int tick) {
        if (tick==350 || tick==585) present(1,false);
        if (tick==422) present(-1,true);
        const bool overview=(tick>=62 && tick<350) || (tick>=512 && tick<585);
        const auto atTime=[](int i){return Clock::time_point{}+std::chrono::nanoseconds(1000000000LL*i/fps);};
        auto button=std::ranges::find(dock.buttons,Action::Mission,&Button::action);
        if (button==dock.buttons.end()) check(E_UNEXPECTED);
        const auto at=center(button->box.pixels(96));
        const POINT entry{at.x+dock.bounds.x,at.y+dock.bounds.y+top},minimize{stage.left+513,stage.top+13};
        const auto all=MissionLayout::Arrange(w,h,96,std::array<SIZE,4>{{{600,360},{600,360},{600,360},{600,360}}});
        const auto current=MissionLayout::Arrange(w,h,96,std::array<SIZE,2>{{{600,360},{600,360}}});
        const auto middle=[](Box box){return center(box.pixels(96));};
        const auto note=middle(all.slots[1].image);
        struct Stop {int tick;POINT at;};
        const Stop path[]={{0,{704,438}},{48,entry},{74,entry},{116,middle(all.slots[0].image)},
            {154,middle(all.current)},{171,middle(all.current)},{208,middle(current.slots[1].image)},
            {254,middle(all.all)},{280,middle(all.all)},{330,note},{364,note},{409,minimize},{444,minimize},
            {501,entry},{531,entry},{575,note},{600,note}};
        POINT p=path[0].at;
        for (size_t i=1;i<std::size(path);++i) if (tick<=path[i].tick) {
            const auto a=path[i-1],b=path[i];
            const auto u=double(tick-a.tick)/(b.tick-a.tick),t=u*u*(3.-2.*u);
            p={std::lround(std::lerp(a.at.x,b.at.x,t)),std::lround(std::lerp(a.at.y,b.at.y,t))};
            break;
        }
        if (overview) {
            mission.scope=tick>=161 && tick<260?MissionScope::Current:MissionScope::All;
            mission.hasCurrent=lead>=0;
            const auto list=MissionLayout::Members(model.windows,mission.scope,
                lead>=0?&model.windows[lead]:nullptr,model.displays.front(),model.displays.front());
            mission.layout=mission.scope==MissionScope::All?all:current;
            if (list.size()!=mission.layout.slots.size()) check(E_UNEXPECTED);
            mission.cards.clear();
            for (int i:list) mission.cards.push_back({&model.windows[i],true});
            mission.hot=mission.layout.Hit(p);
            mission.selected=mission.hot>=0?mission.hot:0;
            const Motion spread{{},MissionLayout::duration,0.,1.};
            const double progress=spread.Value(atTime(tick-(tick>=512?512:62)));
            mission.moving=progress<1.;
            mission.Draw(frame.dc,fonts);
            for (int i=int(list.size())-1;i>=0;--i) {
                const bool iconic=model.windows[list[i]].isMinimized;
                const auto rect=mission.layout.slots[i].Position(iconic?RECT{}:stage,h,progress);
                drawWindow(list[i],rect,iconic?BYTE(std::lround(255*progress)):255);
            }
        } else {
            BitBlt(frame.dc,0,0,w,h,wallpaper.dc,0,0,SRCCOPY);
            drawWindow(lead,stage);
            const POINT origin{rail.bounds.x,rail.bounds.y+top};
            for (const auto& b:rail.buttons) {
                auto r=PreviewArea(b.box).pixels(96);
                OffsetRect(&r,origin.x,origin.y);
                drawWindow(b.index,r);
            }
            strip.DrawTo(frame.dc,origin,rail,model,96,{},palette);
            if (p.y>=511) dockMotion.Aim(p.x,true,atTime(tick));
            else dockMotion.Leave(true,atTime(tick));
            dockMotion.Tick(dock,atTime(tick));
            if (!glass.DrawTo(frame.dc,{dock.bounds.x,dock.bounds.y+top},96,model,dock,{},palette)) check(E_FAIL);
            panel(View::MenuBar,bar);
            const auto progress=(tick-422)*1000./(fps*Genie::duration);
            if (progress>=0. && progress<1.) shrink(progress);
        }
        pointer(p);
        GdiFlush();
    }
    void draw(int i) {
        const auto at=position(i);
        const auto now=Clock::time_point{}+std::chrono::nanoseconds(1000000000LL*i/fps);
        const bool dragging=i>=120 && i<164;
        if (dragging) {
            if (i==120) {
                if (!reorder.Begin(model,dock,2,now)) check(E_FAIL);
                dockMotion.Clear();
            }
            reorder.Aim({at.x,at.y-top},true,now);
            reorder.Tick(now);
        } else {
            if (i==164) {
                if (!reorder.Drop().pin || !model.MoveDockItem(reorder.Slot(),reorder.Drop())) check(E_FAIL);
                dock=model.Dock();
                dockMotion.SetBase(dock,w);
            }
            if (at.y>=511) dockMotion.Aim(at.x,true,now);
            else dockMotion.Leave(true,now);
            dockMotion.Tick(dock,now);
        }
        if (i==206) switchAt(i,rail.buttons.at(0).index);
        if (i==258) switchAt(i,rail.buttons.at(1).index);
        for (auto [frameNumber,app]:std::array<std::pair<int,int>,6>{{
            {288,0},{295,1},{302,2},{309,0},{316,2},{324,1}}})
            if (i==frameNumber) switchAt(i,app,true);
        if (i==511) switchAt(i,-1);
        if (i==558) switchAt(i,rail.buttons.at(0).index);
        BitBlt(frame.dc,0,0,w,h,wallpaper.dc,0,0,SRCCOPY);
        drawMotion(i,at);
        const auto& shown=dragging?reorder.Preview():dock;
        if (!glass.DrawTo(frame.dc,{shown.bounds.x,shown.bounds.y+top},96,model,shown,{},palette))
            check(E_FAIL);
        if (dragging && !ghost.DrawTo(frame.dc,reorder.Lift(at,top,96),96,model.DockIcon(reorder.Slot()),int(reorder.Drop().pin),palette))
            check(E_FAIL);
        panel(View::MenuBar,bar,bar.Hit(at.x,at.y));
        if (i>=369 && i<411) flyout(View::Control,model.Control(),i-369,at);
        if (i>=411 && i<476) flyout(View::Calendar,CalendarPanel(model),i-411,at);
        pointer(at);
        GdiFlush();
    }
};

void generate(const wchar_t* file,bool overview) {
    if (std::filesystem::exists(file)) throw std::runtime_error("输出文件已存在");
    Example example(overview);
    Movie movie(file);
    for (int i=0;i<frames;++i) {
        if (overview) example.drawMission(i);
        else example.draw(i);
        movie.append(i,example.frame.pixels);
    }
    check(movie.writer->Finalize());
}
} // namespace

int wmain(int argc,wchar_t** argv) {
    if (argc<2 || argc>3) return 2;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    const auto previous=GetThreadDesktop(GetCurrentThreadId());
    HDESK temporary{};
    const bool overview=argc==3 && std::wstring_view(argv[2])==L"--mission";
    if (argc==2 || overview) {
        const auto name=L"Lume.Demo."+std::to_wstring(GetCurrentProcessId());
        temporary=CreateDesktopW(name.c_str(),nullptr,nullptr,0,GENERIC_ALL,nullptr);
        if (!temporary || !SetThreadDesktop(temporary)) return 6;
    }
    if (FAILED(CoInitializeEx(nullptr,COINIT_MULTITHREADED))) return 3;
    if (FAILED(MFStartup(MF_VERSION))) return 4;
    ULONG_PTR token{};
    Gdiplus::GdiplusStartupInput startup;
    if (Gdiplus::GdiplusStartup(&token,&startup,nullptr)!=Gdiplus::Ok) return 5;
    int result=0;
    try {
        if (argc==2 || overview) generate(argv[1],overview);
        const bool inspect=argc==3 && std::wstring_view(argv[2])==L"--inspect";
        if (argc==3 && !overview && !inspect && std::wstring_view(argv[2])!=L"--verify") throw std::runtime_error("参数无效");
        verify(argv[1],inspect);
    } catch (const std::exception& err) {std::fprintf(stderr,"%s\n",err.what());result=1;}
    Gdiplus::GdiplusShutdown(token);
    MFShutdown();
    CoUninitialize();
    if (temporary) {SetThreadDesktop(previous);CloseDesktop(temporary);}
    return result;
}
