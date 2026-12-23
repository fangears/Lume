#include "Agent.h"
#include "AutoStart.h"
#include "ZonePlan.h"
#include <bcrypt.h>

namespace lume::agent {
using desktop::Invalid;
using desktop::Failure;
namespace {
enum class Scope { All, Settings, Desktop };
constexpr std::wstring_view scopes[]{L"all",L"settings",L"desktop"};

// 系统解析器遇到同名字段会保留最后一个。比较规范化前后的成员总数，
// 也能识别转义拼写不同的重复键；字符串中的冒号不参与计数。
size_t members(std::string_view json) {
    size_t count=0;
    bool quoted=false;
    for (size_t i=0;i<json.size();++i) {
        if (quoted && json[i]=='\\') ++i;
        else if (json[i]=='"') quoted=!quoted;
        else if (!quoted && json[i]==':') ++count;
    }
    return count;
}

JsonObject parse(std::string_view bytes) {
    if (bytes.starts_with("\xef\xbb\xbf")) bytes.remove_prefix(3);
    if (bytes.empty() || bytes.size()>desktop::maxPlanBytes || bytes.find('\0')!=bytes.npos ||
        !MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,bytes.data(),int(bytes.size()),nullptr,0))
        throw Invalid{L"请提供不超过 1 兆字节且字符编码正确的计划。"};
    const auto plan=JsonObject::Parse(winrt::to_hstring(bytes));
    if (members(bytes)!=members(winrt::to_string(plan.Stringify())))
        throw Invalid{L"计划包含重复字段，请为每个字段仅保留一个值。"};
    return plan;
}

// 清单可按需读取。局部版本只保护相应范围，不能用于改写未读取的其他模块。
Scope planScope(const JsonObject& plan) {
    const bool settings=plan.HasKey(L"settings") || plan.HasKey(L"pins") || plan.HasKey(L"displays");
    const bool desktop=plan.HasKey(L"desktop");
    if (!settings && !desktop) throw Invalid{L"计划缺少修改内容。"};
    if (!plan.HasKey(L"ifRevision")) return settings?(desktop?Scope::All:Scope::Settings):Scope::Desktop;
    const auto revision=String(plan,L"ifRevision");
    if (revision.starts_with(L"settings:") && !desktop) return Scope::Settings;
    if (revision.starts_with(L"desktop:") && !settings) return Scope::Desktop;
    return Scope::All;
}

std::wstring revision(const Model& model,Scope scope,std::optional<bool> autoStart) {
    std::wstring data;
    auto append=[&](std::wstring_view s) {data+=std::to_wstring(s.size());data+=L':';data+=s;};
    if (scope!=Scope::Settings) append(desktop::ZoneRevision(model));
    if (scope!=Scope::Desktop) {
        // 对象没有规定的遍历顺序。按键名排序，避免不同进程对同一配置生成不同版本。
        std::map<std::wstring,std::wstring> fields;
        for (const auto& pair:Settings(model,autoStart))
            fields.emplace(std::wstring(pair.Key()),std::wstring(pair.Value().Stringify()));
        for (const auto& [key,value]:fields) {append(key);append(value);}
        for (const auto& display:model.stageDisplays) append(DisplayId(display.key));
        append(L"width");
        for (auto key:model.useFullWidth) append(DisplayId(key));
        append(L"side");
        for (auto [key,side]:model.stageSides) {append(DisplayId(key));append(std::to_wstring(int(side)));}
        append(L"pins");
        for (const auto& pin:model.pins) {append(pin.target.appId);append(pin.target.path);append(pin.target.name);}
    }
    BYTE digest[32]{};
    if (data.size()>MAXDWORD/sizeof(wchar_t) || BCryptHash(BCRYPT_SHA256_ALG_HANDLE,nullptr,0,
        reinterpret_cast<PUCHAR>(data.data()),ULONG(data.size()*sizeof(wchar_t)),digest,sizeof(digest))<0)
        throw Invalid{L"无法计算配置版本。"};
    std::wstring out(scopes[size_t(scope)]);
    out+=L':';
    constexpr wchar_t digits[]=L"0123456789abcdef";
    for (const auto byte:digest) {out+=digits[byte>>4];out+=digits[byte&15];}
    return out;
}

Result snapshot(const Model& model,Scope scope,const Environment& env,Operation op,std::optional<bool> autoStart,
                std::wstring_view before={},const wchar_t* error=nullptr,bool* changed=nullptr) {
    JsonObject out;
    out.SetNamedValue(L"ok",Boolean(!error));
    if (error) {
        out.SetNamedValue(L"code",Number(4));
        out.SetNamedValue(L"error",Text(error));
        out.SetNamedValue(L"adjusted",Boolean(true));
    }
    out.SetNamedValue(L"version",Number(1));
    out.SetNamedValue(L"appVersion",Text(LUME_VERSION_TEXT));
    out.SetNamedValue(L"operation",Text(op==Operation::AgentApply?L"apply":op==Operation::AgentPreview?L"preview":L"list"));
    out.SetNamedValue(L"running",Boolean(env.live!=nullptr));
    if (op!=Operation::AgentRuntime) {
        const auto next=revision(model,scope,autoStart);
        out.SetNamedValue(L"scope",Text(scopes[size_t(scope)]));
        out.SetNamedValue(L"revision",Text(next));
        if (!before.empty()) {
            if (changed) *changed=next!=before;
            out.SetNamedValue(L"previousRevision",Text(before));
            out.SetNamedValue(L"changed",Boolean(next!=before));
        }
        if (scope!=Scope::Desktop) {
            out.SetNamedValue(L"settings",Settings(model,autoStart));
            out.SetNamedValue(L"pins",Pins(model));
            out.SetNamedValue(L"displays",Displays(model));
        }
        if (scope!=Scope::Settings) out.SetNamedValue(L"desktop",desktop::ZoneSnapshot(model));
    }
    if (op==Operation::AgentList || op==Operation::AgentRuntime)
        out.SetNamedValue(L"runtime",env.live?env.live->Inspect():JsonObject{});
    auto json=winrt::to_string(out.Stringify());
    if (json.size()>desktop::maxReplyBytes) return Failure(3,L"清单过大，请按模块读取或修改。");
    return {error?4:0,std::move(json)};
}

void patch(Model& model,const JsonObject& plan,std::optional<bool>& start) {
    const auto settings=plan.HasKey(L"settings")?plan.GetNamedObject(L"settings"):JsonObject{};
    if (plan.HasKey(L"settings")) PatchSettings(model,settings,start);
    if (plan.HasKey(L"displays")) PatchDisplays(model,plan.GetNamedArray(L"displays"));
    if (plan.HasKey(L"pins")) PatchPins(model,plan.GetNamedArray(L"pins"));
    if (plan.HasKey(L"desktop")) {
        const auto zones=plan.GetNamedObject(L"desktop");
        for (const auto field:{L"showZones",L"autoZones",L"zoneStyle",L"zoneDensity",L"zoneCounts"})
            if (zones.HasKey(field) && settings.HasKey(field)) throw Invalid{L"同一设置不能同时出现在设置和分区中。"};
        desktop::PatchZones(model,zones);
    } else if (settings.HasKey(L"autoZones")) model.Classify();
    model.UpdatePrimaryDock();
}

BOOL CALLBACK monitor(HMONITOR h,HDC,LPRECT,LPARAM data) {
    auto& displays=*reinterpret_cast<std::vector<HMONITOR>*>(data);
    MONITORINFO info{sizeof(info)};
    if (GetMonitorInfoW(h,&info) && (info.dwFlags&MONITORINFOF_PRIMARY)) displays.insert(displays.begin(),h);
    else displays.push_back(h);
    return TRUE;
}
}

