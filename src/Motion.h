#pragma once
#include <windows.h>
#include <dwmapi.h>
#include <chrono>
#include <cmath>
#include <algorithm>
#include <array>

namespace lume {
struct GlassBand;
using Clock=std::chrono::steady_clock;
struct Motion {
    Clock::time_point began{};
    int duration{};
    double start{},end{};
    void Begin(double a,double b,int milliseconds) {
        start=a; end=b; duration=milliseconds; began=Clock::now();
    }
    double Progress(Clock::time_point now) const {
        if (!duration) return 1.0;
        double elapsed=std::chrono::duration<double,std::milli>(now-began).count();
        return std::clamp(elapsed/duration,0.,1.);
    }
    double Value(Clock::time_point now) const {
        double remaining=1.0-Progress(now);
        return end+(start-end)*remaining*remaining*remaining;
    }
};

struct PanelPose {
    static constexpr int duration=134;
    static constexpr BYTE initial=172,finalAlpha=245;
    LONG lift{};
    BYTE alpha{};
    static PanelPose Sample(double value,int dpi) {
        return {std::lround((1.-value)*MulDiv(7,dpi,96)),
                static_cast<BYTE>(initial+std::lround((finalAlpha-initial)*value))};
    }
};

// 只在切换时存在的系统实时缩略图，不移动或缩放实际应用窗口。
class Transition {
public:
    struct Pose {
        RECT area{}; // 屏幕物理像素，供反向切换时接续上一帧。
        BYTE opacity{};
    };

    // 几何和透明度只依赖时间。实时合成与离屏验证走同一条轨迹。
    struct Path {
        RECT from{},to{};
        POINT arc{};
        BYTE initial{};
        bool resumed{};
        // 上一段结束时四条边的速度，换算成这一段时长内的像素位移。
        std::array<double,4> tangent{};
        Pose Sample(double t,bool entering,bool paired) const;
    };
    // 最多保留三张尚未收完的旧卡片。无需为每帧或每次点击分配队列。
    static constexpr size_t tailCapacity=3;
    struct Blend {
        struct Part {
            HWND source{};
            BYTE opacity{};
            bool operator==(const Part&) const = default;
        };
        std::array<Part,2+tailCapacity> layers{};
        bool operator==(const Blend&) const = default;
        BYTE Opacity(HWND source) const {
            for (const auto& part:layers) if (part.source==source) return part.opacity;
            return 0;
        }
    };
    static constexpr int pairedMs=288;
    static constexpr int collapseMs=236,expandMs=248;
    Transition() = default;
    Transition(const Transition&) = delete;
    Transition& operator=(const Transition&) = delete;
    ~Transition() { Stop(); }
    bool Start(HWND source,RECT origin,bool minimizing);
    // 均为屏幕物理坐标。收起后可传入原窗口边界，任一窗口可为空。
    // shellFloor 为最底层壳窗口（程序坞/顶栏/侧栏），转场宿主将锚定在其下方；
    // coverBottom 为真时在隐藏系统任务栏的底部带延伸同源壁纸遮罩，挡住系统原生最小化飞窗。
    bool Start(HWND outgoing,RECT outgoingCard,HWND incoming,RECT incomingCard,RECT outgoingFrame={},
               const GlassBand* background=nullptr,HWND shellFloor=nullptr,bool coverBottom=false);
    bool Tick(Clock::time_point now);
    void Stop();
    bool Active() const {return host_!=nullptr;}
    bool Backed() const {return curtain_!=nullptr;}
    RECT CoveredArea() const {return covered_;}
    RECT CoveredSource() const {return coveredSource_;}
    static RECT SourceRect(RECT screen,SIZE mapSize,RECT area);
    RECT TargetFrame() const {return in_.to;}
    RECT ClippedOutgoing() const {return out_.drawn;}
    RECT ClippedIncoming() const {return in_.drawn;}
    HWND HostWindow() const {return host_;}
    static BYTE BackgroundOpacity(double t,bool paired);
    Pose Outgoing() const {return out_.shown;}
    Pose Incoming() const {return in_.shown;}
    HWND Arriving() const {return in_.source;}
    HWND Departing() const {return out_.source;}
    Blend Compositing() const;
    Pose Visible(HWND source) const;
    bool SetLanding(HWND source,RECT destination);
    int Duration() const { return motion_.duration; }
private:
    struct Layer:Path {
        HWND source{};
        DWORD pid{},thread{};
        HTHUMBNAIL thumb{};
        Pose shown{};
        RECT clip{},drawn{};
        double phase{},offset{},correctedAt{};
        RECT correction{};
        int duration{};
        bool paired{},entering{};
        void Clear();
        void Draw(Pose next,const RECT& host);
        Pose At(double t) const;
        void Redirect(RECT destination,double t);
        std::array<double,4> Velocity() const;
        void Verify();
    };
    Motion motion_;
    HWND host_{},wallpaper_{},shellFloor_{};
    HTHUMBNAIL curtain_{};
    SIZE mapSize_{};
    RECT screen_{},work_{},covered_{},coveredSource_{};
    bool trackArrival_{},awaitingRestore_{},coverBottom_{};
    std::array<Layer,tailCapacity> tails_{};
    void Cover(const GlassBand&,RECT area);
    bool Enclose(RECT area);
    void AlignArrival(double t);
    void AnchorHost();
    void Uncover();
    RECT bounds_{};
    Layer out_,in_;
    bool paired_{};
};
} // namespace lume
