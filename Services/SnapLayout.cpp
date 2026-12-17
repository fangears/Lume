#include "SnapLayout.h"
#include "Dpi.h"
#include <dwmapi.h>
#include <algorithm>

namespace lume::snap {

std::optional<Pane> Read(HWND window,bool includeFloating) {
    if (!window || !IsWindowVisible(window) || IsIconic(window) || IsZoomed(window)) return {};
    // Windows 10 1903 之前没有此入口。未贴靠和不支持查询需要分开处理。
    using Query=BOOL (WINAPI*)(HWND);
    static const auto query=dpi::detail::UserFunction<Query>("IsWindowArranged");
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
    if (IsRectEmpty(&frame) || IsIconic(window) || IsZoomed(window) || !IsWindowVisible(window)) return {};
    // 还原时最小化标记可能先消失，桌面合成器仍短暂返回最小化占位的边界。
    // 此时跳过这一帧，不能把原组成员当成已拖出分屏的普通窗口。
    static const auto scale=dpi::detail::UserFunction<decltype(&GetDpiForWindow)>("GetDpiForWindow");
    static const auto metric=dpi::detail::UserFunction<decltype(&GetSystemMetricsForDpi)>("GetSystemMetricsForDpi");
    const auto dpi=scale?scale(window):0;
    auto limit=[&](int id) {
        const int system=GetSystemMetrics(id);
        return dpi && metric?std::max(system,metric(id,dpi)):system;
    };
    if (frame.bottom-frame.top<=limit(SM_CYMINIMIZED) && frame.right-frame.left<=limit(SM_CXMINIMIZED))
        return {};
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
            // 只给每道接缝一次容差。若先切列再跳过窄列，另一排的分界线会把
            // 一个真正的空位拆成多段小缝，使未完成的分屏过早结束等待。
            auto r=p.frame;
            if (length(work.left,r.left)<=gap) r.left=work.left;
            r.right=length(r.right,work.right)<=gap?work.right:r.right+gap;
            rows.push_back(r);
            columns.push_back(r.left);
            columns.push_back(r.right);
        }
        std::ranges::sort(columns);
        std::ranges::sort(rows,{},&RECT::top);
        for (size_t i=1;i<columns.size();++i) {
            const auto left=columns[i-1],right=columns[i];
            if (left==right) continue;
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

    // 先按前后顺序筛出互不遮挡的前排，目标窗无论排在哪一位都优先保留。
    const auto start=static_cast<size_t>(active-candidates.begin());
    auto blocked=[&](size_t i,const std::vector<size_t>& selected) {
        const auto& p=candidates[i];
        return std::ranges::any_of(selected,[&](size_t j) {
            return candidates[j].window==p.window || layout.Overlaps(candidates[j].frame,p.frame);
        });
    };
    std::vector<size_t> front{start};
    std::vector<bool> pending(candidates.size());
    for (size_t i=0;i<candidates.size();++i) {
        if (i==start || !layout.Fits(candidates[i])) continue;
        pending[i]=true;
        if (!blocked(i,front)) front.push_back(i);
    }
    if (front.size()<2) return {};

    std::vector<size_t> linked{start};
    auto adjacent=[&](size_t i,size_t j) {
        return layout.Adjacent(candidates[linked[i]].frame,candidates[j].frame);
    };
    for (size_t i=0;i<linked.size();++i) {
        for (auto j:front) {
            if (!pending[j] || !adjacent(i,j)) continue;
            pending[j]=false;
            linked.push_back(j);
        }
    }
    // 不与目标组共边的旧窗不应挡掉后面的互补窗。保留已连通的前排，
    // 再沿共边补入未占位的窗口；同位置已有成员时绝不换成下层窗口。
    if (linked.size()<front.size() && front.size()<candidates.size()) {
        for (size_t i=0;i<linked.size();++i) {
            for (size_t j=0;j<candidates.size();++j) {
                if (!pending[j] || !adjacent(i,j)) continue;
                pending[j]=false;
                if (!blocked(j,linked)) linked.push_back(j);
            }
        }
    }
    if (linked.size()<2) return {};
    std::ranges::sort(linked);
    std::vector<Pane> result;
    result.reserve(linked.size());
    for (auto i:linked) result.push_back(candidates[i]);
    if (std::ranges::any_of(result,&Pane::legacy) && !layout.Filled(result)) return {};
    return result;
}

} // namespace lume::snap
