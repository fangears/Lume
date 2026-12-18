#include "UpdateInstall.h"
#include <shlobj.h>
#include <softpub.h>
#include <wintrust.h>
#include <wincrypt.h>
#include <tlhelp32.h>
#include <algorithm>
#include <vector>

namespace lume::update {
namespace {
using Handle=std::unique_ptr<void,decltype(&CloseHandle)>;
constexpr wchar_t uninstallKey[]=L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\fangears.Lume";
constexpr wchar_t prefix[]=L".Lume-Update-";
constexpr wchar_t helperName[]=L"\\Apply.exe",packageName[]=L"\\Package.exe";
constexpr Failure writeError{L"无法写入程序目录，请从版本说明手动更新。"};
constexpr Failure verifyError{L"文件身份或签名验证失败，已停止更新。"};
constexpr Failure startError{L"无法启动更新程序，请稍后重试。"};

struct Plan {
    volatile LONG state; // 0 等待校验，1 准备就绪，2 主程序确认退出，-1 已取消。
    DWORD pid;
    BOOL installed;
    wchar_t version[18],sha[65];
};
std::wstring folder(const std::wstring& path) {
    const auto slash=path.find_last_of(L'\\');
    return slash==path.npos?std::wstring{}:path.substr(0,slash);
}
bool same(const std::wstring& a,const std::wstring& b) {
    return !a.empty() && CompareStringOrdinal(a.c_str(),-1,b.c_str(),-1,TRUE)==CSTR_EQUAL;
}
bool regular(const std::wstring& path,bool dir=false) {
    const auto attr=GetFileAttributesW(path.c_str());
    return attr!=INVALID_FILE_ATTRIBUTES && !(attr&FILE_ATTRIBUTE_REPARSE_POINT) &&
           !!(attr&FILE_ATTRIBUTE_DIRECTORY)==dir;
}
std::wstring registered(const wchar_t* name) {
    wchar_t data[2048]{};
    DWORD size=sizeof(data);
    if (RegGetValueW(HKEY_CURRENT_USER,uninstallKey,name,RRF_RT_REG_SZ|RRF_SUBKEY_WOW6464KEY,
                     nullptr,data,&size)!=ERROR_SUCCESS) return {};
    return data;
}
std::wstring installPath() {
    PWSTR path{};
    if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData,0,nullptr,&path))) return {};
    std::wstring result(path);
    CoTaskMemFree(path);
    return result+L"\\Programs\\Lume\\Lume.exe";
}
Handle openRead(const std::wstring& path,DWORD share=FILE_SHARE_READ) {
    HANDLE f=CreateFileW(path.c_str(),GENERIC_READ,share,nullptr,OPEN_EXISTING,
                         FILE_FLAG_OPEN_REPARSE_POINT|FILE_FLAG_SEQUENTIAL_SCAN,nullptr);
    if (f==INVALID_HANDLE_VALUE) f=nullptr;
    return Handle(f,CloseHandle);
}
std::wstring digest(HANDLE f) {
    BY_HANDLE_FILE_INFORMATION info{};
    if (!f || !GetFileInformationByHandle(f,&info) || info.nFileSizeHigh || !info.nFileSizeLow ||
        info.nFileSizeLow>packageLimit || info.dwFileAttributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT))
        return {};
    std::string data(info.nFileSizeLow,'\0');
    DWORD count{};
    if (!ReadFile(f,data.data(),info.nFileSizeLow,&count,nullptr) || count!=info.nFileSizeLow) return {};
    return Digest(data);
}
std::wstring digest(const std::wstring& path) { return digest(openRead(path).get()); }

