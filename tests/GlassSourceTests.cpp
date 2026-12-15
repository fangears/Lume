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
}
