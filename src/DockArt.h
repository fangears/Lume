#pragma once
#include "Model.h"
#include <cstdint>
#include <vector>
#include <map>

namespace lume {
// 小图标使用预乘像素。内置图形和应用图标都只在首次出现时生成图集。
using Pixel = std::uint32_t;
struct DockTile {
    std::vector<Pixel> full, half;
    int size{};
    std::weak_ptr<HICON__> owner;
    bool tracked{};
    void Build(Action action, HICON image, int resolution);
};

class DockArt {
public:
    const DockTile& Get(Action action,HICON image,int dpi);
    void Retain(const Model& model);
private:
    std::map<std::pair<Action,HICON>,DockTile> tiles_;
};
}