// 发布的主程序是 64 位，安装外壳为 32 位。只读取文件头，不将下载文件加载为模块。
struct ImageInfo { bool setup{},certificate{}; };
std::optional<ImageInfo> imageInfo(const std::wstring& path) {
    auto file=openRead(path);
    DWORD count{};
    auto read=[&](auto& value) {
        return ReadFile(file.get(),&value,sizeof(value),&count,nullptr) && count==sizeof(value);
    };
    IMAGE_DOS_HEADER dos{};
    DWORD signature{};
    IMAGE_FILE_HEADER header{};
    LARGE_INTEGER offset{},length{};
    if (!file || !GetFileSizeEx(file.get(),&length) || length.QuadPart>packageLimit ||
        !read(dos) || dos.e_magic!=IMAGE_DOS_SIGNATURE || dos.e_lfanew<LONG(sizeof(dos))) return {};
    offset.QuadPart=dos.e_lfanew;
    if (!SetFilePointerEx(file.get(),offset,nullptr,FILE_BEGIN) || !read(signature) ||
        signature!=IMAGE_NT_SIGNATURE || !read(header) || !(header.Characteristics&IMAGE_FILE_EXECUTABLE_IMAGE) ||
        (header.Characteristics&IMAGE_FILE_DLL)) return {};
    auto format=[&](auto optional,WORD magic,bool setup)->std::optional<ImageInfo> {
        if (header.SizeOfOptionalHeader!=sizeof(optional) || !read(optional) || optional.Magic!=magic ||
            optional.NumberOfRvaAndSizes<=IMAGE_DIRECTORY_ENTRY_SECURITY) return {};
        const auto entry=optional.DataDirectory[IMAGE_DIRECTORY_ENTRY_SECURITY];
        if (!entry.VirtualAddress && !entry.Size) return ImageInfo{setup,false};
        if (!entry.VirtualAddress || entry.Size<8 || LONGLONG(entry.VirtualAddress)+entry.Size>length.QuadPart)
            return {};
        return ImageInfo{setup,true};
    };
    if (header.Machine==IMAGE_FILE_MACHINE_AMD64)
        return format(IMAGE_OPTIONAL_HEADER64{},IMAGE_NT_OPTIONAL_HDR64_MAGIC,false);
    if (header.Machine==IMAGE_FILE_MACHINE_I386)
        return format(IMAGE_OPTIONAL_HEADER32{},IMAGE_NT_OPTIONAL_HDR32_MAGIC,true);
    return {};
}

std::wstring textField(const std::vector<BYTE>& bytes,const wchar_t* key) {
    struct Languages {WORD lang,page;};
    void* data{};
    UINT size{};
    if (!VerQueryValueW(bytes.data(),L"\\VarFileInfo\\Translation",&data,&size) || size<sizeof(Languages)) return {};
    auto lang=static_cast<const Languages*>(data);
    wchar_t field[100]{};
    swprintf_s(field,L"\\StringFileInfo\\%04x%04x\\%ls",lang->lang,lang->page,key);
    if (!VerQueryValueW(bytes.data(),field,&data,&size) || !size) return {};
    return {static_cast<const wchar_t*>(data),size-1};
}

// 对已签名版本强制系统信任链和发布者连续性。任何签名损坏都必须中止。
std::optional<std::wstring> publisher(const std::wstring& path) {
    const auto image=imageInfo(path);
    if (!image) return {};
    WINTRUST_FILE_INFO file{sizeof(file)};
    file.pcwszFilePath=path.c_str();
    WINTRUST_DATA trust{sizeof(trust)};
    trust.dwUIChoice=WTD_UI_NONE;
    trust.dwUnionChoice=WTD_CHOICE_FILE;
    trust.pFile=&file;
    trust.dwStateAction=WTD_STATEACTION_VERIFY;
    trust.fdwRevocationChecks=WTD_REVOKE_WHOLECHAIN;
    trust.dwProvFlags=WTD_REVOCATION_CHECK_CHAIN_EXCLUDE_ROOT;
    GUID action=WINTRUST_ACTION_GENERIC_VERIFY_V2;
    const auto status=WinVerifyTrust(nullptr,&action,&trust);
    std::optional<std::wstring> name;
    if (status==ERROR_SUCCESS) {
        auto provider=WTHelperProvDataFromStateData(trust.hWVTStateData);
        auto signer=provider?WTHelperGetProvSignerFromChain(provider,0,FALSE,0):nullptr;
        if (signer && signer->csCertChain && signer->pasCertChain) {
            wchar_t cn[512]{};
            auto cert=signer->pasCertChain[0].pCert;
            if (cert && CertGetNameStringW(cert,CERT_NAME_ATTR_TYPE,0,const_cast<char*>(szOID_COMMON_NAME),cn,512)>1)
                name=cn;
        }
    } else if (status==TRUST_E_NOSIGNATURE && !image->certificate) name=L"";
    trust.dwStateAction=WTD_STATEACTION_CLOSE;
    WinVerifyTrust(nullptr,&action,&trust);
    return name;
}

