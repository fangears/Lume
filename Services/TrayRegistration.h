#pragma once
#include <windows.h>
#include <string_view>

namespace lume {
enum class TrayGesture:unsigned;

// 只在用户操作已核实的图标、系统按钮缺少该手势时使用。这里不保存应用定义的消息号。
struct TrayRegistration {
    HWND window{};
    DWORD process{};
    UINT number{};
    GUID guid{};
    bool operator==(const TrayRegistration&) const=default;
    bool Available() const {return window && process;}
    void FindOwner(std::wstring_view path);
    bool Dispatch(TrayGesture gesture,POINT point) const;
};
} // namespace lume
