#pragma once
#include "AutoStart.h"
#include "src/Model.h"

namespace lume {

// 只在桌面主程序首次运行时登记。普通读配置、命令行整理和性能测量均无此副作用。
enum class StartupSettings { Loaded, Created, ReadFailed, SaveFailed, AutoStartFailed };
inline StartupSettings LoadStartupSettings(Model& model,const std::wstring& path,bool profile=false) {
    if (model.Load(path)) return StartupSettings::Loaded;
    if (path.empty() || GetFileAttributesW(path.c_str())!=INVALID_FILE_ATTRIBUTES ||
        GetLastError()!=ERROR_FILE_NOT_FOUND) return StartupSettings::ReadFailed;
    if (profile) return StartupSettings::Loaded;
    // 先保存新配置，即使用户从系统设置中移除了启动项，下次运行也不会自动加回。
    if (!model.Save(path)) return StartupSettings::SaveFailed;
    return AutoStart::Set(true)?StartupSettings::Created:StartupSettings::AutoStartFailed;
}

} // namespace lume