Environment Local(Runtime* live) {return {live,AutoStart::Enabled(),AutoStart::Set};}

void ReadDisplays(Model& model) {
    model.displays.clear();
    model.stageDisplays.clear();
    EnumDisplayMonitors(nullptr,nullptr,monitor,reinterpret_cast<LPARAM>(&model.displays));
    for (size_t i=0;i<model.displays.size();++i)
        model.stageDisplays.push_back(StageDisplay::Describe(model.displays[i],int(i)));
}

bool NeedsDesktop(Operation op,std::string_view bytes) {
    if (op==Operation::AgentSettings || op==Operation::AgentRuntime) return false;
    if (op==Operation::AgentList || op==Operation::AgentDesktop) return true;
    try {
        const auto plan=parse(bytes);
        if (op==Operation::AgentAction) return String(plan,L"action").starts_with(L"file.");
        return planScope(plan)!=Scope::Settings;
    } catch (...) {return false;} // 格式错误交给 Evaluate 统一处理。
}

Result Evaluate(Model& current,const std::wstring& settings,Operation op,std::string_view bytes,Environment& env) {
    try {
        if (!desktop::AgentOperation(op)) return Failure(2,L"未识别的操作。");
        if (op<=Operation::AgentRuntime) {
            if (!bytes.empty()) return Failure(2,L"读取状态时不需要计划。");
            const auto scope=op==Operation::AgentSettings?Scope::Settings:op==Operation::AgentDesktop?Scope::Desktop:Scope::All;
            return snapshot(current,scope,env,op,env.autoStart);
        }
        const auto plan=parse(bytes);
        if (plan.GetNamedNumber(L"version")!=1) return Failure(3,L"请使用第 1 版操作格式。");
        if (op==Operation::AgentAction) {
            if (!env.live) return Failure(5,L"即时操作需要先启动微光桌面。");
            return env.live->Execute(plan);
        }
        Fields(plan,{L"version",L"ifRevision",L"settings",L"displays",L"pins",L"desktop"});
        const auto scope=planScope(plan);
        const auto before=revision(current,scope,env.autoStart);
        if (plan.HasKey(L"ifRevision") && String(plan,L"ifRevision")!=before)
            return Failure(6,L"配置已变化或版本范围不匹配，请重新读取清单。");
        Model next=current;
        auto start=env.autoStart;
        patch(next,plan,start);
        bool changed{};
        auto result=snapshot(next,scope,env,op,start,before,nullptr,&changed);
        if (op==Operation::AgentPreview || result.code) return result;
        // 用户也可再次提交同一快捷键，重试启动时被其他应用占用的绑定。
        const auto options=plan.HasKey(L"settings")?plan.GetNamedObject(L"settings"):JsonObject{};
        const std::array requested{options.HasKey(L"missionKeyAll"),options.HasKey(L"missionKeyCurrent")};
        const bool binding=env.live && (requested[0] || requested[1]);
        if (binding && !env.live->PrepareKeys(next.missionKeys,requested))
            return Failure(5,L"快捷键已被其他程序占用，未改动原配置。");
        // 明确重新开启暂停中的功能时，偏好版本不变，仍需提交运行时切换。
        if (!changed && current.SameSuspensions(next)) {
            if (binding) env.live->CommitKeys();
            // 全新配置首次打开时默认登记登录启动。即使当前尚无启动项，
            // 也要让用户明确要求的“关闭启动”跨过首次启动，不能被默认值覆盖。
            if (!env.live && options.HasKey(L"autoStart") &&
                start==false && GetFileAttributesW(settings.c_str())==INVALID_FILE_ATTRIBUTES &&
                GetLastError()==ERROR_FILE_NOT_FOUND && !next.Save(settings))
                return Failure(4,L"无法保存首次启动偏好。");
            return result;
        }

        // 只有显式设置登录启动时才触及当前账户的启动项。
        const bool changeStart=start!=env.autoStart;
        if (changeStart && (!env.setAutoStart || !env.setAutoStart(*start)))
            return Failure(4,L"无法修改登录启动项，请检查是否有同名启动项。");
        if (!next.Save(settings)) {
            if (changeStart && !env.setAutoStart(*env.autoStart))
                return Failure(4,L"保存失败，恢复登录启动项也未成功，请重新检查。");
            return Failure(4,L"无法保存配置，已保留原有布局。");
        }
        env.autoStart=start;
        const auto requestedDock=next.showDock,requestedBar=next.showMenuBar,requestedHide=next.hideTaskbar,
                   requestedZones=next.showZones;
        std::swap(current,next);
        if (env.live) {
            if (binding) env.live->CommitKeys();
            const bool saved=env.live->Committed(next);
            // 资源不足或系统拒绝接管时，给出应用后的真实状态和版本，避免盲目重试整批修改。
            if (!saved || current.showDock!=requestedDock || current.showMenuBar!=requestedBar ||
                current.hideTaskbar!=requestedHide || current.showZones!=requestedZones)
                result=snapshot(current,scope,env,op,start,before,saved?
                    L"部分栏或分区在本次运行中已暂停，已保留所选配置。":
                    L"系统调整了显示状态，未能保存调整后的配置，请核对当前状态及保存权限。");
        }
        return result;
    } catch (const Invalid& issue) {
        return Failure(3,issue.message);
    } catch (const winrt::hresult_error&) {
        return Failure(3,L"计划格式错误，缺少字段或字段类型不正确。");
    } catch (...) {
        return Failure(7,L"无法确认操作结果，请重新读取状态。");
    }
}
} // namespace lume::agent
