#pragma once
#include "Model.h"
#include <map>

namespace lume {
struct DockPalette;
struct NativeImage {
    int w{},h{};
    bool darkGlyph{},lightGlyph{};
    std::vector<unsigned char> pixels;
    explicit NativeImage(HICON source);
};
struct FontCache {
    std::map<HICON,NativeImage> icons;
    std::map<int, HFONT> fonts;
    HFONT Get(int height, bool bold, bool symbol, bool digits);
    void ClearFonts();
    ~FontCache();
};

struct PointerState {
    int hot{-1}, pressed{-1};
    bool drop{};
};
int Radius(View view, const Layout& layout);
void PaintTray(HDC dc,int dpi,const Model&,const Layout&,PointerState,FontCache&);
void PaintContent(HDC dc, int dpi, View view, const Model& model, const Layout& layout,
                  PointerState pointer, HICON logo, FontCache& fonts,
                  const DockPalette* palette=nullptr,POINT origin={});
void Paint(HWND hwnd, int dpi, View view, const Model& model, const Layout& layout,
           PointerState pointer, HICON logo, FontCache& fonts,const DockPalette* palette=nullptr);
} // namespace lume
