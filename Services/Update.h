#pragma once
#include <string>

namespace lume {

enum class UpdatePhase { Idle, Checking, Current, Available, Downloading, Ready, Applying, Failed };
struct UpdateStatus {
    UpdatePhase phase{};
    bool automatic{true}, installed{}, ahead{};
    std::wstring version, detail, checked;
    int progress{};
};

} // namespace lume