bool tokenValid(std::wstring_view token) {
    GUID id{};
    return token.size()==38 && token.front()==L'{' && token.back()==L'}' &&
           token.find_first_not_of(L"{}0123456789abcdefABCDEF-")==token.npos &&
           SUCCEEDED(CLSIDFromString(std::wstring(token).c_str(),&id));
}
void clean(const std::wstring& dir) {
    if (!regular(dir,true)) return;
    for (auto leaf:{packageName,helperName}) {
        const auto path=dir+leaf;
        if (regular(path)) DeleteFileW(path.c_str());
    }
    RemoveDirectoryW(dir.c_str());
}
bool start(const std::wstring& path,const std::wstring& arguments,HANDLE* process=nullptr,HANDLE plan=nullptr) {
    std::wstring cmd=L"\""+path+L"\" "+arguments;
    STARTUPINFOEXW si{};
    si.StartupInfo.cb=plan?sizeof(si):sizeof(STARTUPINFOW);
    si.StartupInfo.dwFlags=STARTF_FORCEOFFFEEDBACK;
    std::vector<BYTE> storage;
    if (plan) {
        SIZE_T bytes{};
        InitializeProcThreadAttributeList(nullptr,1,0,&bytes);
        storage.resize(bytes);
        si.lpAttributeList=reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
        if (!InitializeProcThreadAttributeList(si.lpAttributeList,1,0,&bytes)) return false;
        if (!UpdateProcThreadAttribute(si.lpAttributeList,0,PROC_THREAD_ATTRIBUTE_HANDLE_LIST,&plan,sizeof(plan),nullptr,nullptr)) {
            DeleteProcThreadAttributeList(si.lpAttributeList);
            return false;
        }
    }
    PROCESS_INFORMATION pi{};
    const auto ok=CreateProcessW(path.c_str(),cmd.data(),nullptr,nullptr,plan!=nullptr,
        plan?EXTENDED_STARTUPINFO_PRESENT:0,nullptr,folder(path).c_str(),&si.StartupInfo,&pi);
    if (si.lpAttributeList) DeleteProcThreadAttributeList(si.lpAttributeList);
    if (!ok) return false;
    CloseHandle(pi.hThread);
    if (process) *process=pi.hProcess; else CloseHandle(pi.hProcess);
    return true;
}
}

std::wstring ImagePath(HANDLE process) {
    std::wstring path(32768,L'\0');
    DWORD count=static_cast<DWORD>(path.size());
    if (!QueryFullProcessImageNameW(process,0,path.data(),&count)) return {};
    path.resize(count);
    return path;
}

bool Installed(const std::wstring& image) {
    return same(image,installPath()) && registered(L"Owner")==L"fangears.Lume.1" &&
           same(folder(image),registered(L"InstallLocation"));
}

namespace {
bool product(const std::wstring& file,bool installed,std::wstring_view version={}) {
    const auto image=imageInfo(file);
    if (!image || image->setup!=installed || !regular(file)) return false;
    DWORD unused{};
    const DWORD length=GetFileVersionInfoSizeW(file.c_str(),&unused);
    if (!length || length>256*1024) return false;
    std::vector<BYTE> bytes(length);
    void* data{};
    UINT size{};
    if (!GetFileVersionInfoW(file.c_str(),0,length,bytes.data()) ||
        !VerQueryValueW(bytes.data(),L"\\",&data,&size) || size<sizeof(VS_FIXEDFILEINFO)) return false;
    const auto info=static_cast<const VS_FIXEDFILEINFO*>(data);
    const auto actual=textField(bytes,L"ProductVersion");
    const auto v=ParseVersion(actual);
    if (!v || (!version.empty() && version!=actual)) return false;
    const auto ms=MAKELONG((*v)[1],(*v)[0]),ls=MAKELONG(0,(*v)[2]);
    return info->dwSignature==VS_FFI_SIGNATURE && info->dwFileType==VFT_APP &&
           info->dwFileVersionMS==DWORD(ms) && info->dwFileVersionLS==DWORD(ls) &&
           info->dwProductVersionMS==DWORD(ms) && info->dwProductVersionLS==DWORD(ls) &&
           textField(bytes,L"ProductName")==L"Lume" &&
           textField(bytes,L"FileDescription")==(installed?L"微光桌面安装程序":L"Lume Desktop");
}
}

