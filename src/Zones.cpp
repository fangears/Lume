#include "ZoneSnap.h"
#include "Preferences.h"
#include "Services/SafeText.h"
#include <shlwapi.h>
#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cwchar>

namespace lume {
namespace {
constexpr int gap=zoneGap;
constexpr std::wstring_view sortKeys[]{L"Default",L"Name",L"Type",L"Modified",L"Created",L"Size"};
static_assert(std::size(sortKeys)==size_t(ZoneSort::Size)+1);
int columns(int width,int cellW) { return std::max(1,(width-20)/cellW); }

int zoneTop(const Model& m) {
    // 仅在用户打开管理工具栏时临时让位，普通桌面不预留工具栏高度。
    return m.overlay?m.BoardBounds().bottom()+gap:ZoneTopInset(m.width);
}

void makeRoomForToolbar(const Model& m,std::vector<Layout>& layouts) {
    // 手动排好的整列临时下移时，不能让第一行盖住下一行的标题。
    // 只推开原来上下分离的分区，不改变用户主动重叠的其他位置和保存顺序。
    struct Entry {int top;Box* box;};
    std::vector<Entry> rows;
    rows.reserve(layouts.size());
    const int top=ZoneTopInset(m.width);
    const int bottom=m.ClampZone({0,0,m.width,m.height}).bottom();
    for (auto& l:layouts)
        rows.push_back({std::clamp(m.zones.at(l.zone).placement.y,top,l.bounds.y),&l.bounds});
    std::ranges::sort(rows,{},&Entry::top);
    for (size_t i=0;i<rows.size();++i) {
        const auto [old,a]=rows[i];
        if (a->y==old) continue;
        for (size_t j=i+1;j<rows.size();++j) {
            const auto [next,b]=rows[j];
            const int distance=next-old-a->h;
            if (distance<0 || b->x>=a->right() || b->right()<=a->x) continue;
            b->y=std::max(b->y,std::min(bottom-b->h,a->bottom()+std::min(gap,distance)));
        }
    }
}

int category(const DesktopItem& file) {
    for (int id=1;id<firstCustom;++id)
        if (categories[id]==file.category) return id;
    return otherZone;
}

// 仅重排分区持有的索引。打开文件、拖放和其他分区始终引用原始快照。
void sortZone(Zone& zone,const std::vector<DesktopItem>& files) {
    const auto [key,descending]=zone.order;
    if (key==ZoneSort::Default) {
        std::ranges::sort(zone.files);
        if (descending) std::ranges::reverse(zone.files);
        return;
    }
    auto compare=[](std::uint64_t a,std::uint64_t b) {return int(a>b)-int(a<b);};
    std::ranges::sort(zone.files,[&](int one,int two) {
        const auto& a=files[one];
        const auto& b=files[two];
        int result=0;
        switch (key) {
        case ZoneSort::Name: result=StrCmpLogicalW(a.name.c_str(),b.name.c_str());break;
        case ZoneSort::Type:
        case ZoneSort::Size: {
            const bool dirA=a.category==categories[1],dirB=b.category==categories[1];
            // 类型排序时先列出文件夹。文件夹没有单个文件的长度，按大小时单独排在末尾。
            if (dirA!=dirB) return key==ZoneSort::Type?dirA:dirB;
            if (!dirA) result=key==ZoneSort::Size?compare(a.size,b.size):
                _wcsicmp(PathFindExtensionW(a.path.c_str()),PathFindExtensionW(b.path.c_str()));
            break;
        }
        case ZoneSort::Modified: result=compare(a.modified,b.modified);break;
        case ZoneSort::Created: result=compare(a.created,b.created);break;
        default:break;
        }
        if (result) return descending?result>0:result<0;
        // 同值按自然名称，个人桌面和公共桌面的同名项再用完整路径稳定区分。
        if (key!=ZoneSort::Name) result=StrCmpLogicalW(a.name.c_str(),b.name.c_str());
        return result?result<0:a.path<b.path;
    });
}

bool validName(const std::wstring& text) {
    return !text.empty() && text.size()<=36 && text.find_first_not_of(L" \t")!=text.npos &&
        text::Safe(text);
}

bool validRecord(std::wstring_view text) {
    return text::ValidUtf16(text) && text.find_first_of(L"\r\n\t")==text.npos;
}

bool encodeUtf8(std::wstring_view wide,std::string& out) {
    if (wide.empty()) return true;
    const int bytes=WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,wide.data(),int(wide.size()),nullptr,0,nullptr,nullptr);
    if (bytes<=0) return false;
    const size_t offset=out.size();
    out.resize(offset+size_t(bytes));
    if (WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,wide.data(),int(wide.size()),out.data()+offset,bytes,nullptr,nullptr)!=bytes) {
        out.resize(offset);
        return false;
    }
    return true;
}

} // namespace

