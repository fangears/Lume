#pragma once

#include <optional>

namespace lume {

class AutoStart {
public:
    // 仅识别本程序对应的当前用户登录启动项。无法确认或同名冲突时返回空。
    static std::optional<bool> Enabled();
    static bool Set(bool enable);
};

} // namespace lume
