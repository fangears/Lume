#pragma once
#include <windows.h>
#include <shellscalingapi.h>
#include <bit>
#include <climits>

namespace lume::dpi {
namespace detail {

// 早期系统缺少部分按屏缩放接口。只查已载入的系统模块，避免程序和保护进程
// 在进入主函数之前因缺少导入而终止。每个入口只解析一次。
template<class Function>
Function UserFunction(const char* name) {
    const auto module=GetModuleHandleW(L"user32.dll");
    return module?std::bit_cast<Function>(GetProcAddress(module,name)):nullptr;
}

inline int SystemScale() {
    const auto dc=GetDC(nullptr);
    if (!dc) return 96;
    const int scale=GetDeviceCaps(dc,LOGPIXELSX);
    ReleaseDC(nullptr,dc);
    return scale>0?scale:96;
}

} // namespace detail

inline UINT WINAPI Window(HWND window) {
    static const auto get=detail::UserFunction<decltype(&::GetDpiForWindow)>("GetDpiForWindow");
    if (get) return get(window);
    if (!IsWindow(window)) return 0;
    const auto screen=MonitorFromWindow(window,MONITOR_DEFAULTTONEAREST);
    UINT x{},y{};
    if (screen && SUCCEEDED(GetDpiForMonitor(screen,MDT_EFFECTIVE_DPI,&x,&y)) && x) return x;
    return static_cast<UINT>(detail::SystemScale());
}

inline BOOL WINAPI Adjust(LPRECT area,DWORD style,BOOL menu,DWORD extended,UINT scale) {
    static const auto adjust=detail::UserFunction<decltype(&::AdjustWindowRectExForDpi)>("AdjustWindowRectExForDpi");
    if (adjust) return adjust(area,style,menu,extended,scale);
    if (!area || !scale || scale>INT_MAX) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    // 客户区已经换算到目标屏的物理像素，只缩放旧接口返回的标题栏和边框。
    RECT frame{};
    if (!AdjustWindowRectEx(&frame,style,menu,extended)) return FALSE;
    const auto system=detail::SystemScale();
    const auto pixels=[&](LONG delta){return MulDiv(delta,static_cast<int>(scale),system);};
    area->left+=pixels(frame.left);
    area->top+=pixels(frame.top);
    area->right+=pixels(frame.right);
    area->bottom+=pixels(frame.bottom);
    return TRUE;
}

inline DPI_AWARENESS_CONTEXT WINAPI Thread(DPI_AWARENESS_CONTEXT context) {
    static const auto set=detail::UserFunction<decltype(&::SetThreadDpiAwarenessContext)>("SetThreadDpiAwarenessContext");
    if (!set) {
        SetLastError(ERROR_CALL_NOT_IMPLEMENTED);
        return nullptr;
    }
    auto previous=set(context);
    if (!previous && context==DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2)
        previous=set(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE);
    return previous;
}

inline BOOL WINAPI Dialog(HWND window,DIALOG_DPI_CHANGE_BEHAVIORS mask,DIALOG_DPI_CHANGE_BEHAVIORS values) {
    static const auto set=detail::UserFunction<decltype(&::SetDialogDpiChangeBehavior)>("SetDialogDpiChangeBehavior");
    if (set) return set(window,mask,values);
    SetLastError(ERROR_CALL_NOT_IMPLEMENTED);
    return FALSE;
}

} // namespace lume::dpi
