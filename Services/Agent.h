#pragma once
#include "DesktopPlan.h"
#include "src/Model.h"
#include <winrt/Windows.Data.Json.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <optional>

namespace lume::agent {
using namespace winrt::Windows::Data::Json;
using desktop::Operation;
using desktop::Result;

// 客户进程只负责解析参数和文件。常驻程序在界面线程上核对窗口、准备热键和刷新视图。
struct Runtime {
    virtual JsonObject Inspect() const=0;
    virtual Result Execute(const JsonObject& request)=0;
    virtual bool PrepareKeys(const std::array<MissionKey,2>& keys,const std::array<bool,2>& requested)=0;
    virtual void CommitKeys()=0;
    virtual bool Committed(const Model& before)=0;
    virtual ~Runtime()=default;
};

struct Environment {
    Runtime* live{};
    std::optional<bool> autoStart;
    std::function<bool(bool)> setAutoStart;
};
Environment Local(Runtime* live=nullptr);
void ReadDisplays(Model&);
bool NeedsDesktop(Operation,std::string_view);
Result Help();
Result Evaluate(Model&,const std::wstring& settings,Operation,std::string_view,Environment&);

// 在清单中公布、不接受任意句柄。操作前仍须重新验证当前窗口的身份和所属桌面。
std::wstring WindowId(const WindowItem&);
int FindWindowItem(const Model&,std::wstring_view);
std::wstring DisplayId(std::uint64_t);
size_t FindDisplay(const Model&,const JsonObject&);
JsonObject Settings(const Model&,std::optional<bool> autoStart);
JsonArray Displays(const Model&);
JsonArray Pins(const Model&);
void PatchSettings(Model&,const JsonObject&,std::optional<bool>&);
void PatchDisplays(Model&,const JsonArray&);
void PatchPins(Model&,const JsonArray&);

inline const auto Text=JsonValue::CreateStringValue;
inline const auto Number=JsonValue::CreateNumberValue;
inline const auto Boolean=JsonValue::CreateBooleanValue;
void Fields(const JsonObject&,std::initializer_list<std::wstring_view> allowed);
int Integer(double value,int low,int high);
std::wstring String(const JsonObject&,const wchar_t* key);
} // namespace lume::agent
