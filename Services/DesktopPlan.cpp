#include "DesktopPlan.h"
#include "ZonePlan.h"
#include "src/Model.h"
#include <bcrypt.h>
#include <algorithm>
#include <cmath>
#include <unordered_map>

namespace lume::desktop {
using namespace winrt::Windows::Data::Json;
namespace {
constexpr std::wstring_view sorts[]{L"default",L"name",L"type",L"modified",L"created",L"size"};
constexpr std::wstring_view styles[]{L"frosted",L"light",L"dark"};
constexpr std::wstring_view densities[]{L"auto",L"standard",L"compact"};
static_assert(std::size(sorts)==size_t(ZoneSort::Size)+1);
static_assert(std::size(styles)==size_t(ZoneStyle::Dark)+1);
static_assert(std::size(densities)==size_t(ZoneDensity::Compact)+1);

void fields(const JsonObject& object,std::initializer_list<std::wstring_view> allowed) {
    for (const auto& pair:object)
        if (std::ranges::find(allowed,pair.Key())==allowed.end()) throw Invalid{L"计划包含未知字段。"};
}

int integer(double value,int low,int high) {
    if (!(value>=low && value<=high && value==std::floor(value))) throw Invalid{L"编号或坐标无效。"};
    return int(value);
}

int category(const DesktopItem& file) {
    for (int id=1;id<otherZone;++id) if (file.category==categories[id]) return id;
    return otherZone;
}
}

// 只对影响整理结果的内容做摘要，窗口、应用图标、其他模块偏好均不参与。
std::wstring ZoneRevision(const Model& m) {
    std::wstring data;
    auto add=[&](auto n) {data+=std::to_wstring(n);data+=L'\t';};
    add(m.autoZones);add(m.Preferred(&Model::showZones));add(m.zoneCounts);add(int(m.zoneStyle));add(int(m.zoneDensity));
    for (const auto& [id,z]:m.zones) {
        add(id);add(z.folded);add(z.merged);add(int(z.order.key));add(z.order.descending);
        add(z.placement.x);add(z.placement.y);add(z.placement.w);add(z.placement.h);
        data+=z.title;data+=L'\n';
    }
    // 个人桌面与公共桌面的同名项可能按不同次序返回。
    std::vector<const DesktopItem*> files;
    files.reserve(m.files.size());
    for (const auto& file:m.files) files.push_back(&file);
    std::ranges::sort(files,{},&DesktopItem::path);
    for (const auto* file:files) {
        add(category(*file));add(file->modified);add(file->created);add(file->size);
        data+=file->path;data+=L'\n';
    }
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

namespace {
// 桌面枚举已取得这些值。用协调世界时给出日期，避免按本地语言解析或丢失时区。
void appendTime(std::wstring& result,std::uint64_t ticks) {
    FILETIME file{DWORD(ticks),DWORD(ticks>>32)};
    SYSTEMTIME date{};
    if (!ticks || !FileTimeToSystemTime(&file,&date)) {result+=L"null";return;}
    wchar_t value[36]{};
    swprintf_s(value,L"\"%04u-%02u-%02uT%02u:%02u:%02u.%03uZ\"",
        unsigned(date.wYear),unsigned(date.wMonth),unsigned(date.wDay),
        unsigned(date.wHour),unsigned(date.wMinute),unsigned(date.wSecond),unsigned(date.wMilliseconds));
    result+=value;
}

// 原桌面命令只在 zones 列出可用分区。完整接口把暂停和合并的分区也列在同一数组中。
std::wstring snapshot(const Model& m,const Operation* legacy=nullptr) {
    JsonObject response;
    auto text=JsonValue::CreateStringValue;
    auto number=JsonValue::CreateNumberValue;
    auto boolean=JsonValue::CreateBooleanValue;
    if (legacy) {
        response.SetNamedValue(L"ok",boolean(true));
        response.SetNamedValue(L"version",number(1));
        response.SetNamedValue(L"operation",text(*legacy==Operation::List?L"list":*legacy==Operation::Preview?L"preview":L"apply"));
        response.SetNamedValue(L"revision",text(ZoneRevision(m)));
    }
    response.SetNamedValue(L"showZones",boolean(m.Preferred(&Model::showZones)));
    response.SetNamedValue(L"autoZones",boolean(m.autoZones));
    response.SetNamedValue(L"zoneCounts",boolean(m.zoneCounts));
    response.SetNamedValue(L"zoneStyle",text(styles[size_t(m.zoneStyle)]));
    response.SetNamedValue(L"zoneDensity",text(densities[size_t(m.zoneDensity)]));
    struct Target {int id{},position{};};
    std::vector<Target> targets(m.files.size());
    JsonArray zones,inactive;
    for (const auto& [id,z]:m.zones) {
        const bool active=!z.merged && (m.autoZones || id>=otherZone);
        int position{};
        for (int i:z.files) targets.at(i)={id,position++};
        JsonObject zone;
        zone.SetNamedValue(L"id",number(id));
        zone.SetNamedValue(L"name",text(m.ZoneTitle(id)));
        zone.SetNamedValue(L"storedName",text(z.title));
        zone.SetNamedValue(L"active",boolean(active));
        zone.SetNamedValue(L"merged",boolean(z.merged));
        zone.SetNamedValue(L"itemCount",number(position));
        zone.SetNamedValue(L"custom",boolean(id>=firstCustom));
        zone.SetNamedValue(L"folded",boolean(z.folded));
        zone.SetNamedValue(L"sort",text(sorts[size_t(z.order.key)]));
        zone.SetNamedValue(L"descending",boolean(z.order.descending));
        JsonArray bounds;
        const auto b=z.placement;
        if (b.w) for (int n:{b.x,b.y,b.w,b.h}) bounds.Append(number(n));
        zone.SetNamedValue(L"bounds",bounds);
        (legacy && !active?inactive:zones).Append(zone);
    }
    response.SetNamedValue(L"zones",zones);
    if (legacy) response.SetNamedValue(L"inactiveZones",inactive);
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
        if (!legacy) {
            result+=L",\"sizeBytes\":";
            result+=std::to_wstring(f.size);
            result+=L",\"createdUtc\":";
            appendTime(result,f.created);
            result+=L",\"modifiedUtc\":";
            appendTime(result,f.modified);
        }
        result+=L",\"zone\":";
        result+=std::to_wstring(targets[i].id);
        result+=L",\"position\":";
        result+=std::to_wstring(targets[i].position);
        result+=L",\"assignedZone\":";
        const auto stored=m.assigned.find(f.path);
        result+=std::to_wstring(stored==m.assigned.end()?0:stored->second);
        result+=L'}';
        if (result.size()>maxReplyBytes) throw Invalid{L"桌面清单过大。"};
    }
    result+=L"]}";
    const int bytes=WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,result.data(),int(result.size()),nullptr,0,nullptr,nullptr);
    if (!bytes || size_t(bytes)>maxReplyBytes) throw Invalid{L"桌面清单编码无效或过大。"};
    return result;
}

std::wstring title(const winrt::hstring& text) {
    const std::wstring name(text);
    if (name.size()>36 || name.find_first_not_of(L" \u00a0\u3000")==name.npos ||
        std::ranges::any_of(name,[](wchar_t c){return c<32 || c==127;}) ||
        !WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,name.data(),int(name.size()),nullptr,0,nullptr,nullptr))
        throw Invalid{L"分区名不能为空、包含控制字符或超过 36 个编码单元。"};
    return name;
}

