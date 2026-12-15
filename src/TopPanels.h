#pragma once
#include "Paint.h"

namespace lume {
Layout ControlPanel(const Model& model);
// 日期按钮的索引为完整年月日，如 20261215，含相邻月份的补位日期。
Layout CalendarPanel(const Model& model);
SYSTEMTIME CalendarShift(SYSTEMTIME date,int months);
void PaintTopPanel(HDC dc,int dpi,View view,const Model& model,const Layout& layout,
                   PointerState pointer,FontCache& fonts);
} // namespace lume
