#include "Services/UpdateFeed.h"
#include "Services/UpdateInstall.h"
#include "Services/UpdateService.h"
#include <ctime>
#include <filesystem>
#include <fstream>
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

namespace fs=std::filesystem;
void scheduleTests(bool live=false) {
    using Service=lume::UpdateService;
    using enum lume::UpdatePhase;
    const auto now=std::time(nullptr);
    verify(Service::Due(now,0) && Service::Due(now,now+1) && Service::Due(now,now-86400));
    verify(!Service::Due(now,now-86399) && !Service::Due(now,now));
    verify(Service::FormatTime(0).empty() && !Service::FormatTime(now).empty());
    const auto root=fs::temp_directory_path()/(L"Lume-check-test-"+std::to_wstring(GetCurrentProcessId()));
    verify(fs::create_directory(root));
    const auto cache=root/"layout.update";
    const auto prefs=(root/"layout").wstring();
    HWND board=CreateWindowW(L"STATIC",L"",0,0,0,0,0,HWND_MESSAGE,nullptr,nullptr,nullptr);
    verify(board!=nullptr);
    {
        Service s;
        s.Initialize(board,prefs,false);
        verify(s.Status().phase==Idle && !s.Check(true) && !s.Download() && !s.Cancel());
        verify(!fs::exists(cache) && s.Accept()==Service::Event::None);
    }
    for (auto text:{"unrecognized","Lume-1 0 99.0.0","Lume-1 1 bad","Lume-1 99999999999 99.0.0"}) {
        std::ofstream(cache)<<text;
        Service s;
        s.Initialize(board,prefs,false);
        verify(s.Status().phase==Idle && s.Status().version.empty());
    }
    for (auto version:{"99.0.0","0.0.1"}) {
        std::ofstream(cache)<<"Lume-1 "<<now<<" "<<version<<"\n";
        Service s;
        s.Initialize(board,prefs,true);
        const bool newer=version[0]=='9';
        verify(!s.Check(true) && !s.Status().checked.empty());
        verify(s.Status().phase==(newer?Available:Current) && s.Status().ahead!=newer);
        verify(s.Status().version==(newer?L"99.0.0":L""));
        s.Automatic(false);
        verify(!s.Check(true) && !s.Status().automatic);
    }
    if (live) {
        // 仅显式联机测试使用真实消息循环。关闭自动检查不影响用户手动发起的请求。
        Service s;
        s.Initialize(board,prefs,false);
        verify(!s.Check(true) && s.Check() && s.Status().phase==Checking && !s.Check());
        s.Automatic(false);
        verify(s.Status().phase==Checking);
        const auto end=GetTickCount64()+45000;
        while (s.Status().phase==Checking && GetTickCount64()<end) {
            MSG msg{};
            if (PeekMessageW(&msg,board,Service::changed,Service::changed,PM_REMOVE))
                verify(s.Accept()==Service::Event::Display);
            else Sleep(20);
        }
        verify(s.Status().phase==Current || s.Status().phase==Available);
        Service restored;
        restored.Initialize(board,prefs,true);
        verify(!restored.Check(true) && s.Status().phase==restored.Status().phase &&
               s.Status().checked==restored.Status().checked && s.Status().version==restored.Status().version);
        std::puts("Live manual check delivered and restored from cache. No repeat request on restart.");
    }
    verify(DestroyWindow(board) && fs::remove(cache) && fs::remove(root));
}
std::string content(const fs::path& path) {
    std::ifstream f(path,std::ios::binary);
    return {std::istreambuf_iterator<char>(f),{}};
}
void stageFixture(std::wstring_view option) {
    const fs::path self=ImagePath();
    verify(self.filename()==L"微光 快捷版.exe" && self.parent_path()==fs::current_path());
    const auto next=content(L"next.exe");
    const bool tamper=option==L"--tamper";
    if (option==L"--cancel") {
        const std::wstring token=L"{45B23593-611F-4EB8-BC21-8C780AEF7502}";
        const auto other=self.parent_path()/(L".Lume-Update-"+token);
        verify(fs::create_directory(other));
        fs::copy_file(self,other/"Apply.exe");
        std::ofstream(other/"Package.exe")<<"unrelated";
        verify(!CleanAfterRestart(token) && content(other/"Package.exe")=="unrelated" && fs::exists(other/"Apply.exe"));
        verify(fs::remove(other/"Apply.exe") && fs::remove(other/"Package.exe") && fs::remove(other));
    }
    Release release;
    release.newer=true;
    release.version=L"99.0.0";
    release.program.sha=Digest(next);
    release.program.size=static_cast<unsigned>(next.size());
    PendingInstall pending;
    pending.Prepare(release,false,next);
    if (tamper) {
        for (auto& entry:fs::directory_iterator(self.parent_path()))
            if (entry.path().filename().wstring().starts_with(L".Lume-Update-"))
                std::ofstream(entry.path()/L"Package.exe",std::ios::binary|std::ios::app)<<"changed";
    }
    pending.Start();
    const auto end=GetTickCount64()+8000;
    while (pending.Poll()==PendingInstall::Result::Waiting && GetTickCount64()<end) Sleep(15);
    if (tamper) verify(pending.Poll()==PendingInstall::Result::Failed && !pending.Commit());
    else {
        verify(pending.Poll()==PendingInstall::Result::Ready);
        if (option!=L"--cancel") verify(pending.Commit());
    }
}
void roundTrip() {
    const fs::path self=ImagePath(),next=self.parent_path()/L"LumeUpdateNext.exe";
    verify(PackageIdentity(self.wstring(),LUME_VERSION_TEXT,false));
    verify(!PackageIdentity(self.wstring(),LUME_VERSION_TEXT,true));
    verify(PackageIdentity(next.wstring(),L"99.0.0",false));
    verify(!PackageIdentity(next.wstring(),L"99.0.1",false));
    verify(!PackageIdentity(next.wstring(),L"",false));
    verify(!Installed(self.wstring()));
    verify(!CleanAfterRestart(L"..\\") && !CleanAfterRestart(L"test") && Apply(L"")!=0);
    const auto root=fs::temp_directory_path()/(L"Lume-update-test-"+std::to_wstring(GetCurrentProcessId()));
    verify(fs::create_directory(root));
    const auto original=root/L"微光 快捷版.exe";
    fs::copy_file(self,original);
    fs::copy_file(next,root/L"next.exe");
    std::ofstream(root/"layout")<<"settings";
    auto trial=[&](const wchar_t* test,bool locked) {
        HANDLE guard{};
        if (locked) {
            guard=CreateFileW(original.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,0,nullptr);
            verify(guard!=INVALID_HANDLE_VALUE);
        }
        auto cmd=L"\""+original.wstring()+L"\" "+test;
        STARTUPINFOW si{sizeof(si)};
        PROCESS_INFORMATION pi{};
        verify(CreateProcessW(original.c_str(),cmd.data(),nullptr,nullptr,FALSE,CREATE_NO_WINDOW,
                              nullptr,root.c_str(),&si,&pi)!=FALSE);
        CloseHandle(pi.hThread);
        DWORD code{};
        verify(WaitForSingleObject(pi.hProcess,10000)==WAIT_OBJECT_0 && GetExitCodeProcess(pi.hProcess,&code));
        CloseHandle(pi.hProcess);
        verify(!code);
        if (std::wstring_view(test)==L"--stage") {
            const auto end=GetTickCount64()+8000;
            auto marker=root/(locked?"restored.txt":"updated.txt");
            while (!fs::exists(marker) && GetTickCount64()<end) Sleep(30);
            if (guard) CloseHandle(guard);
            verify(content(marker)==(locked?"restored":"updated"));
            fs::remove(marker);
        }
        verify(content(root/"layout")=="settings");
        for (const auto& item:fs::directory_iterator(root)) verify(!item.is_directory());
    };
    trial(L"--tamper",false);
    verify(content(self)==content(original));
    trial(L"--cancel",false);
    verify(content(self)==content(original));
    trial(L"--stage",true);
    verify(content(self)==content(original));
    trial(L"--stage",false);
    verify(content(original)==content(next));
    for (auto file:{root/"layout",root/"next.exe",original}) {
        std::error_code ec;
        for (int n=0;n<40 && !fs::remove(file,ec);++n) Sleep(25);
        verify(!fs::exists(file));
    }
    verify(fs::remove(root));
    std::puts("Rejected changed payload, protected unrelated files, canceled handoff, recovered locked file, upgraded and restarted at original path");
}
}

