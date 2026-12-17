#pragma once
#include "DockGlass.h"
#include "Motion.h"
#include <memory>
#include <span>
#include <type_traits>

namespace lume {

// 每块屏幕都有独立的预览源、展开进度和滚动位置。
// 系统负责合成应用客户区。透明的附属窗口绘制边线、阴影、应用图标和滚动提示。
class StageView final:private PixelSurface {
public:
    bool open{},pinned{true};
    int offset{};
    Motion slide;
    Transition transition;
    ~StageView();
    void Clear();
    void Sync(HWND hwnd,const Layout& layout,const Model& model,int dpi,PointerState pointer,DockPalette& palette,POINT destination={},bool animate=false);
    void Repaint(PointerState pointer,DockPalette& palette);
    void Place(HWND hwnd,POINT at,int skip);
    void Tick(HWND host,Clock::time_point now);
    void Advance(HWND host,Clock::time_point now);
    // 预览与运动中的窗口共享同一份可见度，交接期间保持原来的布局和缩略图注册。
    void Handoff(HWND outgoing={},BYTE departure=0,HWND incoming={},BYTE arrival=0);
    void Handoff(const Transition::Blend&);
    void AlignCards();
    bool Moving() const {return flow_.duration!=0;}
    int Hit(POINT client) const;
    // 命中返回布局按钮下标，切换目标则按实际点中的成员在最新窗口快照中定位。
    int Target(POINT client,const Model& model) const;
    unsigned Count() const;
    RECT Origin(HWND source) const;
    RECT LaunchPoint(HWND source,RECT fallback) const {
        if (visible_ && !collapsed_ && Visibility(source)>36) return Origin(source);
        return fallback;
    }
    HWND Overlay() const { return overlay_; }
    // 离屏示例与真实界面使用相同的合成和角标布局。
    void DrawTo(HDC target,POINT at,const Layout& layout,const Model& model,int dpi,PointerState pointer,DockPalette& palette);
    bool CopyOverlay(HDC target) {return canvas_ && CopyTo(target,position_);}
    BYTE Visibility(HWND source) const {
        for (const auto& card:cards_) for (const auto& pane:card.Panes())
            if (pane.source==source) return Opacity(card);
        return 0;
    }
private:
    friend struct StageViewTest;
    struct Unregister {
        void operator()(HTHUMBNAIL thumb) const {DwmUnregisterThumbnail(thumb);}
    };
    using Thumbnail=std::unique_ptr<std::remove_pointer_t<HTHUMBNAIL>,Unregister>;
    struct Pane {
        HWND source{};
        DWORD pid{},thread{};
        bool Valid() const;
        HICON icon{};
        bool explorer{},wasIconic{};
        std::array<int,4> bounds{};
        RECT frame{},badge{};
        Thumbnail thumb;
        struct Strip { Thumbnail thumb; RECT from{},to{}; };
        std::vector<Strip> edges;
        RECT middle{},crop{},whole{};
        void Round(HWND host,int radius,bool moving);
        void Present(int shift,BYTE alpha);
    };
    struct Card {
        // 普通窗口各自独立，分屏组共享一套运动和命中区域。
        Pane single;
        std::vector<Pane> split;
        int buttonIndex{};
        HWND lead{};
        HMONITOR screen{};
        GUID desktop{};
        unsigned long long group{};
        std::span<Pane> Panes() {return group?std::span(split):std::span(&single,1);}
        std::span<const Pane> Panes() const {return group?std::span(split):std::span(&single,1);}
        Card(const Model& model,const Button& button,int buttonRow);
        bool Unchanged(const Card& next,bool moving) const;
        void Arrange(Box box,int dpi,bool right);
        BYTE Opacity(const Transition::Blend& transfer) const;
        RECT frame{};
        bool active{},simplified{};
        int top{},bottom{},firstShift{},shift{};
        int submittedAlpha{-1},submittedShift{};
        double velocity{},initialVelocity{};
        BYTE firstAlpha{255},alpha{255};
    };
    Transition::Blend transfer_;
    BYTE Opacity(const Card& c) const {return c.Opacity(transfer_);}
    bool Contains(POINT client) const;
    const Card* Pick(POINT client) const;
    Motion flow_;
    std::vector<Pixel> rows_;
    HWND overlay_{},host_{};
    std::vector<Card> cards_;
    struct Hint { Button button; int row; };
    std::vector<Hint> hints_;
    int cardTop_{},cardBottom_{};
    bool hintDark_{},hintTransparent_{};
    int LimitShift(const Card& c,int shift) const;
    int dpi_{96},skip_{-1},overlaySkip_{};
    POINT position_{};
    RECT placed_{};
    bool visible_{},collapsed_{},right_{};
    int lastHot_{-1},lastPress_{-1};
    void Compose(PointerState pointer,DockPalette& palette,bool sample);
    RECT Grip() const;
    void DrawGrip();
    void Build(HWND host,const Layout& layout,const Model& m,int dpi,int newY=0,bool animate=false);
    void Update(Card& card);
    bool Mix(const Transition::Blend& next,bool& shape);
    void MoveRows(HWND host,Clock::time_point now,bool changed,bool shape);
    void Flush(bool shape);
    void PaintRows();
    void Mask(HWND host,int skip);
};

} // namespace lume
