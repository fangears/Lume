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

Image Decode(IWICImagingFactory* factory, const std::wstring& path) {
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

    // 缩放器紧接解码器，让支持原生缩小解码的格式直接产生小图。
    const double factor = std::min(1., 640. / std::max(image.nativeW, image.nativeH));
    image.width = std::max(1u, static_cast<UINT>(std::round(image.nativeW * factor)));
    image.height = std::max(1u, static_cast<UINT>(std::round(image.nativeH * factor)));
    IWICBitmapSource* source = frame.Get();
    ComPtr<IWICBitmapScaler> scaler;
    if (factor < 1.) {
        if (FAILED(factory->CreateBitmapScaler(&scaler)) ||
            FAILED(scaler->Initialize(source, image.width, image.height, WICBitmapInterpolationModeLinear)))
            return {};
        source = scaler.Get();
    }
    ComPtr<IWICFormatConverter> converter;
    if (FAILED(factory->CreateFormatConverter(&converter)) ||
        FAILED(converter->Initialize(source, GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone, nullptr,
                                     0., WICBitmapPaletteTypeCustom))) return {};
    image.pixels.resize(image.width * image.height);
    if (FAILED(converter->CopyPixels(nullptr, image.width * 4, image.width * image.height * 4,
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

GlassBand Sample(const Display& screen, const RECT& desktop, const Image& image,
                 DESKTOP_WALLPAPER_POSITION mode, Pixel background, bool stage=false) {
    const auto& r = screen.area;
    const int span=std::max(r.right-r.left,r.bottom-r.top);
    // 程序坞和桌面分区共用一张主屏低分辨率毛玻璃底图。最宽边的样本数有上限。
    const int step = stage?std::max(1,(span+479)/480):std::max(MulDiv(7,screen.dpi,96),(span+1023)/1024);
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
        const auto py=stage?r.top+(y+.5)*(r.bottom-r.top)/rows:std::max(r.top+.5,first+(y+.5)*step);
        double v=(py-top)/height;
        if (tiled) v -= std::floor(v);
        if (v < 0. || v >= 1.) continue;
        const UINT row = static_cast<UINT>(v * image.height) * image.width;
        for (int x = 0; x < columns; ++x) {
            const auto px=stage?r.left+(x+.5)*(r.right-r.left)/columns:std::min(r.right-.5,r.left+(x+.5)*step);
            double u=(px-left)/width;
            if (tiled) u -= std::floor(u);
            if (u < 0. || u >= 1.) continue;
            pixels[y * columns + x] = Composite(image.pixels[row + static_cast<UINT>(u * image.width)], background);
        }
    }
    // 过渡底图使用壁纸本身的采样，防止边界附近出现模糊的矩形接缝。
    if (stage) return {r,step,rows,columns,std::move(pixels)};
    return GlassSource::Blur(r, step, rows, columns, std::move(pixels));
}
} // namespace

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
    if (!image.pixels.empty()) stage->push_back(Sample(primary,desktop,image,mode,background,true));
    // 仅自动收窗模式需要转场底图。共享壁纸直接复用小图，分屏壁纸逐张释放解码缓存。
    std::vector<RECT> others;
    EnumDisplayMonitors(nullptr,nullptr,[](HMONITOR,HDC,LPRECT rect,LPARAM value)->BOOL {
        try {
            reinterpret_cast<std::vector<RECT>*>(value)->push_back(*rect);
            return TRUE;
        } catch (...) {
            return FALSE;
        }
    },reinterpret_cast<LPARAM>(&others));
    for (const auto& rect:others) {
        if (IsRectEmpty(&rect) || EqualRect(&rect,&primary.area)) continue;
        Display side;
        side.area=rect;
        auto style=mode;
        auto tint=color;
        if (!primary.shared) ReadSettings(side,style,tint);
        if (!factory && !side.path.empty())
            CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory));
        Image other;
        const bool shared=primary.shared || side.path==primary.path;
        if (!shared) other=Decode(factory.Get(),side.path);
        const auto& input=shared?image:other;
        const Pixel sideBg = 0xff000000u | (GetRValue(tint) << 16) | (GetGValue(tint) << 8) | GetBValue(tint);
        if (!input.pixels.empty()) stage->push_back(Sample(side,desktop,input,style,sideBg,true));
    }
    return result;
}

} // namespace lume
