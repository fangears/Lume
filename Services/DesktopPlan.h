#pragma once
#include <windows.h>
#include <string>
#include <functional>
#include <string_view>

namespace lume {
struct Model;
class DesktopService;

inline constexpr wchar_t desktopLock[]=L"Local\\Lume.Desktop.SingleInstance.1";
std::wstring DesktopSettingsPath(bool create=true);
int DesktopPlanCommand(const wchar_t* boardClass,const wchar_t* instanceLock=desktopLock);

// 只接收带专用标记的同步请求。返回前已经提交模型和设置，调用方只需刷新视图。
bool IsDesktopPlan(LPARAM data);

namespace desktop {
inline constexpr size_t maxPlanBytes=1024*1024,maxReplyBytes=8*1024*1024;
enum class Operation : unsigned {
    List,Preview,Apply,
    AgentList,AgentSettings,AgentDesktop,AgentRuntime,AgentPreview,AgentApply,AgentAction
};
constexpr bool AgentOperation(Operation op) {return op>=Operation::AgentList && op<=Operation::AgentAction;}
struct Result {
    int code{};
    std::string json;
};
// 清单、预览和应用共享一套校验，在线请求与离线调用得到相同的结果格式。
Result Evaluate(Model&,const std::wstring& settings,Operation,std::string_view plan);
Result Offline(const std::wstring& settings,Operation,std::string_view plan,DesktopService* source=nullptr);
Result Forward(HWND board,Operation,std::string_view plan);
Result Failure(int code,const wchar_t* message);
using AgentHandler=std::function<Result(Operation,std::string_view)>;
}
bool PlanNeedsDesktop(LPARAM data);
bool PlanMutatesDesktop(LPARAM data);
LRESULT HandleDesktopPlan(Model&,const std::wstring& settings,LPARAM data,bool busy,bool& changed,bool incomplete=false,
                          const desktop::AgentHandler& agent={});
} // namespace lume
