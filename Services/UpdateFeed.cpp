#include "UpdateFeed.h"
#include <windows.h>
#include <winhttp.h>
#include <bcrypt.h>
#include <winrt/Windows.Data.Json.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <algorithm>
#include <memory>

namespace lume::update {

std::optional<Version> ParseVersion(std::wstring_view text) {
    Version version{};
    for (size_t i=0;i<version.size();++i) {
        const auto dot=text.find(L'.');
        if ((i==2)!=(dot==text.npos)) return {};
        const auto part=text.substr(0,dot);
        if (part.empty() || part.size()>5 || (part.size()>1 && part.front()==L'0')) return {};
        unsigned value=0;
        for (const auto c:part) {
            if (c<L'0' || c>L'9') return {};
            value=value*10+(c-L'0');
        }
        if (value>65535) return {};
        version[i]=static_cast<unsigned short>(value);
        if (i<2) text.remove_prefix(dot+1);
    }
    return version;
}

std::wstring Notes(std::wstring_view version) {
    return repo+(ParseVersion(version)?L"/tag/v"+std::wstring(version):std::wstring(L"/latest"));
}

std::wstring Digest(std::string_view bytes) {
    BYTE digest[32]{};
    if (bytes.empty() || bytes.size()>packageLimit ||
        BCryptHash(BCRYPT_SHA256_ALG_HANDLE,nullptr,0,reinterpret_cast<PUCHAR>(const_cast<char*>(bytes.data())),
                   static_cast<ULONG>(bytes.size()),digest,sizeof(digest))<0) return {};
    constexpr auto alphabet=L"0123456789abcdef";
    std::wstring result;
    result.reserve(64);
    for (auto b:digest) { result+=alphabet[b>>4];result+=alphabet[b&15]; }
    return result;
}

bool Asset::Matches(std::string_view bytes) const {
    return bytes.size()==size && sha.size()==64 && Digest(bytes)==sha;
}

std::optional<Release> ParseRelease(std::string_view json,std::wstring_view current,bool installed) {
    using namespace winrt::Windows::Data::Json;
    const auto local=ParseVersion(current);
    if (!local || json.empty() || json.size()>1024*1024) return {};
    try {
        auto doc=JsonObject::Parse(winrt::to_hstring(json));
        if (doc.GetNamedBoolean(L"draft") || doc.GetNamedBoolean(L"prerelease")) return {};
        std::wstring tag(doc.GetNamedString(L"tag_name"));
        if (!tag.starts_with(L'v')) return {};
        Release result;
        result.version=tag.substr(1);
        const auto latest=ParseVersion(result.version);
        if (!latest || doc.GetNamedString(L"html_url")!=Notes(result.version)) return {};
        result.newer=*latest>*local;
        if (!result.newer) return result;
        // 不使用返回的地址拼接下载路径。版本号、产品类型和架构均由本机限定。
        result.program.name=L"Lume-"+result.version+(installed?L"-Setup-x64.exe":L"-Portable-x64.exe");
        result.checksums.name=L"SHA256SUMS.txt";
        const auto base=repo+std::wstring(L"/download/")+tag+L"/";
        const auto assets=doc.GetNamedArray(L"assets");
        for (const auto& item:assets) {
            auto asset=item.GetObject();
            const std::wstring name(asset.GetNamedString(L"name"));
            auto* entry=name==result.program.name?&result.program:name==result.checksums.name?&result.checksums:nullptr;
            if (!entry) continue;
            const double size=asset.GetNamedNumber(L"size");
            const std::wstring digest(asset.GetNamedString(L"digest"));
            if (entry->size || asset.GetNamedString(L"state")!=L"uploaded" ||
                asset.GetNamedString(L"browser_download_url")!=base+name ||
                !(size>=1 && size<=(entry==&result.program?packageLimit:65536u)) || unsigned(size)!=size ||
                digest.size()!=71 || !digest.starts_with(L"sha256:") ||
                digest.find_first_not_of(L"0123456789abcdef",7)!=digest.npos) return {};
            entry->size=static_cast<unsigned>(size);
            entry->sha=digest.substr(7);
        }
        if (!result.program.size || !result.checksums.size) return {};
        return result;
    } catch (const winrt::hresult_error&) {
        return {};
    }
}

bool ConfirmChecksum(std::string_view body,const Asset& program) {
    if (body.size()>65536 || program.sha.size()!=64 || program.name.empty()) return false;
    const auto sha=winrt::to_string(program.sha),name=winrt::to_string(program.name);
    bool match=false;
    while (!body.empty()) {
        const auto end=body.find('\n');
        auto line=body.substr(0,end);
        body=end==body.npos?std::string_view{}:body.substr(end+1);
        if (line.ends_with('\r')) line.remove_suffix(1);
        if (line.empty()) continue;
        if (line.size()<=66 || line.substr(64,2)!="  " ||
            line.substr(0,64).find_first_not_of("0123456789abcdef")!=line.npos) return false;
        if (line.substr(66)==name) {
            if (match || line.substr(0,64)!=sha) return false;
            match=true;
        }
    }
    return match;
}

bool RedirectAllowed(std::wstring_view location) {
    if (location.size()>8192 || std::ranges::any_of(location,[](wchar_t c) {
        return c<=L' ' || c>L'~' || c==L'\\' || c==L'#';
    })) return false;
    return location.starts_with(L"https://release-assets.githubusercontent.com/") ||
           location.starts_with(L"https://objects.githubusercontent.com/") ||
           location.starts_with(L"https://github-releases.githubusercontent.com/");
}

void Transfer::Progress(int value) {
    if (value!=progress.exchange(value) && notify && !canceled) notify(context);
}

namespace {
using Http=std::unique_ptr<void,decltype(&WinHttpCloseHandle)>;
constexpr Failure network{L"暂时无法连接发布页，请检查网络后重试。"};
constexpr Failure integrity{L"版本信息或文件校验不一致，已停止更新。"};

std::string fetch(Transfer& transfer,std::wstring url,unsigned limit,bool package=false) {
    if (transfer.canceled) throw network;
    Http session(WinHttpOpen(L"Lume-Update",WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                             WINHTTP_NO_PROXY_NAME,WINHTTP_NO_PROXY_BYPASS,0),WinHttpCloseHandle);
    if (!session || !WinHttpSetTimeouts(session.get(),6000,7000,8000,12000)) throw network;
    const auto end=GetTickCount64()+(package?120000:30000);
    for (unsigned hop=0;hop<=3;++hop) {
        if (transfer.canceled || GetTickCount64()>end) throw network;
        const auto slash=url.find(L'/',8);
        if (!url.starts_with(L"https://") || slash==url.npos) throw integrity;
        auto host=url.substr(8,slash-8);
        Http conn(WinHttpConnect(session.get(),host.c_str(),INTERNET_DEFAULT_HTTPS_PORT,0),WinHttpCloseHandle);
        if (!conn) throw network;
        Http req(WinHttpOpenRequest(conn.get(),L"GET",url.c_str()+slash,nullptr,WINHTTP_NO_REFERER,
                                   WINHTTP_DEFAULT_ACCEPT_TYPES,WINHTTP_FLAG_SECURE|WINHTTP_FLAG_REFRESH),WinHttpCloseHandle);
        DWORD disabled=WINHTTP_DISABLE_COOKIES|WINHTTP_DISABLE_AUTHENTICATION|WINHTTP_DISABLE_REDIRECTS;
        DWORD enabled=WINHTTP_ENABLE_SSL_REVOCATION;
        if (!req || !WinHttpSetOption(req.get(),WINHTTP_OPTION_DISABLE_FEATURE,&disabled,sizeof(disabled)) ||
            !WinHttpSetOption(req.get(),WINHTTP_OPTION_ENABLE_FEATURE,&enabled,sizeof(enabled))) throw network;
        const auto accept=host==L"api.github.com"?L"Accept: application/vnd.github+json\r\n":L"Accept: */*\r\n";
        if (!WinHttpSendRequest(req.get(),accept,DWORD(-1),WINHTTP_NO_REQUEST_DATA,0,0,0) ||
            transfer.canceled || !WinHttpReceiveResponse(req.get(),nullptr)) throw network;
        DWORD status=0,length=sizeof(status);
        if (!WinHttpQueryHeaders(req.get(),WINHTTP_QUERY_STATUS_CODE|WINHTTP_QUERY_FLAG_NUMBER,nullptr,
                                 &status,&length,nullptr)) throw network;
        if (status==403 || status==429) throw Failure{L"发布服务暂时限制访问，请稍后重试。"};
        if (status==301 || status==302 || status==303 || status==307 || status==308) {
            if (host==L"api.github.com") throw integrity;
            wchar_t location[8193]{};
            length=sizeof(location);
            if (!WinHttpQueryHeaders(req.get(),WINHTTP_QUERY_LOCATION,nullptr,location,&length,nullptr) ||
                !RedirectAllowed(location)) throw integrity;
            url=location;
            continue;
        }
        if (status!=200) throw network;
        DWORD size=0;
        length=sizeof(size);
        const bool known=WinHttpQueryHeaders(req.get(),WINHTTP_QUERY_CONTENT_LENGTH|WINHTTP_QUERY_FLAG_NUMBER,
                                             nullptr,&size,&length,nullptr)!=FALSE;
        if (known && size>limit) throw integrity;
        std::string data;
        if (known) data.reserve(size);
        char buffer[32768];
        for (;;) {
            DWORD count{};
            if (transfer.canceled || GetTickCount64()>end ||
                !WinHttpReadData(req.get(),buffer,sizeof(buffer),&count)) throw network;
            if (!count) break;
            if (data.size()+count>limit) throw integrity;
            data.append(buffer,count);
            if (package) transfer.Progress(std::min(99,static_cast<int>(data.size()*100/limit)));
        }
        if (data.empty() || (known && size!=data.size())) throw integrity;
        return data;
    }
    throw integrity;
}
}

Release Check(Transfer& transfer,std::wstring_view current,bool installed) {
    const auto json=fetch(transfer,L"https://api.github.com/repos/fangears/Lume/releases/latest",1024*1024);
    const auto result=ParseRelease(json,current,installed);
    if (!result) throw integrity;
    return *result;
}
std::string Download(Transfer& transfer,const Release& release) {
    if (!release.newer || !ParseVersion(release.version)) throw integrity;
    const auto root=repo+std::wstring(L"/download/v")+release.version+L"/";
    const auto sums=fetch(transfer,root+release.checksums.name,release.checksums.size);
    if (!release.checksums.Matches(sums) || !ConfirmChecksum(sums,release.program)) throw integrity;
    auto data=fetch(transfer,root+release.program.name,release.program.size,true);
    if (!release.program.Matches(data)) throw integrity;
    transfer.Progress(100);
    return data;
}

} // namespace lume::update
