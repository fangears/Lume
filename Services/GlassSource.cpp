#include "GlassSource.h"

#include <shellscalingapi.h>
#include <shlobj.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <algorithm>
#include <cmath>
#include <memory>
#include <string>

#pragma comment(lib, "windowscodecs.lib")
#pragma comment(lib, "shcore.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "uuid.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "user32.lib")

namespace lume {
namespace {
using Microsoft::WRL::ComPtr;
using Pixel = std::uint32_t;
using Text = std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)>;

// 横向和纵向分别使用滑动求和，边界重复最邻近的颜色，避免出现暗框。
template<int Radius>
void BoxPass(const Pixel* input, Pixel* output, int length, int lines, int step, int stride) {
    constexpr int count = 2 * Radius + 1;
    for (int line = 0; line < lines; ++line) {
        const auto source = input + line * stride;
        auto dest = output + line * stride;
        int red = 0, green = 0, blue = 0;
        auto add = [&](int index, int sign) {
            const Pixel color = source[std::clamp(index, 0, length - 1) * step];
            red += sign * static_cast<int>((color >> 16) & 255);
            green += sign * static_cast<int>((color >> 8) & 255);
            blue += sign * static_cast<int>(color & 255);
        };
        for (int i = -Radius; i <= Radius; ++i) add(i, 1);
        for (int i = 0; i < length; ++i) {
            dest[i * step] = 0xff000000u | ((red + Radius) / count << 16) |
                             ((green + Radius) / count << 8) | ((blue + Radius) / count);
            add(i - Radius, -1);
            add(i + Radius + 1, 1);
        }
    }
}

struct Display {
    RECT area{};
    int dpi{96};
    std::wstring path;
    bool shared{};
};

BOOL CALLBACK IncludeMonitor(HMONITOR, HDC, LPRECT bounds, LPARAM context) {
    auto desktop = reinterpret_cast<RECT*>(context);
    UnionRect(desktop, desktop, bounds);
    return TRUE;
}

std::wstring Wallpaper(IDesktopWallpaper* desktop, LPCWSTR id) {
    PWSTR raw{};
    const auto hr = desktop->GetWallpaper(id, &raw);
    Text file(raw, CoTaskMemFree);
    return hr == S_OK && file ? file.get() : L"";
}

void ReadSettings(Display& primary, DESKTOP_WALLPAPER_POSITION& mode, COLORREF& color) {
    ComPtr<IDesktopWallpaper> desktop;
    if (FAILED(CoCreateInstance(CLSID_DesktopWallpaper, nullptr, CLSCTX_INPROC_SERVER | CLSCTX_LOCAL_SERVER,
                                IID_PPV_ARGS(&desktop)))) {
        wchar_t path[MAX_PATH]{};
        if (GetSystemMetrics(SM_CMONITORS) == 1 && SystemParametersInfoW(SPI_GETDESKWALLPAPER, MAX_PATH, path, 0)) {
            primary.path = path;
            primary.shared = true;
        }
        return;
    }
    desktop->GetPosition(&mode);
    desktop->GetBackgroundColor(&color);
    primary.path = Wallpaper(desktop.Get(), nullptr);
    if (!primary.path.empty()) {
        primary.shared = true;
        return;
    }
    UINT count{};
    desktop->GetMonitorDevicePathCount(&count);
    for (UINT i = 0; i < count; ++i) {
        PWSTR raw{};
        const auto hr = desktop->GetMonitorDevicePathAt(i, &raw);
        Text id(raw, CoTaskMemFree);
        RECT area{};
        if (FAILED(hr) || !id || desktop->GetMonitorRECT(id.get(), &area) != S_OK) continue;
        if (EqualRect(&area, &primary.area)) {
            primary.path = Wallpaper(desktop.Get(), id.get());
            primary.shared = count == 1 && !primary.path.empty();
            return;
        }
    }
}

std::wstring WallpaperCache() {
    PWSTR raw{};
    const auto hr = SHGetKnownFolderPath(FOLDERID_RoamingAppData, KF_FLAG_DONT_VERIFY, nullptr, &raw);
    Text dir(raw, CoTaskMemFree);
    if (FAILED(hr) || !dir) return {};
    return std::wstring(dir.get()) + L"\\Microsoft\\Windows\\Themes\\TranscodedWallpaper";
}

// 不访问网络共享、映射驱动器和云端占位文件。也不沿中间目录的重解析点跳转。
bool LocalFile(const std::wstring& path) {
    if (path.size() < 4 || path[1] != L':' || path[2] != L'\\' ||
        path.find_first_of(L":/", 2) != path.npos) return false;
    const auto type = GetDriveTypeW(path.substr(0, 3).c_str());
    if (type != DRIVE_FIXED && type != DRIVE_REMOVABLE && type != DRIVE_RAMDISK) return false;
    constexpr DWORD skip = FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_OFFLINE |
                           FILE_ATTRIBUTE_RECALL_ON_OPEN | FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS;
    for (size_t from = 3;;) {
        const size_t end = path.find(L'\\', from);
        const auto part = path.substr(from, end - from);
        if (part.empty() || part == L"." || part == L"..") return false;
        const DWORD attr = GetFileAttributesW(path.substr(0, end).c_str());
        if (attr == INVALID_FILE_ATTRIBUTES || (attr & skip)) return false;
        if (end == path.npos) return !(attr & FILE_ATTRIBUTE_DIRECTORY);
        from = end + 1;
    }
}

struct Image {
    UINT nativeW{}, nativeH{}, width{}, height{};
    std::vector<Pixel> pixels;
};

Image Decode(IWICImagingFactory* factory, const std::wstring& path, UINT maxExtent = 640, bool highQuality = false) {
    if (!factory || !LocalFile(path)) return {};
    HANDLE raw = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                             nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (raw == INVALID_HANDLE_VALUE) return {};
    std::unique_ptr<void, decltype(&CloseHandle)> file(raw, CloseHandle);
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    Image image;
    if (FAILED(factory->CreateDecoderFromFileHandle(reinterpret_cast<ULONG_PTR>(raw), &GUID_VendorMicrosoft,
                WICDecodeMetadataCacheOnDemand, &decoder)) || FAILED(decoder->GetFrame(0, &frame)) ||
        FAILED(frame->GetSize(&image.nativeW, &image.nativeH)) || !image.nativeW || !image.nativeH ||
        image.nativeW > 16384 || image.nativeH > 16384 ||
        static_cast<std::uint64_t>(image.nativeW) * image.nativeH > 100000000ull) return {};

    // 毛玻璃走 640px 低清快速解码；台前转场按目标屏原生分辨率上限（如 1920~4096）高质量缩放或 1:1 解码。
    const UINT limit = std::clamp(maxExtent, 64u, 4096u);
    const double factor = std::min(1., static_cast<double>(limit) / std::max(image.nativeW, image.nativeH));
    image.width = std::max(1u, static_cast<UINT>(std::round(image.nativeW * factor)));
    image.height = std::max(1u, static_cast<UINT>(std::round(image.nativeH * factor)));
    IWICBitmapSource* source = frame.Get();
    ComPtr<IWICBitmapScaler> scaler;
    if (factor < 1.) {
        const auto interp = highQuality ? WICBitmapInterpolationModeFant : WICBitmapInterpolationModeLinear;
        if (FAILED(factory->CreateBitmapScaler(&scaler)) ||
            FAILED(scaler->Initialize(source, image.width, image.height, interp)))
            return {};
        source = scaler.Get();
    }
    ComPtr<IWICFormatConverter> converter;
    if (FAILED(factory->CreateFormatConverter(&converter)) ||
        FAILED(converter->Initialize(source, GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone, nullptr,
                                     0., WICBitmapPaletteTypeCustom))) return {};
    image.pixels.resize(static_cast<size_t>(image.width) * image.height);
    if (FAILED(converter->CopyPixels(nullptr, image.width * 4, static_cast<UINT>(image.pixels.size() * 4),
                                     reinterpret_cast<BYTE*>(image.pixels.data())))) return {};
    return image;
}

Pixel Composite(Pixel image, Pixel background) {
    const UINT alpha = image >> 24;
    if (alpha == 255) return image;
    auto channel = [&](int shift) {
        const auto value = ((image >> shift) & 255) * alpha + ((background >> shift) & 255) * (255 - alpha);
        return ((value + 127) / 255) << shift;
    };
    return 0xff000000u | channel(16) | channel(8) | channel(0);
}

Pixel Bilinear(const Pixel* pixels, UINT width, UINT height, double u, double v, bool tiled) {
    const double sx = u * width - 0.5;
    const double sy = v * height - 0.5;
    const int x0 = static_cast<int>(std::floor(sx));
    const int y0 = static_cast<int>(std::floor(sy));
    const double fx = sx - x0;
    const double fy = sy - y0;
    auto wrap = [](int index, int size) {
        const int r = index % size;
        return r < 0 ? r + size : r;
    };
    const int w = static_cast<int>(width), h = static_cast<int>(height);
    const int cx0 = tiled ? wrap(x0, w) : std::clamp(x0, 0, w - 1);
    const int cx1 = tiled ? wrap(x0 + 1, w) : std::clamp(x0 + 1, 0, w - 1);
    const int cy0 = tiled ? wrap(y0, h) : std::clamp(y0, 0, h - 1);
    const int cy1 = tiled ? wrap(y0 + 1, h) : std::clamp(y0 + 1, 0, h - 1);
    const Pixel p00 = pixels[static_cast<size_t>(cy0) * width + cx0];
    if (cx0 == cx1 && cy0 == cy1) return p00;
    const Pixel p10 = pixels[static_cast<size_t>(cy0) * width + cx1];
    const Pixel p01 = pixels[static_cast<size_t>(cy1) * width + cx0];
    const Pixel p11 = pixels[static_cast<size_t>(cy1) * width + cx1];
    if (p00 == p10 && p00 == p01 && p00 == p11) return p00;
    const double w00 = (1. - fx) * (1. - fy);
    const double w10 = fx * (1. - fy);
    const double w01 = (1. - fx) * fy;
    const double w11 = fx * fy;
    auto blend = [&](int shift) -> Pixel {
        const double val = ((p00 >> shift) & 255) * w00 + ((p10 >> shift) & 255) * w10 +
                           ((p01 >> shift) & 255) * w01 + ((p11 >> shift) & 255) * w11;
        return static_cast<Pixel>(std::clamp(static_cast<int>(std::lround(val)), 0, 255)) << shift;
    };
    return blend(24) | blend(16) | blend(8) | blend(0);
}

GlassBand Sample(const Display& screen, const RECT& desktop, const Image& image,
                 DESKTOP_WALLPAPER_POSITION mode, Pixel background) {
    const auto& r = screen.area;
    const int span=std::max(r.right-r.left,r.bottom-r.top);
    // 程序坞和桌面分区共用一张主屏低分辨率毛玻璃底图。最宽边的样本数有上限。
    const int step = std::max(MulDiv(7,screen.dpi,96),(span+1023)/1024);
    const int columns = (r.right - r.left + step - 1) / step;
    const int rows = (r.bottom - r.top + step - 1) / step;
    std::vector<Pixel> pixels(static_cast<size_t>(rows) * columns, background);
    if (image.pixels.empty()) return {r, step, rows, columns, std::move(pixels)};

    const auto& area = mode == DWPOS_SPAN ? desktop : r;
    const double w = area.right - area.left, h = area.bottom - area.top;
    const double sx = w / image.nativeW, sy = h / image.nativeH;
    double width = image.nativeW, height = image.nativeH;
    if (mode == DWPOS_STRETCH) { width = w; height = h; }
    if (mode == DWPOS_FILL || mode == DWPOS_FIT || mode == DWPOS_SPAN) {
        const double factor = mode == DWPOS_FIT ? std::min(sx, sy) : std::max(sx, sy);
        width *= factor;
        height *= factor;
    }
    const bool tiled = mode == DWPOS_TILE;
    const double left = tiled ? 0. : area.left + (w - width) * .5;
    const double top = tiled ? 0. : area.top + (h - height) * .5;
    const double first = r.bottom - rows * step;
    for (int y = 0; y < rows; ++y) {
        const auto py=std::max(r.top+.5,first+(y+.5)*step);
        double v=(py-top)/height;
        if (tiled) v -= std::floor(v);
        if (v < 0. || v >= 1.) continue;
        const UINT row = static_cast<UINT>(v * image.height) * image.width;
        for (int x = 0; x < columns; ++x) {
            const auto px=std::min(r.right-.5,r.left+(x+.5)*step);
            double u=(px-left)/width;
            if (tiled) u -= std::floor(u);
            if (u < 0. || u >= 1.) continue;
            pixels[y * columns + x] = Composite(image.pixels[row + static_cast<UINT>(u * image.width)], background);
        }
    }
    return GlassSource::Blur(r, step, rows, columns, std::move(pixels));
}
GlassBand CaptureDesktopWallpaper(RECT monitor) {
    const LONG w = monitor.right - monitor.left;
    const LONG h = monitor.bottom - monitor.top;
    if (w <= 0 || h <= 0 || w > 4096 || h > 4096 ||
        static_cast<std::uint64_t>(w) * static_cast<std::uint64_t>(h) > 36000000ull) return {};
    HDC dc = CreateCompatibleDC(nullptr);
    if (!dc) return {};
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HBITMAP bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!bmp || !bits) {
        if (bmp) DeleteObject(bmp);
        DeleteDC(dc);
        return {};
    }
    const size_t count = static_cast<size_t>(w) * static_cast<size_t>(h);
    auto* raw = static_cast<Pixel*>(bits);
    // 预填哨兵高字节 0x01：PaintDesktop 实际绘制后会覆写高字节为 0x00（或 0xFF），
    // 即便纯黑壁纸也能准确判断是否绘制成功，且不捕获任何应用窗口或桌面图标。
    std::fill_n(raw, count, 0x01000000u);
    HGDIOBJ old = SelectObject(dc, bmp);
    SetWindowOrgEx(dc, monitor.left, monitor.top, nullptr);
    IntersectClipRect(dc, monitor.left, monitor.top, monitor.right, monitor.bottom);
    const BOOL painted = PaintDesktop(dc);
    GdiFlush();
    const bool ok = painted != FALSE && (raw[0] >> 24) != 1 && (raw[count / 2] >> 24) != 1 &&
                    (raw[count - 1] >> 24) != 1;
    std::vector<Pixel> pixels;
    if (ok) {
        pixels.resize(count);
        for (size_t i = 0; i < count; ++i) pixels[i] = raw[i] | 0xff000000u;
    }
    SelectObject(dc, old);
    DeleteObject(bmp);
    DeleteDC(dc);
    if (!ok) return {};
    return {monitor, 1, static_cast<int>(h), static_cast<int>(w), std::move(pixels)};
}

} // namespace

