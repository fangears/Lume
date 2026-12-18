#pragma once
#include "ContextMenu.h"
#include "Paint.h"
#include "Services/TaskbarMenu.h"

namespace lume::menu {
WindowItem TaskItem(const Model&,const Button&);
std::vector<Entry> TaskRows(const Model&,const Button&,const WindowItem&,
                            std::span<const TaskbarDocument> documents={});
bool CloseTask(const WindowItem&);
bool CanEndTask(const WindowItem&);
bool EndTask(HWND owner,const WindowItem&);

// 菜单保留系统的焦点、键盘导航与滚动，只接管图标及行内排版。
struct TaskStyle {
    int dpi;
    bool dark;
    HICON icon;
    FontCache& fonts;
    const std::vector<const Entry*>& commands;
    bool Measure(MEASUREITEMSTRUCT&) const;
    bool Draw(DRAWITEMSTRUCT&) const;
    COLORREF Background() const {return dark?RGB(40,40,43):RGB(249,249,249);}
};
}
