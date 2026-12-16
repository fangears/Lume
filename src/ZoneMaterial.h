#pragma once
#include "Model.h"

namespace lume {
struct DockPalette;

// 桌面分区和程序坞遵循同一套系统透明设置。用户指定的普通样式始终不透明。
struct ZoneMaterial {
    ZoneMaterial(ZoneStyle style,const DockPalette* palette);
    bool frosted{},dark{};
    BYTE Opacity() const {return frosted?242:255;}
    void Draw(HDC dc,int dpi,const Layout& layout,POINT origin,bool drop) const;
private:
    const DockPalette* palette_{};
};
} // namespace lume
