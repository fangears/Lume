#include "MissionKey.h"
#include <cwchar>

namespace lume {

bool MissionKey::Parse(const wchar_t* text) {
    if (!text || wcslen(text)!=4 || wcsspn(text,L"0123456789ABCDEFabcdef")!=4) return false;
    const auto value=wcstoul(text,nullptr,16);
    MissionKey candidate{value>>8,value&255u};
    if (!candidate.Valid() || candidate.Reserved()) return false;
    *this=candidate;
    return true;
}

std::wstring MissionKey::Label() const {
    if (!key) return L"未设置";
    std::wstring name;
    if (modifiers&MOD_CONTROL) name+=L"Ctrl + ";
    if (modifiers&MOD_ALT) name+=L"Alt + ";
    if (modifiers&MOD_SHIFT) name+=L"Shift + ";
    if ((key>='A' && key<='Z') || (key>='0' && key<='9')) return name+wchar_t(key);
    if (key>=VK_F1 && key<=VK_F24) return name+L"F"+std::to_wstring(key-VK_F1+1);
    if (key>=VK_NUMPAD0 && key<=VK_NUMPAD9) return name+L"小键盘 "+std::to_wstring(key-VK_NUMPAD0);
    switch (key) {
    case VK_SPACE: return name+L"空格";
    case VK_LEFT: return name+L"←";
    case VK_UP: return name+L"↑";
    case VK_RIGHT: return name+L"→";
    case VK_DOWN: return name+L"↓";
    case VK_PRIOR: return name+L"上页";
    case VK_NEXT: return name+L"下页";
    case VK_HOME: return name+L"起始";
    case VK_END: return name+L"末尾";
    case VK_INSERT: return name+L"插入";
    case VK_ADD: return name+L"小键盘 +";
    case VK_SUBTRACT: return name+L"小键盘 −";
    case VK_MULTIPLY: return name+L"小键盘 ×";
    case VK_DIVIDE: return name+L"小键盘 ÷";
    case VK_DECIMAL: return name+L"小键盘 .";
    case VK_SEPARATOR: return name+L"小键盘 ,";
    }
    wchar_t label[48]{};
    const auto scan=MapVirtualKeyW(key,MAPVK_VK_TO_VSC);
    if (scan && GetKeyNameTextW(static_cast<LONG>(scan<<16),label,48)) return name+label;
    return name+L"键 "+std::to_wstring(key);
}

} // namespace lume
