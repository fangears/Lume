#pragma once

#include <windows.h>
#include <cstdint>
#include <vector>

namespace lume {

// 屏幕底边对齐的等距采样，每格储存中心点的 0xFFRRGGBB 颜色。
struct GlassBand {
    RECT monitor{};
    int step{}, rows{}, columns{};
    std::vector<std::uint32_t> pixels;
};

class GlassSource {
public:
    // 在已初始化组件对象模型的后台线程上调用。仅采样主屏本地壁纸，不捕获屏幕。
    // 程序坞和桌面分区按屏幕坐标共用同一张模糊底图，主屏暂不可用时为空。
    // 台前调度开启时可同时生成各屏的低分辨率转场底图，复用同一次解码。
    static std::vector<GlassBand> Load(std::vector<GlassBand>* stage=nullptr);
    static GlassBand Blur(RECT monitor, int step, int rows, int columns,
                          std::vector<std::uint32_t> samples);
};

} // namespace lume