GlassBand GlassSource::SampleStage(RECT monitor, RECT desktop, UINT nativeW, UINT nativeH,
                                   UINT imageW, UINT imageH, const std::uint32_t* imagePixels,
                                   int positionMode, std::uint32_t background) {
    const LONG mw = monitor.right - monitor.left;
    const LONG mh = monitor.bottom - monitor.top;
    if (mw <= 0 || mh <= 0) return {};
    const Pixel bg = 0xff000000u | (background & 0x00ffffffu);
    const int span = static_cast<int>(std::max(mw, mh));
    // 常规 1080p/2K/4K 屏均严格保持 step == 1（1:1 原生像素），仅超 4096 宽/高时温和降采样。
    const int step = std::max(1, (span + 4095) / 4096);
    const int columns = static_cast<int>((mw + step - 1) / step);
    const int rows = static_cast<int>((mh + step - 1) / step);
    if (!imagePixels || !nativeW || !nativeH || !imageW || !imageH) {
        return {monitor, step, rows, columns, std::vector<Pixel>(static_cast<size_t>(rows) * columns, bg)};
    }
    std::vector<Pixel> pixels(static_cast<size_t>(rows) * columns, bg);
    const auto mode = static_cast<DESKTOP_WALLPAPER_POSITION>(positionMode);
    const RECT& area = (mode == DWPOS_SPAN && !IsRectEmpty(&desktop)) ? desktop : monitor;
    const double w = static_cast<double>(area.right - area.left);
    const double h = static_cast<double>(area.bottom - area.top);
    const double sx = w / nativeW, sy = h / nativeH;
    double width = nativeW, height = nativeH;
    if (mode == DWPOS_STRETCH) { width = w; height = h; }
    else if (mode == DWPOS_FILL || mode == DWPOS_FIT || mode == DWPOS_SPAN) {
        const double factor = mode == DWPOS_FIT ? std::min(sx, sy) : std::max(sx, sy);
        width *= factor;
        height *= factor;
    }
    const bool tiled = mode == DWPOS_TILE;
    const double left = tiled ? 0. : area.left + (w - width) * .5;
    const double top = tiled ? 0. : area.top + (h - height) * .5;
    const double stepX = static_cast<double>(mw) / columns;
    const double stepY = static_cast<double>(mh) / rows;
    for (int y = 0; y < rows; ++y) {
        const double py = monitor.top + (y + 0.5) * stepY;
        double v = (py - top) / height;
        if (tiled) v -= std::floor(v);
        if (v < 0. || v >= 1.) continue;
        Pixel* outRow = pixels.data() + static_cast<size_t>(y) * columns;
        for (int x = 0; x < columns; ++x) {
            const double px = monitor.left + (x + 0.5) * stepX;
            double u = (px - left) / width;
            if (tiled) u -= std::floor(u);
            if (u < 0. || u >= 1.) continue;
            outRow[x] = Composite(Bilinear(imagePixels, imageW, imageH, u, v, tiled), bg);
        }
    }
    return {monitor, step, rows, columns, std::move(pixels)};
}

