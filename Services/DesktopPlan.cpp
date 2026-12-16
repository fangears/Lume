#include "DesktopPlan.h"
#include "src/Model.h"
#include <bcrypt.h>
#include <winrt/Windows.Data.Json.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <algorithm>
#include <cmath>

namespace lume::desktop {
namespace {
using namespace winrt::Windows::Data::Json;
constexpr std::wstring_view sorts[]{L"default",L"name",L"type",L"modified",L"created",L"size"};
static_assert(std::size(sorts)==size_t(ZoneSort::Size)+1);
struct Invalid {const wchar_t* message;};

void fields(const JsonObject& object,std::initializer_list<std::wstring_view> allowed) {
    for (const auto& pair:object)
        if (std::ranges::find(allowed,pair.Key())==allowed.end()) throw Invalid{L"计划包含未知字段。"};
}

int integer(double value,int low,int high) {
    if (!(value>=low && value<=high && value==std::floor(value))) throw Invalid{L"编号或坐标无效。"};
    return int(value);
}

// 只对影响整理结果的内容做摘要，窗口、应用图标、其他模块偏好均不参与。
std::wstring revision(const Model& m) {
    std::wstring data;
    auto add=[&](int n) {data+=std::to_wstring(n);data+=L'\t';};
    add(m.autoZones);add(m.showZones);
    for (const auto& [id,z]:m.zones) {
        add(id);add(z.folded);add(z.merged);add(int(z.order.key));add(z.order.descending);
        add(z.placement.x);add(z.placement.y);add(z.placement.w);add(z.placement.h);
        data+=z.title;data+=L'\n';
    }
    // 个人桌面与公共桌面的同名项可能按不同次序返回。
    std::vector<std::wstring_view> paths;
    paths.reserve(m.files.size());
    for (const auto& file:m.files) paths.push_back(file.path);
    std::ranges::sort(paths);
    for (auto path:paths) {data+=path;data+=L'\n';}
    for (const auto& [path,id]:m.assigned) {add(id);data+=path;data+=L'\n';}
    BYTE digest[32]{};
    if (data.size()>MAXDWORD/sizeof(wchar_t) ||
        BCryptHash(BCRYPT_SHA256_ALG_HANDLE,nullptr,0,reinterpret_cast<PUCHAR>(data.data()),
                   static_cast<ULONG>(data.size()*sizeof(wchar_t)),digest,sizeof(digest))<0)
        throw Invalid{L"无法校验桌面清单。"};
    constexpr wchar_t hex[]=L"0123456789abcdef";
    std::wstring result;
    for (const auto byte:digest) {result+=hex[byte>>4];result+=hex[byte&15];}
    return result;
}

std::string snapshot(const Model& m,Operation op) {
    JsonObject response;
    auto text=JsonValue::CreateStringValue;
    auto number=JsonValue::CreateNumberValue;
    auto boolean=JsonValue::CreateBooleanValue;
    response.SetNamedValue(L"ok",boolean(true));
    response.SetNamedValue(L"version",number(1));
    response.SetNamedValue(L"operation",text(op==Operation::List?L"list":op==Operation::Preview?L"preview":L"apply"));
    response.SetNamedValue(L"revision",text(revision(m)));
    response.SetNamedValue(L"showZones",boolean(m.showZones));
    response.SetNamedValue(L"autoZones",boolean(m.autoZones));
    std::vector<int> targets(m.files.size());
    JsonArray zones;
    for (const auto& [id,z]:m.zones) {
        if ((!m.autoZones && id<otherZone) || z.merged) continue;
        for (int i:z.files) targets.at(i)=id;
        JsonObject zone;
        zone.SetNamedValue(L"id",number(id));
        zone.SetNamedValue(L"name",text(m.ZoneTitle(id)));
        zone.SetNamedValue(L"custom",boolean(id>=firstCustom));
        zone.SetNamedValue(L"folded",boolean(z.folded));
        zone.SetNamedValue(L"sort",text(sorts[size_t(z.order.key)]));
        zone.SetNamedValue(L"descending",boolean(z.order.descending));
        JsonArray bounds;
        const auto b=z.placement;
        if (b.w) for (int n:{b.x,b.y,b.w,b.h}) bounds.Append(number(n));
        zone.SetNamedValue(L"bounds",bounds);
        zones.Append(zone);
    }
    response.SetNamedValue(L"zones",zones);
    // 桌面可能有上万个项目。逐条追加已转义的字段，避免同时持有同等数量的系统对象。
    std::wstring result(response.Stringify());
    if (result.empty() || result.back()!=L'}') throw Invalid{L"无法生成清单。"};
    result.pop_back();
    result+=L",\"files\":[";
    for (size_t i=0;i<m.files.size();++i) {
        const auto& f=m.files[i];
        if (i) result+=L',';
        result+=L"{\"path\":";
        result+=text(f.path).Stringify();
        result+=L",\"name\":";
        result+=text(f.name).Stringify();
        result+=L",\"category\":";
        result+=text(f.category).Stringify();
        result+=L",\"zone\":";
        result+=std::to_wstring(targets[i]);
        result+=L'}';
        if (result.size()>maxReplyBytes) throw Invalid{L"桌面清单过大。"};
    }
    result+=L"]}";
    return winrt::to_string(result);
}

int resolveZone(Model& m,const JsonObject& entry) {
    if (entry.HasKey(L"id")) {
        const int id=integer(entry.GetNamedNumber(L"id"),1,64);
        if (!m.zones.contains(id) || m.zones.at(id).merged || (!m.autoZones && id<otherZone))
            throw Invalid{L"找不到指定分区，请重新读取清单。"};
        if (entry.HasKey(L"name") && m.ZoneTitle(id)!=entry.GetNamedString(L"name"))
            throw Invalid{L"分区名称与编号不一致。"};
        return id;
    }
    // 同一计划重复应用时复用同名的自定义分区。同名不唯一时必须使用编号。
    const std::wstring name(entry.GetNamedString(L"name"));
    if (std::ranges::any_of(name,[](wchar_t c){return c<32 || c==127;}))
        throw Invalid{L"分区名不能包含控制字符。"};
    int match{};
    for (const auto& [id,z]:m.zones) if (id>=firstCustom && z.title==name) {
        if (match) throw Invalid{L"存在同名自定义分区，请使用编号。"};
        match=id;
    }
    if (match) return match;
    if (const int id=m.AddZone(name)) return id;
    throw Invalid{L"分区名无效或分区已达上限。"};
}

void patch(Model& m,const JsonObject& plan) {
    if (plan.HasKey(L"showZones")) m.showZones=plan.GetNamedBoolean(L"showZones");
    if (plan.HasKey(L"autoZones")) m.autoZones=plan.GetNamedBoolean(L"autoZones");
    std::set<std::wstring_view> available;
    for (const auto& file:m.files) available.insert(file.path);
    auto assign=[&](const JsonArray& items,int id) {
        for (const auto& item:items) {
            const std::wstring path(item.GetString());
            // 精确匹配快照中的完整路径，不展开通配符、相对路径、变量或外部链接。
            if (path.size()>4080 || !available.erase(path))
                throw Invalid{L"项目不在桌面清单中、路径过长或被重复指定。"};
            if (id) m.assigned[path]=id;
            else m.assigned.erase(path);
        }
    };
    if (plan.HasKey(L"unassign")) assign(plan.GetNamedArray(L"unassign"),0);
    std::set<int> touched;
    if (plan.HasKey(L"zones")) for (const auto& item:plan.GetNamedArray(L"zones")) {
        auto entry=item.GetObject();
        fields(entry,{L"id",L"name",L"items",L"folded",L"sort",L"descending",L"bounds"});
        const int id=resolveZone(m,entry);
        if (!touched.insert(id).second) throw Invalid{L"请将同一分区的修改放在一条记录内。"};
        auto& z=m.zones.at(id);
        if (entry.HasKey(L"items")) {
            if (id<firstCustom) throw Invalid{L"只能移入自定义分区，移出请使用取消归类字段。"};
            assign(entry.GetNamedArray(L"items"),id);
        }
        if (entry.HasKey(L"folded")) z.folded=entry.GetNamedBoolean(L"folded");
        if (entry.HasKey(L"sort")) {
            const auto sort=entry.GetNamedString(L"sort");
            const auto key=std::ranges::find(sorts,sort);
            if (key==std::end(sorts)) throw Invalid{L"排序方式无效。"};
            z.order=ZoneOrder::For(ZoneSort(key-sorts));
        }
        if (entry.HasKey(L"descending")) z.order.descending=entry.GetNamedBoolean(L"descending");
        if (entry.HasKey(L"bounds")) {
            auto b=entry.GetNamedArray(L"bounds");
            if (b.Size()==0) z.placement={};
            else if (b.Size()==4) z.placement={
                integer(b.GetNumberAt(0),0,65535),integer(b.GetNumberAt(1),0,65535),
                integer(b.GetNumberAt(2),1,65535),integer(b.GetNumberAt(3),1,65535)};
            else throw Invalid{L"分区位置应留空或包含四个整数。"};
        }
        z.offset=0;
    }
    if (m.assigned.size()>65536) throw Invalid{L"手动归类已达上限。"};
    m.Classify();
}
}

Result Failure(int code,const wchar_t* message) {
    // 错误只使用程序内置文案，解析失败时也能返回可读结果。
    return {code,"{\"ok\":false,\"code\":"+std::to_string(code)+",\"error\":\""+winrt::to_string(message)+"\"}"};
}

Result Evaluate(Model& current,const std::wstring& settings,Operation op,std::string_view bytes) {
    try {
        if (op==Operation::List) {
            if (!bytes.empty()) return Failure(2,L"列出桌面时无需计划。");
            auto result=snapshot(current,op);
            if (result.size()>maxReplyBytes) return Failure(3,L"桌面清单过大。");
            return {0,std::move(result)};
        }
        if (op!=Operation::Preview && op!=Operation::Apply) return Failure(2,L"未识别的操作。");
        if (bytes.starts_with("\xef\xbb\xbf")) bytes.remove_prefix(3);
        if (bytes.empty() || bytes.size()>maxPlanBytes || bytes.find('\0')!=bytes.npos ||
            !MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,bytes.data(),int(bytes.size()),nullptr,0))
            return Failure(3,L"请提供有效且大小不超过 1 兆字节的计划。");
        auto plan=JsonObject::Parse(winrt::to_hstring(bytes));
        fields(plan,{L"version",L"ifRevision",L"showZones",L"autoZones",L"zones",L"unassign"});
        if (plan.GetNamedNumber(L"version")!=1) return Failure(3,L"计划版本应为 1。");
        if (plan.HasKey(L"ifRevision") && plan.GetNamedString(L"ifRevision")!=revision(current))
            return Failure(6,L"清单已变化，请重新读取并核对。");
        // 一次归类、一次落盘。保留其他模块尚未保存的偏好，失败时不触碰运行中的视图。
        Model next=current;
        patch(next,plan);
        auto result=snapshot(next,op);
        if (result.size()>maxReplyBytes) return Failure(3,L"桌面清单过大。");
        if (op==Operation::Apply) {
            if (!next.Save(settings)) return Failure(4,L"无法保存分区设置。");
            current.showZones=next.showZones;
            current.autoZones=next.autoZones;
            current.zones.swap(next.zones);
            current.assigned.swap(next.assigned);
        }
        return {0,std::move(result)};
    } catch (const Invalid& issue) {
        return Failure(3,issue.message);
    } catch (const winrt::hresult_error&) {
        return Failure(3,L"计划格式错误，缺少必填字段或字段类型不正确。");
    } catch (...) {
        return Failure(4,L"无法处理桌面计划。");
    }
}
} // namespace lume::desktop
