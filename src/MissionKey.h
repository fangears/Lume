#pragma once
#include <windows.h>
#include <array>
#include <string>

namespace lume {

enum class MissionScope { All, Current };

struct MissionKey {
    UINT modifiers{},key{};
    bool operator==(const MissionKey&) const=default;

    bool Valid() const {
        if (!key) return !modifiers; // 空绑定表示仅保留图标入口。
        if ((modifiers&~UINT(MOD_CONTROL|MOD_SHIFT|MOD_ALT)) || key==VK_F12) return false;
        if (modifiers==MOD_ALT && key==VK_F4) return false; // 保留关闭窗口的按键。
        if (key>=VK_F1 && key<=VK_F24) return true;
        if (!(modifiers&(MOD_CONTROL|MOD_ALT))) return false;
        return (key>='A' && key<='Z') || (key>='0' && key<='9') ||
               (key>=VK_NUMPAD0 && key<=VK_DIVIDE) || (key>=VK_PRIOR && key<=VK_DOWN) ||
               (key>=VK_OEM_1 && key<=VK_OEM_3) || (key>=VK_OEM_4 && key<=VK_OEM_7) ||
               key==VK_SPACE || key==VK_INSERT;
    }
    bool Reserved() const {
        return modifiers==(MOD_CONTROL|MOD_ALT) && (key=='D' || key=='W');
    }
    std::wstring Label() const;
    // 单条设置独立校验。遇到不完整或未知的组合不覆盖默认值。
    bool Parse(const wchar_t* text);
};
inline constexpr std::array<MissionKey,2> defaultMissionKeys{{
    {MOD_CONTROL|MOD_ALT,VK_UP},{MOD_CONTROL|MOD_ALT,VK_DOWN}
}};

} // namespace lume
