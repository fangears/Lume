#pragma once
#include "DockArt.h"
#include "DockPreview.h"
#include "Paint.h"
#include "Services/GlassSource.h"

namespace lume {

struct DockPalette {
    DockArt art;
    std::vector<GlassBand> bands;
    unsigned revision{1};
    bool transparent{true},dark{};
    bool ReadSettings();
    void Replace(std::vector<GlassBand> next) {
        bands=std::move(next);
        ++revision;
    }
};

// 程序坞和缩略图角标采用同一套预乘透明绘图缓冲区。
class PixelSurface {
protected:
    PixelSurface()=default;
    PixelSurface(const PixelSurface&)=delete;
    PixelSurface& operator=(const PixelSurface&)=delete;
    ~PixelSurface();
    HDC dc_{};
    HBITMAP bitmap_{};
    HGDIOBJ previous_{};
    Pixel* canvas_{};
    int stride_{},capacity_{},w_{},h_{};
    std::vector<unsigned> weights_;
    bool Buffer(int width,int height,int dpi,SIZE reserve={0,112});
    // 源图不含阴影的主体，坐标和边长均为 1/64 物理像素。
    struct Face {
        int x{},y{},side{};
        bool operator==(const Face&) const=default;
    };
    void Stamp(const DockTile& tile,Face face,bool pressed);
    bool Submit(HWND window,POINT origin,const RECT* dirty=nullptr);
    int left_{},right_{};
    bool CopyTo(HDC target,POINT origin);
    void Reset();
};

class DockGlass final:private PixelSurface {
public:
    bool Present(HWND window, POINT origin,int dpi,const Model&,const Layout&,PointerState,DockPalette&,int footer=0,
                 const DockThumbnails* previews=nullptr);
    bool DrawTo(HDC target,POINT origin,int dpi,const Model&,const Layout&,PointerState,DockPalette&);
    bool PresentStatus(HWND window,RECT bounds,int dpi,const Model&,const Layout&,PointerState,
                       HICON logo,FontCache&,const DockPalette&,const RECT* dirty=nullptr);
    bool DrawStatusTo(HDC target,POINT screen,int dpi,const Model&,const Layout&,PointerState,
                      HICON logo,FontCache&,const DockPalette&);
    size_t BufferBytes() const;
    int PreviewAlertAt(POINT client) const;
private:
    friend struct PreviewSample;
    friend struct PanelTest;
    struct Glyph {
        Box hit;
        Face icon;
        DockThumbnails::Tile preview;
        Action action{};
        HICON image{};
        int divider{-1};
        bool down{},active{},mark{},alert{};
        bool operator==(const Glyph&) const=default;
    };
    std::vector<Glyph> previousGlyphs_,glyphs_;
    int plateX_{},plateY_{},plateW_{},plateH_{},scale_{};
    int dragLine_{-1};
    unsigned generation_{};
    DockStyle style_{DockStyle::Frosted};
    bool bright_{},submitted_{},edgeToEdge_{};
    HWND lastWindow_{};
    POINT lastAt_{};
    std::vector<Pixel> plate_;
    bool Prepare(RECT plate,int dpi,const DockPalette& palette,DockStyle style,bool edgeToEdge=false);
    bool ComposeStatus(RECT bounds,int dpi,const Model&,const Layout&,PointerState,HICON,FontCache&,
                       const DockPalette&,const RECT* dirty);
    void RestorePlate(RECT plate);
    void DrawPreview(const Glyph& g,int dpi);
    void DrawAlert(const Glyph& g,int dpi);
    bool Compose(POINT origin,int dpi,const Model&,const Layout&,PointerState,DockPalette&,bool full,int footer=0,
                 const DockThumbnails* previews=nullptr);
};

// 拖动浮标仅在超过拖动阈值后创建，移动时只更新位置。
class DockGhost final:private PixelSurface {
public:
    ~DockGhost();
    void Move(POINT cursor,int dpi,HICON icon,int badge,DockPalette&);
    bool DrawTo(HDC target,POINT cursor,int dpi,HICON icon,int badge,DockPalette&);
private:
    HWND window_{};
    int badge_{-9};
    bool Compose(int dpi,HICON icon,int badge,DockPalette&);
    static POINT Origin(POINT cursor,int dpi);
};
} // namespace lume
