#pragma once
#include <windows.h>
#include <atomic>
#include <string>

namespace lume {
struct DesktopItem;

// 仅对桌面清单中重新核对过的项目改名。新名称不能改变目录，也不能覆盖已有文件。
const wchar_t* RenameListedFile(const DesktopItem& item,const std::wstring& name,std::wstring& result);

// 在允许输入法的独立输入线程调用。标签是原文件名占用的屏幕物理像素区域。
// 返回改名后的完整路径。取消、未改动或失败时返回空串。
std::wstring RenameZoneFile(HWND owner,const std::wstring& path,RECT screenLabel,int dpi);
std::wstring RenameZoneFile(HWND owner,const std::wstring& path,RECT screenLabel,int dpi,
                            const std::atomic_bool& canceled,std::atomic<HWND>* dialog=nullptr);

} // namespace lume
