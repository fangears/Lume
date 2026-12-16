#pragma once

#ifndef STRICT
#define STRICT 1
#endif
#include <windows.h>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace lume {

struct DesktopItem {
    std::wstring path, name, category;
    std::shared_ptr<HICON__> icon;
    std::uint64_t modified{},created{},size{};
};

class DesktopService {
public:
    DesktopService();
    explicit DesktopService(std::vector<std::wstring> roots);
    ~DesktopService();

    // 在已初始化单线程单元的后台线程上串行读取。图标可由界面保留。
    // 只导出整理清单时跳过图标，避免访问快捷方式目标或加载外壳扩展。
    // 需要接管或保存布局时必须核实完整性，任一目录读取失败均放弃本次结果。
    std::vector<DesktopItem> Snapshot(bool readIcons=true,bool* complete=nullptr);
    void ReleaseIcons();
    static std::vector<DesktopItem> RecentDownloads(std::wstring folder={});
    // 目录变化时投递消息，调用方合并通知后再读取。传空窗口停止监听。
    void Watch(HWND hwnd, UINT message);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace lume
