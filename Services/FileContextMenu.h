#pragma once
#include <windows.h>
#include <string>

namespace lume {

enum class FileMenuResult {
    Unavailable, // 未能显示菜单，可回退到应用菜单。
    Canceled,    // 用户取消或宿主关闭，不应再次弹出。
    Rename,      // 系统把重命名交给宿主，在图标原位编辑名称。
    Invoked,     // 已将选择的命令交给系统。
    Failed       // 选择后文件已失效或系统未能执行命令。
};

// 由已初始化单线程单元的宿主窗口线程同步调用。坐标为屏幕物理像素。
FileMenuResult ShowFileContextMenu(HWND owner,const std::wstring& path,POINT screen) noexcept;

} // namespace lume