bool PackageIdentity(const std::wstring& file,std::wstring_view version,bool installed) {
    return !version.empty() && product(file,installed,version);
}

bool TrustPackage(const std::wstring& current,const std::wstring& file) {
    auto from=publisher(current),to=publisher(file);
    if (!from || !to) return false;
    if (!from->empty()) return *from==*to;
    // 无签名过渡期只允许已由用户明确确认、匹配两份发布摘要的包。
    return to->empty() || *to==L"SignPath Foundation";
}


PendingInstall::~PendingInstall() {
    if (!handedOff_ && plan_) InterlockedExchange(&static_cast<Plan*>(plan_)->state,-1);
    if (!handedOff_ && helper_) WaitForSingleObject(helper_,350);
    if (plan_) UnmapViewOfFile(plan_);
    if (mapping_) CloseHandle(mapping_);
    if (helper_) CloseHandle(helper_);
    if (!handedOff_ && !dir_.empty()) clean(dir_);
}

void PendingInstall::Prepare(const Release& release,bool installed,std::string_view data) {
    const auto self=ImagePath();
    if (!dir_.empty() || !regular(self) || !release.newer || ParseVersion(release.version)<=ParseVersion(LUME_VERSION_TEXT) ||
        !release.program.Matches(data) || installed!=Installed(self)) throw verifyError;
    if (same(self,installPath()) && !installed) throw Failure{L"安装记录不完整，请从版本说明重新安装。"};
    if (installed && !same(digest(self),registered(L"File.Lume")))
        throw Failure{L"当前文件与安装记录不符，请手动更新。"};
    GUID id{};
    wchar_t token[40]{};
    if (FAILED(CoCreateGuid(&id)) || !StringFromGUID2(id,token,40)) throw writeError;
    auto dir=folder(self)+L"\\"+prefix+token;
    if (!CreateDirectoryW(dir.c_str(),nullptr)) throw writeError;
    dir_=std::move(dir);
    const auto target=dir_+packageName,helper=dir_+helperName;
    {
        Handle file(CreateFileW(target.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr),CloseHandle);
        DWORD written{};
        if (file.get()==INVALID_HANDLE_VALUE) {file.release();throw writeError;}
        if (!WriteFile(file.get(),data.data(),static_cast<DWORD>(data.size()),&written,nullptr) ||
            written!=data.size() || !FlushFileBuffers(file.get())) throw writeError;
    }
    auto lock=openRead(target);
    if (!lock || digest(lock.get())!=release.program.sha || !PackageIdentity(target,release.version,installed) ||
        !TrustPackage(self,target)) throw verifyError;
    if (!CopyFileW(self.c_str(),helper.c_str(),TRUE)) throw writeError;
    SECURITY_ATTRIBUTES sa{sizeof(sa),nullptr,TRUE};
    mapping_=CreateFileMappingW(INVALID_HANDLE_VALUE,&sa,PAGE_READWRITE,0,sizeof(Plan),nullptr);
    if (!mapping_) throw startError;
    plan_=MapViewOfFile(mapping_,FILE_MAP_ALL_ACCESS,0,0,sizeof(Plan));
    if (!plan_) throw startError;
    auto& plan=*static_cast<Plan*>(plan_);
    plan.pid=GetCurrentProcessId();
    plan.installed=installed;
    wcscpy_s(plan.version,release.version.c_str());
    wcscpy_s(plan.sha,release.program.sha.c_str());
}

