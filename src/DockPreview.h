#pragma once
#include "Paint.h"
#include <dwmapi.h>

namespace lume {
// 鼠标稳定悬停时才有一扇预览。位置或对象变化后立即释放系统缩略图。
class DockPreview {
public:
    DockPreview()=default;
    ~DockPreview() {Hide();}
    DockPreview(const DockPreview&)=delete;
    DockPreview& operator=(const DockPreview&)=delete;
    bool Show(HWND owner,const WindowItem&,POINT anchor,RECT work,int dpi,bool dark,FontCache&);
    void Hide();
    HWND Window() const {return host_;}
private:
    HWND host_{};
    HTHUMBNAIL thumbnail_{};
    HFONT font_{};
    RECT caption_{};
    std::wstring title_;
    bool dark_{};
    static LRESULT CALLBACK Procedure(HWND,UINT,WPARAM,LPARAM);
};
} // namespace lume