Model::Model() {
    ResetZones();
}

void Model::ResetZones() {
    zones.clear();
    assigned.clear();
    for (int id=1;id<firstCustom;++id)
        zones.emplace(id,Zone{id,std::wstring(categories[id])});
}

std::wstring Model::ZoneTitle(int id) const {
    // 手动模式借用兜底分区列出尚未整理的项目，不覆盖用户为「其他」起的名字。
    return !autoZones && id==otherZone?L"未分区":zones.at(id).title;
}

bool Zone::Browse(int step) {
    if (!folded || files.empty() || !step) return false;
    const int count=static_cast<int>(files.size());
    if (browse<0) browse=step>0?0:count-1;
    else browse=((browse+step%count)%count+count)%count;
    return true;
}

void Model::Classify() {
    for (auto& [id,zone]:zones) {zone.files.clear();zone.browse=-1;}
    for (int i=0;i<static_cast<int>(files.size());++i) {
        const auto it=assigned.find(files[i].path);
        // 暂停自动分类时保留历史规则，只有用户明确分配给自定义分区的项目单独显示。
        const bool manual=it!=assigned.end() && (autoZones || it->second>=firstCustom) && zones.contains(it->second);
        auto& dest=zones.at(manual?it->second:(autoZones?category(files[i]):otherZone));
        (dest.merged?zones.at(otherZone):dest).files.push_back(i);
    }
    for (auto& [id,zone]:zones) {
        // 后台扫描已经生成默认顺序，不在界面线程重复排序。
        if (zone.order.key!=ZoneSort::Default) sortZone(zone,files);
        else if (zone.order.descending) std::ranges::reverse(zone.files);
    }
}

bool Model::SetZoneOrder(int id,ZoneOrder next) {
    const auto it=zones.find(id);
    if (it==zones.end() || it->second.order==next || size_t(next.key)>=std::size(sortKeys)) return false;
    auto& zone=it->second;
    zone.order=next;
    zone.offset=0;
    zone.browse=-1;
    sortZone(zone,files);
    return true;
}

int Model::AddZone(std::wstring name) {
    if (!validName(name) || zones.size()>=64) return 0;
    int id=firstCustom;
    while (zones.contains(id)) ++id;
    zones.emplace(id,Zone{id,std::move(name)});
    return id;
}
bool Model::RemoveZone(int id) {
    if (id<firstCustom || !zones.erase(id)) return false;
    std::erase_if(assigned,[=](const auto& pair){return pair.second==id;});
    Classify();
    return true;
}

bool Model::MergeCategory(int id,bool merge) {
    // 内置分类仍要接收新文件。保留它的规则，恢复时不影响用户在此期间移走的文件。
    if (!autoZones || id<=0 || id>=otherZone || zones.at(id).merged==merge) return false;
    zones.at(id).merged=merge;
    Classify();
    return true;
}

bool Model::Assign(const std::wstring& path,int target) {
    auto it=std::find_if(files.begin(),files.end(),[&](const auto& f){return f.path==path;});
    if (it==files.end() || (target && (!zones.contains(target) || zones.at(target).merged))) return false;
    if (!autoZones && target && target<otherZone) return false;
    if (!target || (autoZones?category(*it):otherZone)==target) assigned.erase(path);
    else assigned.insert_or_assign(path,target);
    if (target) zones.at(target).folded=false;
    Classify();
    return true;
}
void Model::Arrange() {
    for (auto& [id,zone]:zones) zone.placement={};
}

