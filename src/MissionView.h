#pragma once
#include "MissionLayout.h"
#include "Paint.h"
#include "Services/GlassSource.h"

namespace lume {

// 预览由桌面合成器直接叠加在顶层窗口上。这里只绘制壁纸、轮廓和可点击的标题。
struct MissionView {
    struct Card {
        const WindowItem* item{};
        bool live{};
    };
    MissionLayout layout;
    MissionScope scope{};
    std::vector<Card> cards;
    int hot{MissionLayout::Empty},selected{-1};
    bool hasCurrent{},moving{};
    void Backdrop(RECT screen,const GlassBand* image,bool transparent);
    void Paint(HDC dc,FontCache& fonts,RECT dirty) const;
    void Draw(HDC dc,FontCache& fonts) const;
private:
    std::vector<std::uint32_t> background_;
    int stride_{},rows_{};
};

} // namespace lume
