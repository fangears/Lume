#include "Services/UpdateFeed.h"
#include <windows.h>
#include <roapi.h>
#include <cstdio>
#include <stdexcept>
#include <source_location>

using namespace lume::update;
namespace {
void verify(bool ok,std::source_location l=std::source_location::current()) {
    if (!ok) throw std::runtime_error("update test failed at "+std::to_string(l.line()));
}

void feedTests() {
    verify(ParseVersion(L"0.12.0")>ParseVersion(L"0.9.12"));
    verify(ParseVersion(L"1.0.0")>ParseVersion(L"0.65535.65535"));
    for (auto bad:{L"00.1.2",L".0.1",L"1.2.",L"1.2.3.4",L"1.2.3-rc",L"1.2.3 ",L"",L"1.2",L"65536.1.1",L"1.-1.2",L"1.2/3"})
        verify(!ParseVersion(bad));
    verify(Notes(L"1.2.3")==L"https://github.com/fangears/Lume/releases/tag/v1.2.3");
    verify(Notes(L"../foo")==L"https://github.com/fangears/Lume/releases/latest");
    const auto sha=Digest("abc");
    verify(sha==L"ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    const std::string hash="ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";
    auto asset=[&](std::string file) {
        return R"({"name":")"+file+R"(","size":3,"digest":"sha256:)"+hash+R"(","state":"uploaded","browser_download_url":"https://github.com/fangears/Lume/releases/download/v1.2.3/)"+file+R"("})";
    };
    const auto portable=asset("Lume-1.2.3-Portable-x64.exe"),setup=asset("Lume-1.2.3-Setup-x64.exe"),sums=asset("SHA256SUMS.txt");
    const auto json=R"({"tag_name":"v1.2.3","html_url":"https://github.com/fangears/Lume/releases/tag/v1.2.3","draft":false,"prerelease":false,"assets":[)"+portable+","+setup+","+sums+"]}";
    const auto r=ParseRelease(json,L"0.10.0",false),s=ParseRelease(json,L"0.6.0",true);
    verify(r && s && r->newer && s->newer && r->version==L"1.2.3");
    verify(r->program.name==L"Lume-1.2.3-Portable-x64.exe" && s->program.name==L"Lume-1.2.3-Setup-x64.exe");
    verify(s->program.Matches("abc") && !s->program.Matches("abd") && !s->program.Matches("ab"));
    for (auto local:{L"1.2.3",L"2.0.0"}) {
        auto v=ParseRelease(json,local,false);
        verify(v && !v->newer);
    }
    auto reject=[&](std::string from,std::string to,bool installed=false) {
        auto sample=json;
        sample.replace(sample.find(from),from.size(),to);
        verify(!ParseRelease(sample,L"0.11.0",installed));
    };
    reject(portable,setup);
    reject(setup,portable,true);
    reject(sums,setup);
    reject(sums,sums+","+sums);
    reject(portable,portable+","+portable);
    reject("\"draft\":false","\"draft\":true");
    reject("\"prerelease\":false","\"prerelease\":true");
    reject("v1.2.3","v1.2.3-beta");
    reject("github.com/","other.example/");
    reject("uploaded","new");
    reject("download/v1.2.3/","download/v0.2.3/");
    reject("sha256:","crc32:");
    reject(hash,std::string(64,'g'));
    reject("\"size\":3","\"size\":3.5");
    reject("\"size\":3","\"size\":0");
    reject("\"size\":3","\"size\":33554433");
    for (auto bad:{"","null","{}",R"({"draft":false})","<html>error</html>","[[0]]"})
        verify(!ParseRelease(bad,L"0.2.3",false));
    const auto first=hash+"  Lume-1.2.3-Portable-x64.exe\r\n",second=hash+"  Lume-1.2.3-Setup-x64.exe";
    verify(ConfirmChecksum(first+second,r->program) && ConfirmChecksum(first+second,s->program));
    verify(!ConfirmChecksum(second,r->program) && !ConfirmChecksum(first+first,r->program));
    verify(!ConfirmChecksum(first.substr(1),r->program) && !ConfirmChecksum("0"+first.substr(1),r->program));
    verify(RedirectAllowed(L"https://release-assets.githubusercontent.com/a?q=b"));
    for (auto bad:{L"http://release-assets.githubusercontent.com/a",L"https://release-assets.githubusercontent.com.bad.org/a",
         L"https://release-assets.githubusercontent.com@bad.org/b",L"https://github.com/a",L"https://objects.githubusercontent.com/x\nxx",
         L"file:///c:/test.exe",L"https://objects.githubusercontent.com:8080/a"})
        verify(!RedirectAllowed(bad));
    Transfer t;
    t.canceled=true;
    try {Check(t,L"0.1.0",false);verify(false);} catch (const Failure&) {}
}

void liveTests() {
    // 显式传参才读公开发布页。下载只留在内存，不启动任何程序。
    for (bool installed:{false,true}) {
        Transfer t;
        auto release=Check(t,L"0.0.0",installed);
        verify(release.newer);
        const auto data=Download(t,release);
        verify(t.progress==100 && data.starts_with("MZ") && release.program.Matches(data));
        std::printf("verified %ls (%zu bytes) %ls\n",release.program.name.c_str(),data.size(),release.program.sha.c_str());
    }
}
}

int wmain(int argc,wchar_t** argv) {
    if (FAILED(RoInitialize(RO_INIT_MULTITHREADED))) return 2;
    int result=0;
    try {
        if (argc==2 && std::wstring_view(argv[1])==L"--live") liveTests();
        else feedTests();
    } catch(const std::exception& e) { std::fprintf(stderr,"%s\n",e.what());result=1; }
      catch(const Failure& e) { std::fwprintf(stderr,L"%ls (%lu)\n",e.message,GetLastError());result=1; }
    RoUninitialize();
    return result;
}