ZoneMetric Model::ZoneMetrics() const {
    const bool compact=zoneDensity==ZoneDensity::Compact ||
        (zoneDensity==ZoneDensity::Auto && (width<1360 || height<760));
    if (compact) return {38,66,10,68,176,308,28,13,28,36,true};
    return {44,74,12,78,196,348,32,14,30,41,false};
}

Box Model::ClampZone(Box rect,bool folded) const {
    const auto zm=ZoneMetrics();
    const int w=std::max(1,width-24);
    const int top=zoneTop(*this);
    const int h=std::max(1,height-top-(!showDock || dockBottom>height?12:74));
    rect.w=std::clamp(rect.w,std::min(w,zm.minW),w);
    rect.h=std::clamp(rect.h,std::min(h,zm.header+zm.row+zm.foot),h);
    rect.x=std::clamp(rect.x,12,12+w-rect.w);
    // 叠放时只需让标题留在工作区内。保留完整高度，展开时重新约束位置。
    rect.y=std::clamp(rect.y,top,top+h-(folded?std::min(h,zm.header):rect.h));
    return rect;
}

Layout Model::ZoneView(Zone& zone,Box rect) const {
    const auto zm=ZoneMetrics();
    Layout out;
    const int id=out.zone=zone.id;
    out.bounds=rect;
    out.count=static_cast<int>(zone.files.size());
    out.collapsed=zone.folded;
    if (out.collapsed) out.bounds.h=zm.header;
    const int w=rect.w,h=rect.h;
    const int cols=columns(w,zm.cellW);
    out.buttons.reserve(zone.folded?3:11+std::min(out.count,cols*(h/zm.row+2)));
    // 标题按钮先命中，边框和圆角次之，标题其余区域都能拖动。叠放仍可单击展开。
    const int btn=zm.buttonSize,btnY=(zm.header-btn)/2;
    out.buttons.push_back({{w-btn-8,btnY,btn,btn},Action::Fold,id,zone.folded?L"展开分区":L"折叠分区"});
    out.buttons.push_back({{w-2*btn-10,btnY,btn,btn},Action::Menu,id,L"分区操作"});
    if (!zone.folded) {
        constexpr int edge=7,corner=16;
        auto resize=[&](int hit,Box area) {
            out.buttons.push_back({area,Action::Resize,hit,L"拖动调整大小"});
        };
        // 侧边位于文件视口之外，四角加宽以覆盖圆角内侧，右下仍对应原有抓手。
        resize(HTBOTTOMRIGHT,{w-corner,h-zm.foot,corner,zm.foot});
        resize(HTBOTTOMLEFT,{0,h-zm.foot,corner,zm.foot});
        resize(HTTOPLEFT,{0,0,corner,corner});
        resize(HTTOPRIGHT,{w-corner,0,corner,corner});
        resize(HTLEFT,{0,corner,edge,h-corner-zm.foot});
        resize(HTRIGHT,{w-edge,corner,edge,h-corner-zm.foot});
        resize(HTTOP,{corner,0,w-2*corner,edge});
        resize(HTBOTTOM,{corner,h-edge,w-2*corner,edge});
    }
    out.buttons.push_back({{0,0,w,zm.header},Action::Move,id,
        zone.folded?L"滚动浏览叠放，单击展开":L"拖动标题移动分区，双击折叠"});
    if (zone.folded) return out;
    out.viewport={10,zm.header,w-20,h-zm.header-zm.foot};
    out.columns=cols;
    const int cell=out.viewport.w/cols;
    const int left=(w-cols*cell)/2;
    const int rows=(out.count+cols-1)/cols;
    if (zone.browse>=0 && zone.browse<out.count) {
        zone.offset=(zone.browse/cols)*zm.row;
        zone.browse=-1;
    }
    out.maxOffset=std::max(0,rows*zm.row-out.viewport.h);
    out.offset=zone.offset=std::clamp(zone.offset,0,out.maxOffset);
    const int first=(zone.offset/zm.row)*cols;
    const int end=std::min(out.count,((zone.offset+out.viewport.h+zm.row-1)/zm.row)*cols);
    for (int n=first;n<end;++n) {
        int i=zone.files[n];
        Box b{left+n%cols*cell,zm.header+(n/cols)*zm.row-zone.offset,cell-1,zm.row-1};
        out.buttons.push_back({b,Action::File,i,files[i].name});
    }
    return out;
}

