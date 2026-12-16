#pragma once
#include "Model.h"

namespace lume {

// 与窗口截图无关的调度中心布局。坐标均相对于当前显示器上的预览窗口，单位为物理像素。
struct MissionLayout {
    static constexpr int duration=226;
    enum HitTarget : int { Empty=-1, All=-2, Current=-3, Close=-4, Previous=-5, Next=-6 };
    struct Slot {
        Box image,label;
        int row{};
        bool Contains(POINT p) const;
        RECT Position(RECT from,int screenHeight,double progress) const;
    };
    int width{},height{},dpi{},page{},pages{},capacity{},first{};
    Box all,current,close,previous,next,pageNumber;
    std::vector<Slot> slots;
    static MissionLayout Arrange(int width,int height,int dpi,std::span<const SIZE> sizes,int page=0);
    // 只接收当前虚拟桌面的快照。应用筛选与程序坞、台前调度的分组规则相同。
    static std::vector<int> Members(std::span<const WindowItem> items,MissionScope scope,
                                    const WindowItem* front,HMONITOR monitor,HMONITOR primary);
    int Hit(POINT client) const;
    int Neighbor(int from,UINT key) const;
};

} // namespace lume
