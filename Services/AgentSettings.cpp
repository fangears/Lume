#include "Agent.h"
#include "ZonePlan.h"
#include "src/Preferences.h"
#include <cmath>
#include <cwchar>

namespace lume::agent {
using desktop::Invalid;
namespace {
constexpr std::wstring_view sides[]{L"auto",L"left",L"right"};
constexpr std::wstring_view backgrounds[]{L"transparent",L"frosted",L"opaque"};
constexpr std::wstring_view styles[]{L"frosted",L"light",L"dark"};
constexpr std::wstring_view densities[]{L"auto",L"standard",L"compact"};
constexpr std::wstring_view reservations[]{L"normal",L"checking",L"collapsed",L"unavailable"};
constexpr const wchar_t* bindings[]{L"missionKeyAll",L"missionKeyCurrent"};
struct KeyName {UINT key;const wchar_t* name;};
constexpr KeyName names[]{
    {VK_LEFT,L"Left"},{VK_UP,L"Up"},{VK_RIGHT,L"Right"},{VK_DOWN,L"Down"},
    {VK_PRIOR,L"PageUp"},{VK_NEXT,L"PageDown"},{VK_END,L"End"},{VK_HOME,L"Home"},
    {VK_SPACE,L"Space"},{VK_INSERT,L"Insert"}
};

template<size_t N> size_t choice(std::wstring_view name,const std::wstring_view (&values)[N]) {
    const auto it=std::ranges::find(values,name);
    if (it==std::end(values)) throw Invalid{L"未知的外观或侧栏位置，请查看帮助中的可选值。"};
    return size_t(it-values);
}

std::wstring encodedKey(MissionKey key) {
    if (!key.key) return {};
    std::wstring result;
    if (key.modifiers&MOD_CONTROL) result+=L"Ctrl+";
    if (key.modifiers&MOD_ALT) result+=L"Alt+";
    if (key.modifiers&MOD_SHIFT) result+=L"Shift+";
    if ((key.key>='A' && key.key<='Z') || (key.key>='0' && key.key<='9')) return result+wchar_t(key.key);
    if (key.key>=VK_F1 && key.key<=VK_F24) return result+L"F"+std::to_wstring(key.key-VK_F1+1);
    for (const auto& item:names) if (item.key==key.key) return result+item.name;
    return result+L"VK"+std::to_wstring(key.key);
}

MissionKey parseKey(std::wstring value) {
    if (value.empty()) return {};
    constexpr auto invalid=Invalid{L"快捷键无效或已由系统、桌面分区或台前调度保留。"};
    if (value.size()>48) throw invalid;
    for (auto& c:value) if (c>=L'a' && c<=L'z') c-=32;
    MissionKey key{};
    for (size_t end;(end=value.find(L'+'))!=value.npos;) {
        const auto part=value.substr(0,end);
        const unsigned bit=part==L"CTRL"?MOD_CONTROL:part==L"ALT"?MOD_ALT:part==L"SHIFT"?MOD_SHIFT:0;
        if (!bit || (key.modifiers&bit)) throw invalid;
        key.modifiers|=bit;
        value.erase(0,end+1);
    }
    if (value.size()==1 && ((value[0]>='A' && value[0]<='Z') || (value[0]>='0' && value[0]<='9')))
        key.key=value[0];
    else if (value.starts_with(L"F") || value.starts_with(L"VK")) {
        const bool function=value[0]==L'F';
        const auto digits=value.substr(function?1:2);
        if (digits.empty() || digits.size()>3 || digits.find_first_not_of(L"0123456789")!=digits.npos) throw invalid;
        const auto n=wcstoul(digits.c_str(),nullptr,10);
        if (!n || n>(function?24u:255u)) throw invalid;
        key.key=function?VK_F1+n-1:n;
    } else {
        for (const auto& item:names) if (!_wcsicmp(item.name,value.c_str())) key.key=item.key;
    }
    if (!key.key || !key.Valid() || key.Reserved()) throw invalid;
    return key;
}

std::wstring hex(std::uint64_t n) {
    wchar_t buffer[17]{};
    swprintf_s(buffer,L"%016llx",n);
    return buffer;
}
}

void Fields(const JsonObject& object,std::initializer_list<std::wstring_view> allowed) {
    for (const auto& pair:object)
        if (std::ranges::find(allowed,pair.Key())==allowed.end()) throw Invalid{L"存在未识别的字段，请核对帮助。"};
}

int Integer(double n,int low,int high) {
    if (!(n>=low && n<=high && n==std::floor(n))) throw Invalid{L"数字超出允许范围或不是整数。"};
    return int(n);
}

std::wstring String(const JsonObject& object,const wchar_t* key) {
    const auto value=object.GetNamedString(key);
    if (std::wstring_view(value).find(L'\0')!=std::wstring_view::npos) throw Invalid{L"文字不能包含空字符。"};
    return std::wstring(value);
}

JsonObject Settings(const Model& model,std::optional<bool> autoStart) {
    JsonObject out;
    for (const auto& flag:preferences) out.SetNamedValue(flag.name,Boolean(model.Preferred(flag.value)));
    for (const auto& flag:layoutFlags) out.SetNamedValue(flag.name,Boolean(model.Preferred(flag.value)));
    out.SetNamedValue(L"autoStart",autoStart?Boolean(*autoStart):JsonValue::CreateNullValue());
    out.SetNamedValue(L"dockStyle",Text(backgrounds[size_t(model.dockStyle)]));
    out.SetNamedValue(L"zoneStyle",Text(styles[size_t(model.zoneStyle)]));
    out.SetNamedValue(L"zoneDensity",Text(densities[size_t(model.zoneDensity)]));
    out.SetNamedValue(L"dockZoom",Number(model.dockZoom));
    for (int i=0;i<2;++i) out.SetNamedValue(bindings[i],Text(encodedKey(model.missionKeys[i])));
    return out;
}

void PatchSettings(Model& model,const JsonObject& patch,std::optional<bool>& autoStart) {
    for (const auto& field:patch) {
        const auto name=field.Key();
        const auto option=std::ranges::find(preferences,name,&Preference::name);
        if (option!=std::end(preferences)) {model.SetPreference(option->value,field.Value().GetBoolean());continue;}
        const auto flag=std::ranges::find(layoutFlags,name,&Preference::name);
        if (flag!=std::end(layoutFlags)) {model.SetPreference(flag->value,field.Value().GetBoolean());continue;}
        if (name==L"autoStart") {
            if (!autoStart) throw Invalid{L"无法确认登录启动项归属，请先在启动与更新页检查。"};
            autoStart=field.Value().GetBoolean();
        } else if (name==L"dockStyle") model.dockStyle=DockStyle(choice(field.Value().GetString(),backgrounds));
        else if (name==L"zoneStyle") model.zoneStyle=ZoneStyle(choice(field.Value().GetString(),styles));
        else if (name==L"zoneDensity") model.zoneDensity=ZoneDensity(choice(field.Value().GetString(),densities));
        else if (name==L"dockZoom") {
            const auto zoom=Integer(field.Value().GetNumber(),125,200);
            if (std::ranges::find(dockZoomLevels,zoom)==dockZoomLevels.end()) throw Invalid{L"放大倍率只支持 125、150、175、200。"};
            model.dockZoom=zoom;
        } else if (name==bindings[0] || name==bindings[1]) {
            const int i=name==bindings[1];
            model.missionKeys[i]=parseKey(String(patch,bindings[i]));
        } else throw Invalid{L"设置中含有未知选项，请先读取设置清单。"};
    }
    if (model.missionKeys[0].key && model.missionKeys[0]==model.missionKeys[1])
        throw Invalid{L"两种调度中心模式不能使用相同的快捷键。"};
}

std::wstring DisplayId(std::uint64_t key) {return key?hex(key):L"";}

JsonArray Displays(const Model& model) {
    JsonArray result;
    for (size_t i=0;i<model.stageDisplays.size();++i) {
        const auto& d=model.stageDisplays[i];
        JsonObject item;
        item.SetNamedValue(L"index",Number(double(i+1)));
        item.SetNamedValue(L"id",Text(DisplayId(d.key)));
        item.SetNamedValue(L"name",Text(d.label));
        item.SetNamedValue(L"side",Text(sides[size_t(model.StagePosition(i))]));
        item.SetNamedValue(L"actualSide",Text(model.StageOnRight(i)?L"right":L"left"));
        item.SetNamedValue(L"reserve",Boolean(model.ReserveStage(i)));
        item.SetNamedValue(L"reservation",Text(reservations[size_t(model.Reservation(i))]));
        JsonArray bounds;
        for (const auto n:{d.bounds.left,d.bounds.top,d.bounds.right,d.bounds.bottom}) bounds.Append(Number(n));
        item.SetNamedValue(L"bounds",bounds);
        result.Append(item);
    }
    return result;
}

size_t FindDisplay(const Model& model,const JsonObject& item) {
    const bool byId=item.HasKey(L"id");
    if (byId==item.HasKey(L"index")) throw Invalid{L"请选择屏幕编号 index 或标识 id，二选一。"};
    if (!byId) return size_t(Integer(item.GetNamedNumber(L"index"),1,int(model.stageDisplays.size()))-1);
    const auto id=String(item,L"id");
    if (!id.empty()) for (size_t i=0;i<model.stageDisplays.size();++i)
        if (id==DisplayId(model.stageDisplays[i].key)) return i;
    throw Invalid{L"未找到指定的屏幕，请重新读取屏幕列表。"};
}

void PatchDisplays(Model& model,const JsonArray& list) {
    std::set<std::uint64_t> used;
    for (const auto& value:list) {
        const auto entry=value.GetObject();
        Fields(entry,{L"id",L"index",L"side",L"reserve"});
        const auto i=FindDisplay(model,entry);
        const auto key=model.stageDisplays[i].key;
        if (!key || !used.insert(key).second) throw Invalid{L"屏幕无法识别或重复指定。"};
        if (!entry.HasKey(L"side") && !entry.HasKey(L"reserve")) throw Invalid{L"请指定侧栏位置或是否预留空间。"};
        if (entry.HasKey(L"side")) model.SetStagePosition(i,StageSide(choice(entry.GetNamedString(L"side"),sides)));
        if (entry.HasKey(L"reserve") && entry.GetNamedBoolean(L"reserve")!=model.ReserveStage(i)) model.ToggleReserve(i);
    }
    if (model.useFullWidth.size()>128 || model.stageSides.size()>128) throw Invalid{L"屏幕偏好数量超过上限。"};
}

std::wstring WindowId(const WindowItem& window) {
    return hex(reinterpret_cast<UINT_PTR>(window.handle))+L"-"+hex((std::uint64_t(window.processId)<<32)|window.threadId);
}

int FindWindowItem(const Model& model,std::wstring_view id) {
    for (int i=0;i<model.WindowCount();++i) {
        const auto& w=*model.DockItem(i);
        if (id==WindowId(w) && w.Identity().Live()) return i;
    }
    throw Invalid{L"窗口已变化或不在清单中，请重新读取运行状态。"};
}

JsonArray Pins(const Model& model) {
    JsonArray result;
    for (const auto& pin:model.pins) {
        JsonObject item;
        item.SetNamedValue(L"name",Text(pin.target.name));
        if (!pin.target.appId.empty()) item.SetNamedValue(L"appId",Text(pin.target.appId));
        else item.SetNamedValue(L"path",Text(pin.target.path));
        result.Append(item);
    }
    return result;
}

void PatchPins(Model& model,const JsonArray& list) {
    auto before=std::move(model.pins);
    model.pins.clear();
    for (const auto& value:list) {
        const auto entry=value.GetObject();
        if (entry.HasKey(L"window")) {
            Fields(entry,{L"window"});
            const auto& item=*model.DockItem(FindWindowItem(model,String(entry,L"window")));
            if (!model.AddPin(DockTarget::From(item))) throw Invalid{L"对应窗口无法常驻、已经固定或常驻项目过多。"};
            model.pins.back().bound=item.Identity();
        } else {
            Fields(entry,{L"name",L"path",L"appId"});
            if (entry.HasKey(L"path")==entry.HasKey(L"appId")) throw Invalid{L"请指定常驻应用的路径或包应用标识，二选一。"};
            DockTarget target;
            target.name=String(entry,L"name");
            if (entry.HasKey(L"path")) target.path=String(entry,L"path");
            else target.appId=String(entry,L"appId");
            if (!model.AddPin(std::move(target))) throw Invalid{L"常驻项目重复、数量过多或格式无效。只支持本地应用或包应用。"};
            auto& added=model.pins.back();
            const auto old=std::ranges::find_if(before,[&](const auto& pin){return pin.target.Same(added.target);});
            if (old!=before.end()) {
                added.icon=old->icon;
                added.requested=old->requested;
                added.bound=old->bound;
            }
        }
    }
    model.firstDock=0;
    model.UpdatePrimaryDock();
}
} // namespace lume::agent