struct Edit {
    JsonObject entry;
    int id;
    std::wstring name;
};

// 先对照原清单解释所有编号和名称。删除腾出的编号可以复用，但不能让同一计划
// 中的第二条指令意外改到替代它的新分区，重命名也不改变后续条目的匹配对象。
std::vector<Edit> prepare(Model& m,const JsonArray& entries) {
    std::set<int> touched,removed;
    std::map<std::wstring,bool> creating;
    std::vector<Edit> edits;
    for (const auto& item:entries) {
        const auto entry=item.GetObject();
        fields(entry,{L"id",L"name",L"create",L"rename",L"remove",L"merged",L"items",
                      L"folded",L"sort",L"descending",L"bounds"});
        int id{};
        std::wstring name;
        if (entry.HasKey(L"id")) {
            id=integer(entry.GetNamedNumber(L"id"),1,64);
            if (entry.HasKey(L"create")) throw Invalid{L"新建分区不能指定编号。"};
            if (!m.zones.contains(id) || (!m.autoZones && id<otherZone))
                throw Invalid{L"找不到可用的指定分区，请重新读取清单。"};
            if (entry.HasKey(L"name") && m.ZoneTitle(id)!=entry.GetNamedString(L"name"))
                throw Invalid{L"分区名称与编号不一致。"};
            if (entry.HasKey(L"merged") && id>=otherZone)
                throw Invalid{L"只能将前四个内置分类并入其他或恢复。"};
            if (m.zones.at(id).merged && !entry.HasKey(L"merged"))
                throw Invalid{L"请先恢复已合并的分区。"};
            if (entry.HasKey(L"rename")) {
                if (!m.autoZones && id==otherZone) throw Invalid{L"未分区不能改名。"};
                name=title(entry.GetNamedString(L"rename"));
            }
        } else {
            if (entry.HasKey(L"rename") || entry.HasKey(L"remove") || entry.HasKey(L"merged"))
                throw Invalid{L"重命名、删除或合并分区时必须指定编号。"};
            name=title(entry.GetNamedString(L"name"));
            const bool create=entry.HasKey(L"create");
            if (create && !entry.GetNamedBoolean(L"create")) throw Invalid{L"新建标记必须为真。"};
            if (!create) for (const auto& [key,z]:m.zones) if (key>=firstCustom && z.title==name) {
                if (id) throw Invalid{L"存在同名自定义分区，请使用编号。"};
                id=key;
            }
            if (!id) {
                const auto [it,unique]=creating.emplace(name,create);
                if (!unique && !(create && it->second)) throw Invalid{L"请合并同名分区的修改。"};
            }
        }
        if (id && !touched.insert(id).second) throw Invalid{L"请将同一分区的修改放在一条记录内。"};
        if (entry.HasKey(L"remove")) {
            fields(entry,{L"id",L"name",L"remove"});
            if (id<firstCustom || !entry.GetNamedBoolean(L"remove"))
                throw Invalid{L"删除标记必须为真且仅能删除自定义分区。"};
            removed.insert(id);
        } else {
            if (edits.size()>=64) throw Invalid{L"分区已达上限。"};
            edits.push_back({entry,id,std::move(name)});
        }
    }
    // 和手动删除一样清除相关归类，包括暂时不在桌面的项目。文件系统始终不参与。
    if (!removed.empty()) {
        for (int id:removed) m.zones.erase(id);
        std::erase_if(m.assigned,[&](const auto& pair){return removed.contains(pair.second);});
    }
    for (auto& edit:edits) {
        if (!edit.id) {
            edit.id=m.AddZone(std::move(edit.name));
            if (!edit.id) throw Invalid{L"分区已达上限。"};
        } else if (edit.entry.HasKey(L"rename")) m.zones.at(edit.id).title=std::move(edit.name);
    }
    return edits;
}