std::vector<Layout> Model::Zones(bool boundsOnly) {
    const auto zm=ZoneMetrics();
    std::vector<Layout> result;
    // 自动分区靠预览列的对面排列，已经拖动过的分区保留原坐标。
    const bool mirror=!stageMode || !StageOnRight(0);
    std::vector<Box> used;
    std::vector<Zone*> automatic;
    result.reserve(zones.size());
    used.reserve(zones.size());
    automatic.reserve(zones.size());
    auto place=[&](Zone& zone, Box rect) {
        // 拖动结束时可以只预演位置，不创建文件按钮，也不改变滚动或叠放浏览状态。
        if (boundsOnly) {
            auto& layout=result.emplace_back();
            layout.zone=zone.id;
            layout.bounds=rect;
            layout.collapsed=zone.folded;
            if (zone.folded) layout.bounds.h=zm.header;
        } else result.push_back(ZoneView(zone,rect));
        return result.back().bounds;
    };
    auto occupy=[&](Box taken) {
        if (mirror) taken.x=width-taken.right();
        used.insert(std::ranges::lower_bound(used,taken.y,{},&Box::y),taken);
        return taken;
    };
    const int placeholder=autoZones?(zones.at(1).merged?otherZone:1):0;
    for (auto& [id,zone]:zones) {
        if (zone.merged || (id<firstCustom && zone.files.empty() && !(files.empty() && id==placeholder))) continue;
        if (zone.placement.w) place(zone,ClampZone(zone.placement,zone.folded));
        else automatic.push_back(&zone);
    }
    if (overlay && result.size()>1) makeRoomForToolbar(*this,result);
    if (automatic.empty()) return result;
    for (const auto& l:result) occupy(l.bounds);
    const int sideInset=ZoneSideInset(width),top=zoneTop(*this);
    const int bottom=height-(!showDock || dockBottom>height?16:76);
    const int available=std::max(1,bottom-top);
    // 开启台前调度并预留侧栏时，自动排布避让侧栏安全区，避免分区与预览卡片重叠。
    const int safeLeft=std::max(sideInset,stageMode && stageInsetLeft?stageInsetLeft+gap:0);
    const int safeRight=width-std::max(sideInset,stageMode && stageInsetRight?stageInsetRight+gap:0);
    int left=mirror?width-safeRight:safeLeft;
    int limit=mirror?width-safeLeft:safeRight;
    if (limit-left<zm.minW) {
        left=sideInset;
        limit=width-sideInset;
    }
    const int usableW=std::max(1,limit-left);
    const int minW=std::min(usableW,zm.minW);
    const int wBudget=std::clamp(usableW*30/100,minW,zm.maxW);
    const int maxRowsByHeight=available<520?2:available<800?3:4;
    const int halfAvailable=std::max(zm.header+zm.foot+zm.row,(available-gap)/2);
    const int maxAutoH=std::min({available,halfAvailable,zm.header+zm.foot+maxRowsByHeight*zm.row});
    auto estimateHeight=[&](const Zone& z,int cols) {
        if (z.folded) return zm.header;
        const int rows=std::clamp((static_cast<int>(z.files.size())+cols-1)/cols,1,maxRowsByHeight);
        return std::min(maxAutoH,zm.header+zm.foot+rows*zm.row);
    };
    const int probeCols=columns(wBudget,zm.cellW);
    int totalHeight=0;
    for (const auto* zone:automatic) totalHeight+=estimateHeight(*zone,probeCols)+gap;
    const int neededLanes=std::max(1,(totalHeight+available-1)/available);
    const int maxLanes=std::max(1,(usableW+gap)/(minW+gap));
    const int lanes=std::clamp(neededLanes,1,std::min<int>(static_cast<int>(automatic.size()),maxLanes));
    const int w=std::clamp(std::min(wBudget,(usableW+gap)/lanes-gap),minW,wBudget);
    const int cols=columns(w,zm.cellW);
    const int edgeLimit=std::max(limit,left+minW);
    std::vector<int> xs{left};
    xs.reserve(zones.size()+1);
    auto addColumn=[&](int x) {
        if (x+minW>edgeLimit) return;
        const auto pos=std::ranges::lower_bound(xs,x);
        if (pos==xs.end() || *pos!=x) xs.insert(pos,x);
    };
    auto beside=[&](Box b) {
        addColumn(b.right()+gap);
        // 旧布局的手动分区距默认列可能只差几像素，借用外侧留白补足间距。
        const int x=b.x-w-gap;
        if (x>=12 && x<left && left-x<=gap) addColumn(x);
    };
    for (auto b:used) beside(b);
    int stride=0;
    for (auto* zone:automatic) {
        const int pref=estimateHeight(*zone,cols);
        const int minimum=zone->folded?zm.header:std::min(available,zm.header+zm.foot+zm.row);
        Box best{};
        int bestScore=-1;
        // 同一列的每段空白只需考察最上端。按纵坐标顺次扫过占用区，
        // 找到首个满尺寸位置就停止，不重复枚举行列组合和重叠测试。
        for (auto x:xs) {
            const int span=std::min(w,edgeLimit-x);
            if (span<minW || bestScore>=span*pref) break;
            int y=top;
            auto consider=[&](int end) {
                if (end-y<minimum) return;
                const int h=zone->folded?zm.header:std::min(pref,end-y);
                const int score=(zone->folded?pref:h)*span;
                if (score>bestScore) {best={x,y,span,h};bestScore=score;}
            };
            for (const auto& b:used) {
                if (x>=b.right()+gap || x+span+gap<=b.x) continue;
                consider(std::min(bottom,b.y-gap));
                y=std::max(y,b.bottom()+gap);
                if (y+minimum>bottom || bestScore>=span*pref) break;
            }
            if (bestScore<span*pref) consider(bottom);
        }
        if (bestScore<0) {
            // 极窄屏或大量分区时错开标题，优先限制在安全区与单行高度内，仍能拖出或从菜单定位。
            best=ClampZone({left+stride,top+stride,w,std::min(pref,zm.header+zm.foot+zm.row)});
            stride+=32;
        }
        auto mirrored=best;
        if (mirror) mirrored.x=width-best.right();
        const auto bounds=place(*zone,mirrored);
        beside(occupy(bounds));
    }
    return result;
}

