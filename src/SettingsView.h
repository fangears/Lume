#pragma once
#include "DockGlass.h"

namespace lume {

// 设置页仅在打开时构造。绘制与命中共用逻辑坐标，任何选项都从主模型取得实时值。
struct SettingsView {
    enum class Page { Dock,Stage,Zones };
    enum class Option {
        Navigate, Screens, Desktops, Magnify, SystemBar, Stage, StageMotion, DesktopTap, Position, Reserve,
        Zones, Appearance, Counts, Manage, NewZone
    };
    struct Row {
        Box area;
        Option option{};
        int index{};
        std::wstring name,detail;
        bool checked{},enabled{true};
        StageSide side{};
        bool operator==(const Row&) const=default;
    };
    struct Group {Box area;std::wstring title;};
    Page page{Page::Dock};
    std::vector<Row> rows;
    std::vector<Group> groups;
    Box hero;
    int width{},height{},sidebar{},scroll{},limit{},wheel{},hot{-1},pressed{-1},focus{-1};
    int thumbOffset{-1};
    bool tracking{},keyboard{},dark{};
    void Navigate(Page target) {
        page=target;
        focus=static_cast<int>(target);
        scroll=wheel=0;
    }
    void Arrange(const Model&,int w,int h);
    int Hit(POINT client) const;
    bool Scroll(int amount);
    Box Scrollbar() const;
    bool Focus(int next);
    void Draw(HDC dc,int dpi,const Model&,HICON logo,FontCache&,DockPalette&,bool railKey);
private:
    int logoSize_{};
    std::unique_ptr<HICON__,decltype(&DestroyIcon)> logo_{nullptr,DestroyIcon};
};
} // namespace lume
