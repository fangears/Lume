#include "SnapLayout.h"
#include <dwmapi.h>
#include <algorithm>
#include <bit>

namespace lume::snap {

std::optional<Pane> Read(HWND window,bool includeFloating) {
    if (!window || !IsWindowVisible(window) || IsIconic(window) || IsZoomed(window)) return {};
    // Windows 10 1903 之前没有此入口。未贴靠和不支持查询需要分开处理。
    using Query=BOOL (WINAPI*)(HWND);
    static const auto query=std::bit_cast<Query>(GetProcAddress(GetModuleHandleW(L"user32.dll"),"IsWindowArranged"));
    const bool arranged=query && query(window);
    if (query && !arranged && !includeFloating) return {};
    const auto style=GetWindowLongPtrW(window,GWL_STYLE);
    const auto extra=GetWindowLongPtrW(window,GWL_EXSTYLE);
    if (!(style&WS_MINIMIZEBOX) || (style&(WS_CHILD|WS_DISABLED)) ||
        (extra&(WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE|WS_EX_DLGMODALFRAME)) || GetWindow(window,GW_OWNER))
        return {};
    RECT frame{};
    if (FAILED(DwmGetWindowAttribute(window,DWMWA_EXTENDED_FRAME_BOUNDS,&frame,sizeof(frame))) &&
        !GetWindowRect(window,&frame)) return {};
    if (IsRectEmpty(&frame)) return {};
    return Pane{window,frame,arranged,!query};
}

namespace {
using Distance=long long;
Distance length(LONG start,LONG end) {return Distance(end)-start;}

struct Layout {
    RECT work;
    int gap,overlap;

    bool Fits(const Pane& pane) const {
        const auto& r=pane.frame;
        if (!pane.window || (!pane.arranged && !pane.legacy) ||
            length(r.left,r.right)<=gap*2 || length(r.top,r.bottom)<=gap*2) return false;
        const Distance sides[]{length(work.left,r.left),length(work.top,r.top),
                               length(r.right,work.right),length(r.bottom,work.bottom)};
        int edges=0;
        for (auto d:sides) {
            if (d < -gap) return false;
            if (d<=gap) ++edges;
        }
        // 三列两行的中列只贴上边或下边，仍须与另一扇贴靠窗口共边。
        // 不支持查询的系统还会检查整个布局是否填满工作区。
        return edges>=1 && edges<4;
    }

    bool Overlaps(RECT a,RECT b) const {
        return length(std::max(a.left,b.left),std::min(a.right,b.right))>overlap &&
               length(std::max(a.top,b.top),std::min(a.bottom,b.bottom))>overlap;
    }

    bool Adjacent(RECT a,RECT b) const {
        // 必须真正共边。不能仅因两个对角窗口的圆角或边框碰到就合并。
        const auto x=length(std::max(a.left,b.left),std::min(a.right,b.right));
        const auto y=length(std::max(a.top,b.top),std::min(a.bottom,b.bottom));
        return (x>=-gap && x<=overlap && y*2>=std::min(length(a.top,a.bottom),length(b.top,b.bottom))) ||
               (y>=-gap && y<=overlap && x*2>=std::min(length(a.left,a.right),length(b.left,b.right)));
    }

    // 老系统缺少系统贴靠证据。沿所有窗口的左右边界切列，逐列检查是否铺满，
    // 不能只比较总面积，否则边框重叠会掩盖尚未填充的空位。
    bool Filled(std::span<const Pane> group) const {
        std::vector<LONG> columns{work.left,work.right};
        std::vector<RECT> rows;
        for (const auto& p:group) {
            rows.push_back(p.frame);
            columns.push_back(std::max(work.left,p.frame.left));
            columns.push_back(std::min(work.right,p.frame.right));
        }
        std::ranges::sort(columns);
        std::ranges::sort(rows,{},&RECT::top);
        for (size_t i=1;i<columns.size();++i) {
            const auto left=columns[i-1],right=columns[i];
            if (length(left,right)<=gap) continue;
            auto bottom=work.top;
            for (const auto& r:rows) {
                if (r.left>left || r.right<right) continue;
                if (length(bottom,r.top)>gap) return false;
                bottom=std::max(bottom,r.bottom);
            }
            if (length(bottom,work.bottom)>gap) return false;
        }
        return true;
    }
};
} // namespace

bool Complete(std::span<const Pane> panes,RECT work,int dpi) {
    if (panes.empty() || IsRectEmpty(&work) || dpi<=0) return false;
    const Layout layout{work,std::max(1,MulDiv(8,dpi,96)),std::max(1,MulDiv(3,dpi,96))};
    return layout.Filled(panes);
}

std::vector<Pane> Group(std::span<const Pane> candidates,HWND lead,RECT work,int dpi) {
    if (!lead || candidates.size()<2 || IsRectEmpty(&work) || dpi<=0) return {};
    const auto active=std::ranges::find(candidates,lead,&Pane::window);
    if (active==candidates.end()) return {};
    const Layout layout{work,std::max(1,MulDiv(8,dpi,96)),std::max(1,MulDiv(3,dpi,96))};
    if (!layout.Fits(*active)) return {};

    // 优先保留目标窗，其余重叠窗按前后顺序只取最上层，避免带出下层的旧布局。
    std::vector<Pane> tiles;
    for (const auto& p:candidates) {
        if (!layout.Fits(p) || (p.window!=lead && layout.Overlaps(p.frame,active->frame))) continue;
        if (std::ranges::any_of(tiles,[&](const Pane& t) {
            return t.window==p.window || layout.Overlaps(t.frame,p.frame);
        })) continue;
        tiles.push_back(p);
    }
    if (tiles.size()<2) return {};

    // 未填满时只取从目标窗沿共边可达的部分。按原始顺序返回，保留前后台关系。
    const auto start=std::ranges::find(tiles,lead,&Pane::window)-tiles.begin();
    std::vector<size_t> queue{static_cast<size_t>(start)};
    std::vector<bool> linked(tiles.size());
    linked[start]=true;
    for (size_t i=0;i<queue.size();++i) {
        for (size_t j=0;j<tiles.size();++j) {
            if (!linked[j] && layout.Adjacent(tiles[queue[i]].frame,tiles[j].frame)) {
                linked[j]=true;
                queue.push_back(j);
            }
        }
    }
    if (queue.size()<2) return {};
    std::vector<Pane> result;
    for (size_t i=0;i<tiles.size();++i)
        if (linked[i]) result.push_back(tiles[i]);
    if (std::ranges::any_of(result,&Pane::legacy) && !layout.Filled(result)) return {};
    return result;
}

} // namespace lume::snap