int wmain(int argc,wchar_t** argv) {
    const std::wstring_view option=argc==2?argv[1]:L"";
    if (option.starts_with(applyOption)) return Apply(option.substr(std::size(applyOption)-1));
    if (option.starts_with(failureOption)) {
        if (!CleanAfterRestart(option.substr(std::size(failureOption)-1))) return 5;
        std::ofstream("restored.txt")<<"restored";
        return 0;
    }
    if (FAILED(RoInitialize(RO_INIT_MULTITHREADED))) return 2;
    int result=0;
    try {
        if (option==L"--live") {scheduleTests(true);liveTests();}
        else if (option==L"--round-trip") roundTrip();
        else if (option==L"--stage" || option==L"--tamper" || option==L"--cancel") stageFixture(option);
        else if (argc==4 && std::wstring_view(argv[1])==L"--installer") {
            verify(PackageIdentity(argv[2],argv[3],true));
            verify(TrustPackage(ImagePath(),argv[2]));
        }
        else {feedTests();scheduleTests();}
    } catch(const std::exception& e) { std::fprintf(stderr,"%s\n",e.what());result=1; }
      catch(const Failure& e) { std::fwprintf(stderr,L"%ls (%lu)\n",e.message,GetLastError());result=1; }
    RoUninitialize();
    return result;
}
