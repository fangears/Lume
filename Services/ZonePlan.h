#pragma once
#include <string>
#include <winrt/Windows.Data.Json.h>
#include <winrt/Windows.Foundation.Collections.h>

namespace lume {
struct Model;

namespace desktop {
struct Invalid {const wchar_t* message;};

// 清单包含暂停和已合并的内置分区。调用方负责添加命令版本、操作和校验摘要。
std::wstring ZoneRevision(const Model&);
winrt::Windows::Data::Json::JsonObject ZoneSnapshot(const Model&);

// 只修改调用方的计划副本，不读写文件。校验失败时丢弃该副本。
void PatchZones(Model&,const winrt::Windows::Data::Json::JsonObject& plan);
}
} // namespace lume
