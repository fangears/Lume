#pragma once
#include "Paint.h"
#include <dwmapi.h>

namespace lume {
class DockArt;
// 可见的最小化窗口共用一个不接收输入的缩略图层，账号角标叠放在缩略图上方。
class DockThumbnails {
public:
    struct Tile {
        Box frame,badge;
        int corner{};
        bool operator==(const Tile&) const=default;
    };
    DockThumbnails();
    ~DockThumbnails();
    DockThumbnails(const DockThumbnails&)=delete;
    DockThumbnails& operator=(const DockThumbnails&)=delete;
    static Tile Fit(Box icon,SIZE source);
    void Sync(HWND owner,POINT origin,int dpi,const Model&,const Layout&,PointerState,DockArt&);
    void Show();
    void Clear();
    Tile Find(HWND source) const;
    HWND Window() const {return host_;}
    HWND Badges() const {return overlay_;}
    size_t Count() const {return cards_.size();}
    unsigned Registrations() const {return registrations_;}
private:
    struct Card {
        WindowIdentity source{};
        HICON icon{};
        HTHUMBNAIL thumb{};
        SIZE size{};
        Tile tile;
        bool used{};
    };
    struct BadgeLayer;
    std::unique_ptr<BadgeLayer> badges_;
    HWND owner_{},host_{},overlay_{};
    Box bounds_;
    std::vector<Card> cards_;
    unsigned registrations_{};
    bool Mask();
};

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