void patch(Model& m,const JsonObject& plan) {
    fields(plan,{L"showZones",L"autoZones",L"zoneStyle",L"zoneDensity",L"zoneCounts",L"foldAll",L"arrange",L"zones",L"unassign"});
    if (plan.HasKey(L"showZones")) m.SetPreference(&Model::showZones,plan.GetNamedBoolean(L"showZones"));
    if (plan.HasKey(L"autoZones")) m.autoZones=plan.GetNamedBoolean(L"autoZones");
    if (plan.HasKey(L"zoneCounts")) m.zoneCounts=plan.GetNamedBoolean(L"zoneCounts");
    if (plan.HasKey(L"zoneStyle")) {
        const auto style=std::ranges::find(styles,plan.GetNamedString(L"zoneStyle"));
        if (style==std::end(styles)) throw Invalid{L"分区外观无效。"};
        m.zoneStyle=ZoneStyle(style-styles);
    }
    if (plan.HasKey(L"zoneDensity")) {
        const auto density=std::ranges::find(densities,plan.GetNamedString(L"zoneDensity"));
        if (density==std::end(densities)) throw Invalid{L"分区尺寸密度无效。"};
        m.zoneDensity=ZoneDensity(density-densities);
    }
    std::vector<Edit> edits;
    if (plan.HasKey(L"zones")) edits=prepare(m,plan.GetNamedArray(L"zones"));
    // 全局操作包含本次新建、已合并和已暂停的分区，单项设置可覆盖全局结果。
    if (plan.HasKey(L"arrange")) {
        if (!plan.GetNamedBoolean(L"arrange")) throw Invalid{L"自动排列标记必须为真。"};
        m.Arrange();
    }
    if (plan.HasKey(L"foldAll")) {
        const bool folded=plan.GetNamedBoolean(L"foldAll");
        for (auto& [id,z]:m.zones) z.folded=folded;
    }
    // 按路径索引当前快照。批量移动时与手动归类使用同一规则，最后仅排序一次。
    std::unordered_map<std::wstring_view,int> available;
    if (plan.HasKey(L"unassign") || std::ranges::any_of(edits,[](const Edit& e){return e.entry.HasKey(L"items");})) {
        available.reserve(m.files.size());
        for (const auto& file:m.files) available.emplace(file.path,category(file));
    }
    auto assign=[&](const JsonArray& items,int id) {
        for (const auto& item:items) {
            const std::wstring path(item.GetString());
            // 精确匹配快照中的完整路径，不展开通配符、相对路径、变量或外部链接。
            const auto it=available.find(path);
            if (path.size()>4080 || it==available.end())
                throw Invalid{L"项目不在桌面清单中、路径过长或被重复指定。"};
            if (!id || id==it->second) m.assigned.erase(path);
            else m.assigned.insert_or_assign(path,id);
            available.erase(it);
        }
    };
    if (plan.HasKey(L"unassign")) assign(plan.GetNamedArray(L"unassign"),0);
    for (const auto& edit:edits) {
        const auto& entry=edit.entry;
        const int id=edit.id;
        auto& z=m.zones.at(id);
        if (entry.HasKey(L"merged")) z.merged=entry.GetNamedBoolean(L"merged");
        if (entry.HasKey(L"items")) {
            if (z.merged) throw Invalid{L"不能将项目移入已合并的分区。"};
            if (!m.autoZones && id==otherZone) throw Invalid{L"移回未分区请使用取消归类字段。"};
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

JsonObject ZoneSnapshot(const Model& m) {
    return JsonObject::Parse(snapshot(m));
}

void PatchZones(Model& m,const JsonObject& plan) {
    try {
        patch(m,plan);
    } catch (const winrt::hresult_error&) {
        throw Invalid{L"分区计划缺少必填字段或字段类型不正确。"};
    }
}

Result Failure(int code,const wchar_t* message) {
    // 系统文件名约束等提示包含引号与反斜杠，失败结果也必须能直接解析。
    return {code,"{\"ok\":false,\"code\":"+std::to_string(code)+",\"error\":"+
        winrt::to_string(JsonValue::CreateStringValue(message).Stringify())+"}"};
}

namespace {
size_t jsonMembers(std::string_view json) {
    size_t count=0;
    bool quoted=false;
    for (size_t i=0;i<json.size();++i) {
        if (quoted && json[i]=='\\') ++i;
        else if (json[i]=='"') quoted=!quoted;
        else if (!quoted && json[i]==':') ++count;
    }
    return count;
}
}
Result Evaluate(Model& current,const std::wstring& settings,Operation op,std::string_view bytes) {
    try {
        if (op==Operation::List) {
            if (!bytes.empty()) return Failure(2,L"列出桌面时无需计划。");
            return {0,winrt::to_string(snapshot(current,&op))};
        }
        if (op!=Operation::Preview && op!=Operation::Apply) return Failure(2,L"未识别的操作。");
        if (bytes.starts_with("\xef\xbb\xbf")) bytes.remove_prefix(3);
        if (bytes.empty() || bytes.size()>maxPlanBytes || bytes.find('\0')!=bytes.npos ||
            !MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,bytes.data(),int(bytes.size()),nullptr,0))
            return Failure(3,L"请提供有效且大小不超过 1 兆字节的计划。");
        auto plan=JsonObject::Parse(winrt::to_hstring(bytes));
        if (jsonMembers(bytes)!=jsonMembers(winrt::to_string(plan.Stringify())))
            return Failure(3,L"计划包含重复字段，请为每个字段仅保留一个值。");
        if (plan.GetNamedNumber(L"version")!=1) return Failure(3,L"计划版本应为 1。");
        plan.Remove(L"version");
        if (plan.HasKey(L"ifRevision")) {
            if (plan.GetNamedString(L"ifRevision")!=ZoneRevision(current))
                return Failure(6,L"清单已变化，请重新读取并核对。");
            plan.Remove(L"ifRevision");
        }
        // 一次归类、一次落盘。保留其他模块尚未保存的偏好，失败时不触碰运行中的视图。
        Model next=current;
        PatchZones(next,plan);
        auto result=winrt::to_string(snapshot(next,&op));
        if (op==Operation::Apply) {
            if (!next.Save(settings)) return Failure(4,L"无法保存分区设置。");
            if (plan.HasKey(L"showZones")) current.SetPreference(&Model::showZones,next.showZones);
            current.autoZones=next.autoZones;
            current.zoneCounts=next.zoneCounts;
            current.zoneStyle=next.zoneStyle;
            current.zoneDensity=next.zoneDensity;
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