void PendingInstall::Start() {
    if (!plan_ || helper_) throw startError;
    const auto helper=dir_+helperName;
    auto lock=openRead(helper);
    if (!lock || digest(lock.get())!=digest(ImagePath())) throw verifyError;
    if (!start(helper,applyOption+std::to_wstring(reinterpret_cast<UINT_PTR>(mapping_)),&helper_,mapping_))
        throw startError;
}
PendingInstall::Result PendingInstall::Poll() const {
    if (!helper_ || WaitForSingleObject(helper_,0)!=WAIT_TIMEOUT) return Result::Failed;
    const auto state=InterlockedCompareExchange(&static_cast<Plan*>(plan_)->state,0,0);
    return state==1?Result::Ready:state==0?Result::Waiting:Result::Failed;
}
bool PendingInstall::Commit() {
    if (Poll()!=Result::Ready) return false;
    handedOff_=InterlockedCompareExchange(&static_cast<Plan*>(plan_)->state,2,1)==1;
    return handedOff_;
}

namespace {
bool waitImageReleased(const std::wstring& path,DWORD timeoutMs) {
    // 等待主程序及其外壳保护子进程（同镜像）彻底退出并释放文件句柄，
    // 同时避开杀毒软件的瞬时扫描锁定。
    const auto deadline=GetTickCount64()+timeoutMs;
    for (;;) {
        Handle probe(CreateFileW(path.c_str(),GENERIC_WRITE,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,
                                 nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr),CloseHandle);
        if (probe && probe.get()!=INVALID_HANDLE_VALUE) return true;
        if (probe.get()==INVALID_HANDLE_VALUE) probe.release();
        const auto err=GetLastError();
        if (err!=ERROR_SHARING_VIOLATION && err!=ERROR_ACCESS_DENIED) return false;
        if (GetTickCount64()>=deadline) return false;
        Sleep(100);
    }
}

bool startedBy(DWORD pid) {
    const auto handle=CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS,0);
    if (handle==INVALID_HANDLE_VALUE) return false;
    Handle snapshot(handle,CloseHandle);
    PROCESSENTRY32W info{sizeof(info)};
    for (auto ok=Process32FirstW(handle,&info);ok;ok=Process32NextW(handle,&info))
        if (info.th32ProcessID==GetCurrentProcessId()) return info.th32ParentProcessID==pid;
    return false;
}
int perform(Plan& plan) {
    if (!plan.pid || plan.pid==GetCurrentProcessId() || plan.version[17] || plan.sha[64] ||
        wcslen(plan.sha)!=64 || wcsspn(plan.sha,L"0123456789abcdef")!=64) return 4;
    const std::wstring version(plan.version),hash(plan.sha);
    const bool installed=plan.installed!=FALSE;
    Handle parent(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION|SYNCHRONIZE,FALSE,plan.pid),CloseHandle);
    if (!parent || !startedBy(GetProcessId(parent.get()))) return 4;
    const auto original=ImagePath(parent.get()),helper=ImagePath(),dir=folder(helper);
    const auto tag=dir.substr(dir.find_last_of(L'\\')+1);
    const auto current=ParseVersion(LUME_VERSION_TEXT);
    if (!current || ParseVersion(version)<=current || !tag.starts_with(prefix) ||
        !tokenValid(tag.substr(std::size(prefix)-1)) || !same(helper,dir+helperName) ||
        !same(folder(original),folder(dir)) || !regular(dir,true) || !regular(original) ||
        installed!=Installed(original) || (!installed && same(original,installPath()))) return 4;
    // 子进程只能替换与自身逐字节相同的父程序，路径只从父进程句柄读取。
    const auto before=digest(helper),target=dir+packageName;
    auto lock=openRead(target,installed?FILE_SHARE_READ:FILE_SHARE_READ|FILE_SHARE_DELETE);
    if (before.empty() || digest(original)!=before || digest(lock.get())!=hash ||
        !PackageIdentity(original,LUME_VERSION_TEXT,false) || !PackageIdentity(target,version,installed)) return 5;
    if (InterlockedCompareExchange(&plan.state,1,0)!=0) return 6;
    const auto deadline=GetTickCount64()+60000;
    while (WaitForSingleObject(parent.get(),125)==WAIT_TIMEOUT) {
        if (InterlockedCompareExchange(&plan.state,0,0)<0 || GetTickCount64()>=deadline) return 6;
    }
    DWORD code{};
    if (InterlockedCompareExchange(&plan.state,0,0)!=2 || !GetExitCodeProcess(parent.get(),&code) || code) return 6;
    if (installed) waitImageReleased(original,5000);
    if (digest(original)!=before || !regular(dir,true)) return 7;
    bool success=false,replaced=false;
    Handle verified(nullptr,CloseHandle);
    if (digest(target)==hash) {
        if (installed) {
            HANDLE child{};
            if (Installed(original) && start(target,L"/S",&child)) {
                Handle setup(child,CloseHandle);
                if (WaitForSingleObject(child,120000)==WAIT_OBJECT_0 &&
                    GetExitCodeProcess(child,&code) && !code && Installed(original) &&
                    registered(L"DisplayVersion")==version) {
                    verified=openRead(original);
                    success=verified && same(digest(verified.get()),registered(L"File.Lume")) &&
                        PackageIdentity(original,version,false);
                }
            }
        } else {
            // 同卷原位替换，文件锁或权限不足时原文件仍在。只重试短暂占用。
            for (int i=0;i<35;++i) {
                if (MoveFileExW(target.c_str(),original.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)) {
                    replaced=true;
                    verified=openRead(original);
                    success=verified && digest(verified.get())==hash;
                    break;
                }
                const auto error=GetLastError();
                if (error!=ERROR_SHARING_VIOLATION && error!=ERROR_ACCESS_DENIED) break;
                Sleep(100);
                if (digest(original)!=before || digest(target)!=hash) break;
            }
        }
    }
    lock.reset();
    const auto token=tag.substr(std::size(prefix)-1);
    if (success && start(original,successOption+token)) return 0;
    verified.reset();
    // 只有在新进程无法启动，或原文件已被替换但内容不符时，才用同副本还原快捷版。
    if (!installed && (replaced || success) && CopyFileW(helper.c_str(),target.c_str(),FALSE)) {
        for (int i=0;i<20;++i) {
            if (MoveFileExW(target.c_str(),original.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)) break;
            const auto error=GetLastError();
            if (error!=ERROR_SHARING_VIOLATION && error!=ERROR_ACCESS_DENIED) break;
            Sleep(75);
        }
    }
    auto restored=openRead(original);
    if (restored && digest(restored.get())==before && start(original,failureOption+token)) return 8;
    restored.reset();
    if (regular(target)) DeleteFileW(target.c_str());
    MessageBoxW(nullptr,L"请从微光桌面发布页重新下载。个人设置已保留。",L"无法重启微光桌面",MB_OK|MB_ICONERROR);
    return 9;
}
}