GlassBand GlassSource::Blur(RECT monitor, int step, int rows, int columns, std::vector<Pixel> samples) {
    if (step <= 0 || rows <= 0 || columns <= 0 || samples.size() != static_cast<size_t>(rows) * columns ||
        samples.size() > INT_MAX - 4u) return {};
    std::vector<Pixel> work(samples.size());
    // 三次盒式模糊，核宽 5、5、7 格。格距为 7 时等效标准差约 20 个逻辑像素。
    for (int pass = 0; pass < 2; ++pass) {
        BoxPass<2>(samples.data(), work.data(), columns, rows, 1, columns);
        BoxPass<2>(work.data(), samples.data(), rows, columns, columns, 1);
    }
    BoxPass<3>(samples.data(), work.data(), columns, rows, 1, columns);
    BoxPass<3>(work.data(), samples.data(), rows, columns, columns, 1);
    return {monitor, step, rows, columns, std::move(samples)};
}

std::vector<GlassBand> GlassSource::Load(std::vector<GlassBand>* stage) {
    if (stage) stage->clear();
    const auto handle = MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO info{};
    info.cbSize = sizeof(info);
    if (!handle || !GetMonitorInfoW(handle, &info) || IsRectEmpty(&info.rcMonitor)) return {};
    Display primary;
    primary.area = info.rcMonitor;
    UINT x{}, y{};
    if (SUCCEEDED(GetDpiForMonitor(handle, MDT_EFFECTIVE_DPI, &x, &y)) && x)
        primary.dpi = static_cast<int>(x);
    DESKTOP_WALLPAPER_POSITION mode = DWPOS_FILL;
    COLORREF color = GetSysColor(COLOR_DESKTOP);
    ReadSettings(primary, mode, color);
    const Pixel background = 0xff000000u | (GetRValue(color) << 16) | (GetGValue(color) << 8) | GetBValue(color);
    // 跨屏铺展时取完整虚拟桌面边界，程序坞始终只采样主屏。
    RECT desktop = primary.area;
    if (mode == DWPOS_SPAN)
        EnumDisplayMonitors(nullptr, nullptr, IncludeMonitor, reinterpret_cast<LPARAM>(&desktop));
    Image image;
    ComPtr<IWICImagingFactory> factory;
    if (!primary.path.empty()) {
        CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory));
        image = Decode(factory.Get(), primary.path);
        if (image.pixels.empty() && primary.shared) {
            const auto cache = WallpaperCache();
            if (cache != primary.path) image = Decode(factory.Get(), cache);
        }
    }
    std::vector<GlassBand> result;
    result.push_back(Sample(primary, desktop, image, mode, background));
    if (!stage) return result;
    // 仅台前调度动效开启时构建原生 1:1 转场底图，与毛玻璃低分辨率采样完全解耦。
    // 优先使用系统 PaintDesktop 按各屏物理坐标直接绘制真实壁纸（零尺寸/零位置偏差，兼容 Spotlight/混合缩放/虚拟桌面）；
    // 若系统未能绘制（如超 4096 边长或无桌面会话），再回退到 WIC 原生分辨率采样。
    std::vector<RECT> monitors;
    EnumDisplayMonitors(nullptr,nullptr,[](HMONITOR,HDC,LPRECT rect,LPARAM value)->BOOL {
        try {
            reinterpret_cast<std::vector<RECT>*>(value)->push_back(*rect);
            return TRUE;
        } catch (...) {
            return FALSE;
        }
    },reinterpret_cast<LPARAM>(&monitors));
    UINT maxSpan = static_cast<UINT>(std::max(primary.area.right - primary.area.left, primary.area.bottom - primary.area.top));
    for (const auto& rect : monitors) {
        if (!IsRectEmpty(&rect))
            maxSpan = std::max(maxSpan, static_cast<UINT>(std::max(rect.right - rect.left, rect.bottom - rect.top)));
    }
    if (mode == DWPOS_SPAN)
        maxSpan = std::max(maxSpan, static_cast<UINT>(std::max(desktop.right - desktop.left, desktop.bottom - desktop.top)));
    const UINT stageExtent = std::clamp(maxSpan, 1920u, 4096u);
    Image primaryStage;
    bool primaryDecoded = false;
    auto ensurePrimaryStage = [&]() -> const Image& {
        if (primaryDecoded) return primaryStage;
        primaryDecoded = true;
        if (!primary.path.empty()) {
            if (!factory) CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory));
            primaryStage = Decode(factory.Get(), primary.path, stageExtent, true);
            if (primaryStage.pixels.empty() && primary.shared) {
                const auto cache = WallpaperCache();
                if (cache != primary.path) primaryStage = Decode(factory.Get(), cache, stageExtent, true);
            }
        }
        return primaryStage;
    };
    auto emitStage = [&](const RECT& area, const Image& img, bool hasPath, DESKTOP_WALLPAPER_POSITION fit, Pixel bg) {
        if (!img.pixels.empty()) {
            stage->push_back(SampleStage(area, desktop, img.nativeW, img.nativeH, img.width, img.height,
                                         img.pixels.data(), static_cast<int>(fit), bg));
        } else if (!hasPath) {
            // 纯色壁纸没有图像文件，用紧凑纯色图块即可无损铺满目标屏幕且零内存开销。
            stage->push_back({area, 1, 16, 16, std::vector<Pixel>(16 * 16, bg)});
        }
    };
    if (auto exact = CaptureDesktopWallpaper(primary.area); !exact.pixels.empty()) {
        stage->push_back(std::move(exact));
    } else {
        emitStage(primary.area, ensurePrimaryStage(), !primary.path.empty(), mode, background);
    }
    for (const auto& rect : monitors) {
        if (IsRectEmpty(&rect) || EqualRect(&rect, &primary.area)) continue;
        if (auto exact = CaptureDesktopWallpaper(rect); !exact.pixels.empty()) {
            stage->push_back(std::move(exact));
            continue;
        }
        Display side;
        side.area = rect;
        auto style = mode;
        auto tint = color;
        if (!primary.shared) ReadSettings(side, style, tint);
        else side.path = primary.path;
        if (!factory && !side.path.empty())
            CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory));
        Image otherStage;
        const bool shared = primary.shared || side.path == primary.path;
        if (!shared && !side.path.empty()) {
            const UINT sideSpan = std::clamp(static_cast<UINT>(std::max(rect.right - rect.left, rect.bottom - rect.top)), 1920u, 4096u);
            otherStage = Decode(factory.Get(), side.path, style == DWPOS_SPAN ? stageExtent : sideSpan, true);
        }
        const auto& input = shared ? ensurePrimaryStage() : otherStage;
        const Pixel sideBg = 0xff000000u | (GetRValue(tint) << 16) | (GetGValue(tint) << 8) | GetBValue(tint);
        emitStage(side.area, input, !side.path.empty(), style, sideBg);
    }
    return result;
}

} // namespace lume
