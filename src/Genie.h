#pragma once
#include "Motion.h"

namespace lume {

// 手动最小化到程序坞。只使用桌面合成器保留的源窗口画面，不采集桌面像素。
class Genie final {
public:
    static constexpr int duration=352;
    static constexpr int maxStrips=64;
    struct Strip {
        RECT source{},destination{};
        BYTE opacity{};
    };
    struct Frame {
        std::array<Strip,maxStrips> strips{};
        // 两段横条之间再取一个曲线点，轮廓与画面使用同一个变形函数。
        std::array<POINT,4*maxStrips+2> outline{};
        int count{},points{};
        BYTE opacity{};
    };
    // 起点、落点和输出为屏幕物理像素，来源矩形为窗口缩略图内部坐标。
    static Frame Sample(RECT from,RECT target,RECT source,double progress,int strips=maxStrips);

    Genie()=default;
    Genie(const Genie&)=delete;
    Genie& operator=(const Genie&)=delete;
    ~Genie() {Stop();}
    bool Start(HWND source,DWORD pid,RECT frame,RECT target,bool enabled);
    bool Tick(Clock::time_point now);
    void Stop();
    bool Active() const {return host_!=nullptr;}
    HWND Source() const {return source_;}
    bool SetLanding(RECT target);

private:
    HWND host_{},source_{};
    DWORD pid_{},thread_{};
    RECT frame_{},crop_{},bounds_{},targetScreen_{};
    RECT landing_{},prior_{};
    double changedAt_{},phase_{};
    Clock::time_point start_{};
    std::array<HTHUMBNAIL,maxStrips> thumbs_{};
    int registered_{},limit_{},shown_{};
    bool Valid() const;
    RECT Landing(double t) const;
    bool Draw(double t);
};

} // namespace lume
