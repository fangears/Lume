#pragma once

#include "WindowService.h"

namespace lume {

enum class DockTask { Open,NewWindow,PrivateWindow };
struct DockTarget {
    std::wstring path, appId, name;

    // 生成、校验和比较只用内存。包应用依靠系统身份跨版本匹配，可执行路径可空。
    static DockTarget From(const WindowItem& item);
    bool Valid() const;
    bool Matches(const WindowItem& item) const;
    bool Same(const DockTarget& other) const;

    // 可在后台线程取图标。返回的独立句柄由调用方释放，找不到资源时返回空。
    HICON LoadIcon() const;
    const wchar_t* Argument(DockTask task) const;
    bool Launch(HWND owner,DockTask task=DockTask::Open) const;
    bool CanOpenDocuments() const;
    bool OpenDocument(HWND owner,const std::wstring& document) const;
private:
    bool Activate(HWND owner,const wchar_t* argument,const std::wstring* document) const;
};

} // namespace lume