int Apply(std::wstring_view args) {
    if (args.empty() || args.size()>10 || args.find_first_not_of(L"0123456789")!=args.npos) return 4;
    const auto raw=wcstoull(std::wstring(args).c_str(),nullptr,10);
    if (!raw || raw>MAXDWORD) return 4;
    Handle mapping(reinterpret_cast<HANDLE>(raw),CloseHandle);
    auto plan=static_cast<Plan*>(MapViewOfFile(mapping.get(),FILE_MAP_ALL_ACCESS,0,0,sizeof(Plan)));
    if (!plan) {mapping.release();return 4;}
    const auto result=perform(*plan);
    UnmapViewOfFile(plan);
    return result;
}

bool CleanAfterRestart(std::wstring_view token) {
    if (!tokenValid(token)) return false;
    const auto root=folder(ImagePath());
    if (root.empty()) return false;
    const auto dir=root+L"\\"+prefix+std::wstring(token);
    if (!regular(dir,true)) return false;
    const auto helper=dir+helperName;
    // 单独传入一个合法标识不能触发对任意同名文件的清理。
    const auto package=dir+packageName;
    if (!product(helper,false) ||
        (regular(package) && !product(package,false) && !product(package,true))) return false;
    // 只移除本次暂存的两个固定文件，跳过链接，也不递归删除目录。
    for (int i=0;i<25 && regular(helper);++i) {
        if (DeleteFileW(helper.c_str())) break;
        Sleep(20);
    }
    clean(dir);
    return true;
}

} // namespace lume::update
