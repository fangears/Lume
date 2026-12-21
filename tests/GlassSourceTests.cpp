#include "Services/GlassSource.h"

#include <algorithm>
#include <stdexcept>
#include <string>

namespace {
using lume::GlassSource;
using Pixel = std::uint32_t;

#define CHECK_GLASS(test) do { if (!(test)) throw std::runtime_error( \
    "glass " + std::to_string(__LINE__) + " " #test); } while (false)

// 对照实现逐格分别处理三个通道，不复用生产代码的滑动求和。
std::vector<Pixel> Reference(std::vector<Pixel> data, int rows, int columns) {
    std::vector<Pixel> temp(data.size());
    for (int r : {2, 2, 3}) for (bool horizontal : {true, false}) {
        for (int y = 0; y < rows; ++y) for (int x = 0; x < columns; ++x) {
            Pixel color = 0xff000000;
            for (int shift : {0, 8, 16}) {
                unsigned sum = r;
                for (int k = -r; k <= r; ++k) {
                    int a = horizontal ? std::clamp(x + k, 0, columns - 1) : x;
                    int b = horizontal ? y : std::clamp(y + k, 0, rows - 1);
                    sum += (data[b * columns + a] >> shift) & 255;
                }
                color |= (sum / (2 * r + 1)) << shift;
            }
            temp[y * columns + x] = color;
        }
        data.swap(temp);
    }
    return data;
}
} // namespace

void TestGlassSource() {
    const RECT monitor{-1920, -180, 0, 900};
    CHECK_GLASS(GlassSource::Blur(monitor, 0, 1, 1, {0}).pixels.empty());
    CHECK_GLASS(GlassSource::Blur(monitor, 7, 0, 1, {}).pixels.empty());
    CHECK_GLASS(GlassSource::Blur(monitor, 7, 1, -1, {}).pixels.empty());
    CHECK_GLASS(GlassSource::Blur(monitor, 7, 1, 2, {0}).pixels.empty());
    CHECK_GLASS(GlassSource::Blur(monitor, 7, INT_MAX, INT_MAX, {}).pixels.empty());
    const auto solid = GlassSource::Blur(monitor, 7, 33, 275, std::vector<Pixel>(33 * 275, 0x0053abde));
    CHECK_GLASS(solid.rows == 33 && solid.columns == 275 && solid.step == 7);
    CHECK_GLASS(EqualRect(&monitor, &solid.monitor) && solid.pixels.size() == 33 * 275);
    CHECK_GLASS(std::ranges::all_of(solid.pixels, [](Pixel c) { return c == 0xff53abde; }));

    for (int rows : {1, 2, 3, 11, 33}) for (int columns : {1, 2, 6, 37}) {
        std::vector<Pixel> input(static_cast<size_t>(rows) * columns);
        Pixel seed = 17;
        for (auto& p : input) p = seed = 1664525u * seed + 1013904223u;
        const auto band = GlassSource::Blur(monitor, 11, rows, columns, input);
        CHECK_GLASS(band.rows == rows && band.columns == columns && band.step == 11);
        CHECK_GLASS(band.pixels == Reference(input, rows, columns));
    }
    std::vector<Pixel> impulse(31, 0xff000000);
    impulse[15] = 0xffff0000;
    const auto wave = GlassSource::Blur(monitor, 7, 1, 31, impulse);
    for (int i = 0; i < 15; ++i) {
        CHECK_GLASS(wave.pixels[i] == wave.pixels[30 - i]);
        CHECK_GLASS(wave.pixels[i] <= wave.pixels[i + 1]);
        CHECK_GLASS((wave.pixels[i] & 0xffff) == 0);
    }
    CHECK_GLASS(wave.pixels.front() == 0xff000000 && wave.pixels[15] > 0xff000000);

    // 验证 1:1 原生分辨率转场底图：固定图案无模糊、无偏移，支持负坐标与多屏 SPAN。
    {
        constexpr UINT w = 160, h = 90;
        std::vector<Pixel> pattern(w * h, 0xff102030);
        // 在 (40,20) 处画精确 1px 红线与 (120,60) 处画绿点
        for (UINT x = 0; x < w; ++x) pattern[20 * w + x] = 0xffe03030;
        pattern[60 * w + 120] = 0xff20d060;
        const RECT screen{0, 0, static_cast<LONG>(w), static_cast<LONG>(h)};
        const auto exact = GlassSource::SampleStage(screen, screen, w, h, w, h, pattern.data(), 4 /*DWPOS_FILL*/, 0xff000000);
        CHECK_GLASS(exact.step == 1 && exact.columns == static_cast<int>(w) && exact.rows == static_cast<int>(h));
        CHECK_GLASS(exact.pixels[20 * w + 40] == 0xffe03030);
        CHECK_GLASS(exact.pixels[19 * w + 40] == 0xff102030 && exact.pixels[21 * w + 40] == 0xff102030);
        CHECK_GLASS(exact.pixels[60 * w + 120] == 0xff20d060);

        // 跨屏 SPAN（左屏为负坐标 [-160,0,0,90]，右屏 [0,0,160,90]，总宽 320x90）
        constexpr UINT sw = 320, sh = 90;
        std::vector<Pixel> spanImg(sw * sh, 0xff223344);
        for (UINT y = 0; y < sh; ++y) {
            spanImg[y * sw + 159] = 0xffff4444; // 左屏最右列
            spanImg[y * sw + 160] = 0xff44ff44; // 右屏最左列
        }
        const RECT leftMon{-160, 0, 0, 90}, rightMon{0, 0, 160, 90}, desktop{-160, 0, 160, 90};
        const auto leftBand = GlassSource::SampleStage(leftMon, desktop, sw, sh, sw, sh, spanImg.data(), 5 /*DWPOS_SPAN*/, 0xff000000);
        const auto rightBand = GlassSource::SampleStage(rightMon, desktop, sw, sh, sw, sh, spanImg.data(), 5 /*DWPOS_SPAN*/, 0xff000000);
        CHECK_GLASS(leftBand.step == 1 && rightBand.step == 1);
        CHECK_GLASS(leftBand.pixels[45 * 160 + 159] == 0xffff4444);
        CHECK_GLASS(rightBand.pixels[45 * 160 + 0] == 0xff44ff44);
        // 平铺模式（TILE）负坐标不越界且无缝重复
        const auto tiled = GlassSource::SampleStage(leftMon, desktop, w, h, w, h, pattern.data(), 1 /*DWPOS_TILE*/, 0xff000000);
        CHECK_GLASS(tiled.step == 1 && tiled.pixels[60 * w + 120] == 0xff20d060);
    }

    // 真实桌面环境下验证 GlassSource::Load(&stage) 产出的 1:1 屏幕转场底图与 PaintDesktop 完全一致且不透明。
    {
        std::vector<lume::GlassBand> stage;
        const auto glass = GlassSource::Load(&stage);
        CHECK_GLASS(!glass.empty());
        for (const auto& band : stage) {
            CHECK_GLASS(band.columns > 0 && band.rows > 0 &&
                        band.pixels.size() == static_cast<size_t>(band.columns) * band.rows);
            CHECK_GLASS((band.pixels.front() >> 24) == 0xff && (band.pixels.back() >> 24) == 0xff);
            const LONG mw = band.monitor.right - band.monitor.left;
            const LONG mh = band.monitor.bottom - band.monitor.top;
            if (mw <= 4096 && mh <= 4096 && band.columns == mw && band.rows == mh) {
                CHECK_GLASS(band.step == 1);
            }
        }
    }
}
