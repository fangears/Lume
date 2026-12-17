#pragma once
#include "Paint.h"
#include "Services/BrowserTabs.h"
#include <dwmapi.h>
#include <type_traits>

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
    friend struct PreviewSample;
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

inline constexpr UINT previewPicked=WM_APP+27;
// 窗口卡片与系统缩略图一一对应。标签页由用户主动展开，不会替换同应用的其他窗口。
class DockPreview {
public:
    DockPreview()=default;
    ~DockPreview() {Hide();}
    DockPreview(const DockPreview&)=delete;
    DockPreview& operator=(const DockPreview&)=delete;
    bool Show(HWND owner,const Model&,int index,POINT anchor,RECT work,int dpi,bool dark,FontCache&);
    void Refresh(const Model&);
    bool Valid() const;
    void SetTabs(UINT_PTR token,tabs::List);
    bool Pick(UINT_PTR token,WindowIdentity&,tabs::Key&);
    bool Contains(POINT screen) const;
    UINT_PTR Token() const {return host_?token_:0;}
    WindowIdentity Source() const {return source_;}
    bool Scroll(int delta);
    void Hide();
    HWND Window() const {return host_;}
    size_t Count() const {return visible_.size();}
private:
    friend struct PanelTest;
    friend struct PreviewSample;
    using Thumbnail=std::unique_ptr<std::remove_pointer_t<HTHUMBNAIL>,decltype(&DwmUnregisterThumbnail)>;
    struct Cell {
        RECT area,picture,label;
        int index;
        Thumbnail thumb{nullptr,DwmUnregisterThumbnail};
    };
    struct Row {RECT area;int index;};
    HWND host_{},owner_{};
    WindowIdentity source_;
    UINT_PTR token_{};
    POINT anchor_{};
    RECT work_{},back_{},forward_{},bounds_{},toggle_{};
    std::vector<WindowItem> windows_;
    std::vector<Cell> visible_;
    std::vector<tabs::Tab> tabs_;
    std::vector<Row> rows_;
    int dpi_{},sourceIndex_{},perPage_{1},page_{},hot_{-1},pressed_{-1},pending_{-1},wheel_{};
    int tabCenter_{},tabHeight_{};
    HFONT font_{};
    bool dark_{},inTabs_{};
    int Total() const {return int(inTabs_?tabs_.size():windows_.size());}
    int Selected() const;
    int Cached() const;
    void Hover(int index);
    bool Collect(const Model&,int index);
    void TabButton();
    bool Arrange(bool locate);
    int Present();
    void Paint(HWND window);
    void Draw(HDC dc,RECT area) const;
    int Hit(POINT) const;
    int Px(int n) const {return MulDiv(n,dpi_,96);}
    static LRESULT CALLBACK Procedure(HWND,UINT,WPARAM,LPARAM);
};
} // namespace lume
