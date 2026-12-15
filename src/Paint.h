#pragma once
#include "Model.h"
#include <map>

namespace lume {
struct NativeImage {
    int w{},h{};
    bool darkGlyph{};
    std::vector<unsigned char> pixels;
    explicit NativeImage(HICON source);
};
struct FontCache {
    std::map<HICON,NativeImage> icons;
    std::map<int, HFONT> fonts;
    HFONT Get(int height, bool bold, bool symbol, bool digits);
    ~FontCache();
};

struct PointerState {
    int hot{-1}, pressed{-1};
    bool drop{},rail{};
};
int Radius(View view, const Layout& layout);
void PaintContent(HDC dc, int dpi, View view, const Model& model, const Layout& layout,
                  PointerState pointer, HICON logo, FontCache& fonts);
void Paint(HWND hwnd, int dpi, View view, const Model& model, const Layout& layout,
           PointerState pointer, HICON logo, FontCache& fonts);
} // namespace lume