void Model::Suspend(Switch key) {
    if (!(this->*key)) return;
    suspended_.push_back(key);
    this->*key=false;
}

bool Model::SetPreference(Switch key,bool enabled) {
    const bool resumed=std::erase(suspended_,key)!=0;
    const bool changed=(this->*key)!=enabled;
    this->*key=enabled;
    return resumed || changed;
}

bool Model::Preferred(Switch key) const {
    return this->*key || std::ranges::find(suspended_,key)!=suspended_.end();
}

void Model::ResetDefaults(ResetMode mode) {
    suspended_.clear();
    settingsReadFailed_=false;
    for (const auto& option:preferences) this->*option.value=option.defaultValue;
    for (const auto& flag:layoutFlags) this->*flag.value=flag.defaultValue;
    zoneStyle=ZoneStyle::Frosted;
    zoneDensity=ZoneDensity::Auto;
    dockStyle=DockStyle::Frosted;
    dockZoom=defaultDockZoom;
    missionKeys=defaultMissionKeys;
    if (mode==ResetMode::Full) {
        extensions_.clear();
        ResetZones();
        useFullWidth.clear();
        stageSides.clear();
        pins.clear();
        firstDock=0;
    }
    UpdatePrimaryDock();
    Classify();
}

// 保留原有格式，旧版本可忽略新增的常驻记录。不保存窗口标题或启动参数。
bool Model::Save(const std::wstring& path) const {
    if (path.empty() || settingsReadFailed_) return false;
    std::string utf8("\xef\xbb\xbf",3);
    utf8.reserve(4096);
    auto append=[&](std::wstring_view line) {
        return encodeUtf8(line,utf8);
    };
    wchar_t line[512]{};
    auto format=[&](const wchar_t* fmt,auto... args) {
        const int n=swprintf_s(line,fmt,args...);
        return n>0 && append({line,size_t(n)});
    };
    if (!format(L"Lume-2 %d %d %d\r\n",Preferred(&Model::hideTaskbar),Preferred(&Model::showZones),
                Preferred(&Model::stageMode))) return false;
    if (!format(L"ZoneMode\t%ls\r\n",autoZones?L"Automatic":L"Manual")) return false;
    // 新布局中 80 也是用户可以主动指定的普通纵坐标。
    if (!append(L"ZoneTop\tAdaptive\r\n")) return false;
    // 仅写出与默认值不同的开关项，兼容旧版布局读取。
    for (const auto& option:preferences) {
        const bool current=Preferred(option.value);
        if (current!=option.defaultValue && !format(current?L"On\t%ls\r\n":L"Off\t%ls\r\n",option.name))
            return false;
    }
    for (size_t i=0;i<missionKeys.size();++i) {
        const auto& key=missionKeys[i];
        if (key!=defaultMissionKeys[i] &&
            !format(L"%ls\t%02X%02X\r\n",i?L"MissionCurrent":L"MissionAll",key.modifiers,key.key)) return false;
    }
    if (zoneStyle!=ZoneStyle::Frosted &&
        !format(L"ZoneStyle\t%ls\r\n",zoneStyle==ZoneStyle::Light?L"Light":L"Dark")) return false;
    if (zoneDensity!=ZoneDensity::Auto &&
        !format(L"ZoneDensity\t%ls\r\n",zoneDensity==ZoneDensity::Compact?L"Compact":L"Standard")) return false;
    if (dockStyle!=DockStyle::Frosted &&
        !format(L"DockStyle\t%ls\r\n",dockStyle==DockStyle::Transparent?L"Transparent":L"Opaque")) return false;
    if (dockZoom!=defaultDockZoom && !format(L"DockZoom\t%d\r\n",dockZoom)) return false;
    for (const auto display:useFullWidth)
        if (!format(L"W\t%016llX\r\n",display)) return false;
    for (const auto& [key,side]:stageSides)
        if (!format(L"%ls\t%016llX\r\n",side==StageSide::Right?L"Right":L"Left",key)) return false;
    for (const auto& pin:pins) {
        const auto& t=pin.target;
        if (!validRecord(t.appId) || !validRecord(t.path) || !validRecord(t.name)) continue;
        if (!append(L"P\t") || !append(t.appId) || !append(L"\t") || !append(t.path) ||
            !append(L"\t") || !append(t.name) || !append(L"\r\n")) return false;
    }
    for (const auto& [id,z]:zones) {
        if (!validRecord(z.title)) continue;
        auto b=z.placement;
        if (!format(L"Z %d %d %d %d %d %d\t",id,z.folded,b.x,b.y,b.w,b.h) ||
            !append(z.title) || !append(L"\r\n")) return false;
        if (z.merged && !format(L"Merged\t%d\r\n",id)) return false;
        if (z.order!=ZoneOrder{} && size_t(z.order.key)<std::size(sortKeys) &&
            !format(L"Sort %d %d\t%ls\r\n",id,z.order.descending,sortKeys[size_t(z.order.key)].data())) return false;
    }
    for (const auto& [key,id]:assigned) {
        if (!validRecord(key)) continue;
        if (!format(L"F %d\t",id) || !append(key) || !append(L"\r\n")) return false;
    }
    for (const auto& extension:extensions_)
        if (!append(extension) || !append(L"\r\n")) return false;
    const std::wstring temp=path+L".tmp";
    const HANDLE file=CreateFileW(temp.c_str(),GENERIC_WRITE,0,nullptr,CREATE_ALWAYS,
                                  FILE_ATTRIBUTE_NORMAL|FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
    if (file==INVALID_HANDLE_VALUE) return false;
    bool ok=true;
    for (size_t offset=0;offset<utf8.size();) {
        DWORD written{};
        const auto chunk=static_cast<DWORD>(std::min<size_t>(utf8.size()-offset,1u<<20));
        if (!WriteFile(file,utf8.data()+offset,chunk,&written,nullptr) || !written) {ok=false;break;}
        offset+=written;
    }
    if (ok) ok=FlushFileBuffers(file)!=FALSE;
    if (!CloseHandle(file)) ok=false;
    if (!ok || !MoveFileExW(temp.c_str(),path.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(temp.c_str());
        return false;
    }
    return true;
}
bool Model::Load(const std::wstring& path) {
    // 保护随模型副本传递，桌面计划、自动化命令和普通保存均不能覆盖未读出的配置。
    settingsReadFailed_=true;
    if (path.empty()) return false;
    FILE* f{};
    constexpr DWORD delays[]{30,70,150};
    for (size_t i=0;;++i) {
        const auto error=_wfopen_s(&f,path.c_str(),L"rt, ccs=UTF-8");
        if (!error && f) break;
        if (error==EACCES && i<std::size(delays)) {Sleep(delays[i]);continue;}
        if (error==ENOENT && GetFileAttributesW(path.c_str())==INVALID_FILE_ATTRIBUTES &&
            GetLastError()==ERROR_FILE_NOT_FOUND) settingsReadFailed_=false;
        return false;
    }
    wchar_t text[4096]{};
    int hide{},show{},stage{};
    if (!fgetws(text,4096,f) || swscanf_s(text,L"Lume-2 %d %d %d",&hide,&show,&stage)<2) {
        fclose(f);
        return false;
    }
    suspended_.clear();
    extensions_.clear();
    hideTaskbar=hide!=0;
    showZones=show!=0;
    stageMode=stage==1;
    bool modeSaved=false,adaptiveTop=false;
    autoZones=false;
    for (const auto& option:preferences) this->*option.value=option.defaultValue;
    zoneStyle=ZoneStyle::Frosted;
    zoneDensity=ZoneDensity::Auto;
    dockStyle=DockStyle::Frosted;
    dockZoom=defaultDockZoom;
    missionKeys=defaultMissionKeys;
    ResetZones();
    useFullWidth.clear();
    stageSides.clear();
    pins.clear();
    while (fgetws(text,4096,f)) {
        if (!wcschr(text,L'\n') && !feof(f)) {
            while (fgetws(text,4096,f) && !wcschr(text,L'\n')) {}
            continue;
        }
        auto start=wcschr(text,L'\t');
        if (!start) continue;
        *start++=0;
        start[wcscspn(start,L"\r\n")]=0;
        int id{},folded{},descending{};
        Box b;
        if (!wcscmp(text,L"Off") || !wcscmp(text,L"On")) {
            const bool enabled=text[1]==L'n';
            const auto option=std::ranges::find(preferences,std::wstring_view(start),&Preference::name);
            if (option!=std::end(preferences)) this->*option->value=enabled;
            else if (*start) extensions_.push_back(std::wstring(text)+L'\t'+start);
        } else if (!wcscmp(text,L"MissionAll") || !wcscmp(text,L"MissionCurrent")) {
            missionKeys[!wcscmp(text,L"MissionCurrent")].Parse(start);
        } else if (!wcscmp(text,L"ZoneMode")) {
            if (!wcscmp(start,L"Automatic") || !wcscmp(start,L"Manual")) {
                modeSaved=true;
                autoZones=!wcscmp(start,L"Automatic");
            }
        } else if (!wcscmp(text,L"ZoneTop")) {
            adaptiveTop=!wcscmp(start,L"Adaptive");
        } else if (!wcscmp(text,L"ZoneStyle")) {
            if (!wcscmp(start,L"Light")) zoneStyle=ZoneStyle::Light;
            else if (!wcscmp(start,L"Dark")) zoneStyle=ZoneStyle::Dark;
        } else if (!wcscmp(text,L"ZoneDensity")) {
            if (!wcscmp(start,L"Compact")) zoneDensity=ZoneDensity::Compact;
            else if (!wcscmp(start,L"Standard")) zoneDensity=ZoneDensity::Standard;
        } else if (!wcscmp(text,L"DockStyle")) {
            if (!wcscmp(start,L"Transparent")) dockStyle=DockStyle::Transparent;
            else if (!wcscmp(start,L"Opaque")) dockStyle=DockStyle::Opaque;
        } else if (!wcscmp(text,L"DockZoom")) {
            wchar_t* end{};
            const auto zoom=wcstol(start,&end,10);
            if (!*end && std::ranges::find(dockZoomLevels,zoom)!=dockZoomLevels.end())
                dockZoom=static_cast<int>(zoom);
        } else if (!wcscmp(text,L"Merged")) {
            wchar_t* end{};
            const auto merged=wcstol(start,&end,10);
            if (!*end && merged>0 && merged<otherZone) zones.at(merged).merged=true;
        } else if (!wcscmp(text,L"P")) {
            auto file=wcschr(start,L'\t');
            if (!file) continue;
            *file++=0;
            auto name=wcschr(file,L'\t');
            if (!name) continue;
            *name++=0;
            AddPin({file,start,name});
        } else if ((!wcscmp(text,L"W") || !wcscmp(text,L"Left") || !wcscmp(text,L"Right")) &&
                   wcslen(start)==16 && wcsspn(start,L"0123456789abcdefABCDEF")==16) {
            const auto key=wcstoull(start,nullptr,16);
            if (!key) continue;
            if (*text==L'W') {
                if (useFullWidth.size()<128) useFullWidth.insert(key);
            } else if (stageSides.size()<128) stageSides[key]=*text==L'R'?StageSide::Right:StageSide::Left;
        } else if (swscanf_s(text,L"Z %d %d %d %d %d %d",&id,&folded,&b.x,&b.y,&b.w,&b.h)==6 &&
            id>0 && id<=64 && validName(start)) {
            if (b.w<0 || b.h<0 || b.w>32768 || b.h>32768 || std::abs(b.x)>32768 || std::abs(b.y)>32768) b={};
            auto& entry=zones[id];
            entry.id=id;
            entry.title=start;
            entry.placement=b;
            entry.folded=folded!=0;
        } else if (swscanf_s(text,L"Sort %d %d",&id,&descending)==2 && zones.contains(id) && (descending==0 || descending==1)) {
            const auto key=std::ranges::find(sortKeys,std::wstring_view(start));
            if (key!=std::end(sortKeys)) zones.at(id).order={ZoneSort(key-sortKeys),descending!=0};
        } else if (swscanf_s(text,L"F %d",&id)==1 && zones.contains(id) &&
                   *start && assigned.size()<65536) assigned[start]=id;
        else if (*text && *start && wcscmp(text,L"W") && wcscmp(text,L"Left") && wcscmp(text,L"Right") &&
                 wcsncmp(text,L"Z ",2) && wcsncmp(text,L"Sort ",5) && wcsncmp(text,L"F ",2)) {
            // 只透传未知键，避免把无效的分区或路径记录重新写回。
            extensions_.push_back(std::wstring(text)+L'\t'+start);
        }
    }
    const bool complete=feof(f) && !ferror(f);
    if (fclose(f) || !complete) return false;
    settingsReadFailed_=false;
    if (missionKeys[0].key && missionKeys[0]==missionKeys[1]) missionKeys=defaultMissionKeys;
    // 旧版 80 是贴顶时被工具栏占位限制的坐标。读取设置时屏宽可能尚未就绪，
    // 用 0 表示贴顶，显示时再按当前工作区约束。保留其他手动位置和尺寸。
    if (!adaptiveTop) for (auto& [id,z]:zones)
        if (z.placement.w>0 && z.placement.y==80) z.placement.y=0;
    // 旧版在保存任何设置时都会写入五个初始分区，不能把这些记录当作用户选择。
    if (!modeSaved) {
        autoZones=!assigned.empty() || std::ranges::any_of(zones,[](const auto& entry) {
            const auto& [id,z]=entry;
            return id>=firstCustom || z.title!=categories[id] || z.folded || z.placement.w ||
                   z.merged || z.order!=ZoneOrder{};
        });
        if (!autoZones) showZones=false;
    }
    UpdatePrimaryDock();
    Classify();
    return true;
}
} // namespace lume
