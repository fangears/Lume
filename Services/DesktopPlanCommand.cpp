#include "DesktopPlan.h"
#include "Agent.h"
#include "UpdateInstall.h"
#include "src/Model.h"
#include <shellapi.h>
#include <shlobj.h>
#include <roapi.h>
#include <winrt/base.h>
#include <algorithm>
#include <cstring>

namespace lume {
namespace {
using namespace desktop;
constexpr ULONG_PTR planMessage=0x4c4d5031;
constexpr ULONG_PTR agentMessage=0x4c4d4131;
constexpr LRESULT busyReply=100;
struct Request {GUID reply;Operation operation;};
constexpr DWORD replySize=sizeof(DWORD)+maxReplyBytes;
using ViewPtr=std::unique_ptr<void,decltype(&UnmapViewOfFile)>;

bool sameServer(HWND board,DWORD& pid) {
    pid=0;
    if (!board || !GetWindowThreadProcessId(board,&pid) || !pid) return false;
    const auto self=update::ImagePath();
    winrt::handle process(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,FALSE,pid));
    if (self.empty() || !process) return false;
    const auto other=update::ImagePath(process.get());
    DWORD current{};
    return !other.empty() && CompareStringOrdinal(self.c_str(),-1,other.c_str(),-1,TRUE)==CSTR_EQUAL &&
           GetWindowThreadProcessId(board,&current) && current==pid;
}

bool validReplyView(void* view) noexcept {
    MEMORY_BASIC_INFORMATION info{};
    return view && VirtualQuery(view,&info,sizeof(info)) && info.State==MEM_COMMIT &&
           info.Type==MEM_MAPPED && info.RegionSize>=replySize &&
           !(info.Protect&(PAGE_GUARD|PAGE_NOACCESS)) &&
           (info.Protect&(PAGE_READWRITE|PAGE_EXECUTE_READWRITE));
}

bool writeSharedReply(void* view,DWORD size,const char* data) noexcept {
    if (!validReplyView(view)) return false;
    __try {
        std::memcpy(view,&size,sizeof(size));
        if (size) std::memcpy(static_cast<char*>(view)+sizeof(size),data,size);
        return true;
    } __except (GetExceptionCode()==EXCEPTION_ACCESS_VIOLATION || GetExceptionCode()==EXCEPTION_IN_PAGE_ERROR
                ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH) {
        return false;
    }
}

struct Apartment {
    HRESULT result=RoInitialize(RO_INIT_SINGLETHREADED);
    ~Apartment() {if (SUCCEEDED(result)) RoUninitialize();}
};

std::wstring replyName(const GUID& id) {
    wchar_t guid[40]{};
    StringFromGUID2(id,guid,40);
    return std::wstring(L"Local\\Lume.Desktop.Plan.")+guid;
}

bool readPlan(const wchar_t* path,std::string& bytes) {
    winrt::file_handle file(CreateFileW(path,GENERIC_READ,FILE_SHARE_READ,nullptr,
                                       OPEN_EXISTING,FILE_FLAG_SEQUENTIAL_SCAN,nullptr));
    LARGE_INTEGER size{};
    if (!file || GetFileType(file.get())!=FILE_TYPE_DISK || !GetFileSizeEx(file.get(),&size) ||
        size.QuadPart<=0 || size.QuadPart>static_cast<LONGLONG>(maxPlanBytes)) return false;
    bytes.resize(size.LowPart);
    DWORD count{};
    return ReadFile(file.get(),bytes.data(),size.LowPart,&count,nullptr) && count==size.LowPart;
}

bool readInput(std::string& bytes) {
    const HANDLE input=GetStdHandle(STD_INPUT_HANDLE);
    if (!input || input==INVALID_HANDLE_VALUE || GetFileType(input)==FILE_TYPE_CHAR) return false;
    char block[16384];
    for (;;) {
        DWORD count{};
        if (!ReadFile(input,block,sizeof(block),&count,nullptr))
            return GetLastError()==ERROR_BROKEN_PIPE && !bytes.empty();
        if (!count) return !bytes.empty();
        if (count>maxPlanBytes-bytes.size()) return false;
        bytes.append(block,count);
    }
}

bool writeResult(HANDLE file,std::string bytes) {
    bytes+='\n';
    DWORD mode{},count{};
    if (GetConsoleMode(file,&mode)) {
        const auto wide=winrt::to_hstring(bytes);
        for (DWORD offset=0;offset<wide.size();offset+=count)
            if (!WriteConsoleW(file,wide.c_str()+offset,std::min<DWORD>(16384,wide.size()-offset),&count,nullptr) ||
                !count) return false;
    } else {
        for (DWORD offset=0;offset<bytes.size();offset+=count)
            if (!WriteFile(file,bytes.data()+offset,DWORD(bytes.size()-offset),&count,nullptr) ||
                !count) return false;
    }
    return true;
}

Result command(const wchar_t* boardClass,const wchar_t* instanceLock,int argc,wchar_t** args) {
    const std::wstring_view option=argc>=2?args[1]:L"";
    Operation op;
    if (option==L"--desktop-list" && argc==2) op=Operation::List;
    else if (option==L"--desktop-preview" && argc==3) op=Operation::Preview;
    else if (option==L"--desktop-apply" && argc==3) op=Operation::Apply;
    else if ((option==L"--agent-help" || option==L"--agent") && argc==2) return agent::Help();
    else if (option==L"--agent-list" && (argc==2 || argc==3)) {
        const std::wstring_view scope=argc==3?args[2]:L"all";
        if (scope==L"settings") op=Operation::AgentSettings;
        else if (scope==L"desktop") op=Operation::AgentDesktop;
        else if (scope==L"runtime") op=Operation::AgentRuntime;
        else if (scope==L"all") op=Operation::AgentList;
        else return Failure(2,L"清单范围只支持 settings、desktop、runtime 或 all。");
    } else if (option==L"--agent-preview" && argc==3) op=Operation::AgentPreview;
    else if (option==L"--agent-apply" && argc==3) op=Operation::AgentApply;
    else if (option==L"--agent-action" && argc==3) op=Operation::AgentAction;
    else if (option.starts_with(L"--agent")) return Failure(2,L"参数错误，请运行 --agent-help 查看操作说明。");
    else return Failure(2,L"请指定 --desktop-list、--desktop-preview 计划文件或 --desktop-apply 计划文件。");
    std::string bytes;
    if (op==Operation::Preview || op==Operation::Apply || op>=Operation::AgentPreview) {
        const bool input=AgentOperation(op) && std::wstring_view(args[2])==L"-";
        if (!(input?readInput(bytes):readPlan(args[2],bytes)))
            return Failure(3,L"无法读取计划，请检查文件或标准输入是否为空或超过 1 兆字节。");
    }
    winrt::handle lock(CreateMutexW(nullptr,FALSE,instanceLock));
    if (!lock) return Failure(5,L"无法确认桌面实例状态。");
    if (GetLastError()==ERROR_ALREADY_EXISTS) {
        const auto board=FindWindowW(boardClass,nullptr);
        if (!board) return Failure(5,L"微光正在启动或退出，请稍后重试。");
        DWORD pid{};
        if (!sameServer(board,pid)) return Failure(5,L"无法确认正在运行的微光桌面实例。");
        if (op==Operation::AgentAction) AllowSetForegroundWindow(pid);
        return Forward(board,op,bytes);
    }
    // 未启动时也占用同一把锁，防止另一个实例在读写布局的间隙载入旧设置。
    return Offline(DesktopSettingsPath(op==Operation::Apply || op==Operation::AgentApply),op,bytes);
}
}

desktop::Result desktop::Offline(const std::wstring& settings,Operation op,std::string_view bytes,DesktopService* source) {
    if (op==Operation::AgentAction) return Failure(5,L"即时操作需要先启动微光桌面。");
    Model model;
    if (settings.empty()) return Failure(4,L"无法访问设置目录。");
    if (GetFileAttributesW(settings.c_str())==INVALID_FILE_ATTRIBUTES) {
        if (GetLastError()!=ERROR_FILE_NOT_FOUND && GetLastError()!=ERROR_PATH_NOT_FOUND)
            return Failure(4,L"无法确认原有设置。");
    } else if (!model.Load(settings)) return Failure(4,L"现有布局无法读取，已保留原文件。");
    if (!AgentOperation(op) || agent::NeedsDesktop(op,bytes)) {
        bool complete{};
        model.files=source?source->Snapshot(false,&complete):DesktopService{}.Snapshot(false,&complete);
        if (!complete) return Failure(4,L"无法完整读取个人或公共桌面，未修改布局。");
        model.Classify();
    }
    if (AgentOperation(op)) {
        agent::ReadDisplays(model);
        auto env=agent::Local();
        return agent::Evaluate(model,settings,op,bytes,env);
    }
    return Evaluate(model,settings,op,bytes);
}

std::wstring DesktopSettingsPath(bool create) {
    PWSTR dir{};
    if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData,0,nullptr,&dir))) return {};
    std::wstring path=dir;
    CoTaskMemFree(dir);
    path+=L"\\Lume";
    if (create && !CreateDirectoryW(path.c_str(),nullptr) && GetLastError()!=ERROR_ALREADY_EXISTS) return {};
    return path+L"\\desktop.layout";
}

int DesktopPlanCommand(const wchar_t* boardClass,const wchar_t* instanceLock) {
    Apartment apartment;
    int argc{};
    auto args=CommandLineToArgvW(GetCommandLineW(),&argc);
    if (!args) return 2;
    std::unique_ptr<void,decltype(&LocalFree)> release(args,LocalFree);
    winrt::file_handle output;
    HANDLE target=GetStdHandle(STD_OUTPUT_HANDLE);
    if (argc>=4 && std::wstring_view(args[argc-2])==L"--output") {
        const std::wstring_view name=args[argc-1];
        // 只允许新建结果文件，避免覆盖计划、桌面原件或当前设置。
        if (name.size()<=5 || _wcsicmp(name.data()+name.size()-5,L".json")) return 2;
        output.attach(CreateFileW(name.data(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr));
        if (!output) return 4;
        target=output.get();
        argc-=2;
    } else if (!target || target==INVALID_HANDLE_VALUE) {
        if (!AttachConsole(ATTACH_PARENT_PROCESS)) return 4;
        target=GetStdHandle(STD_OUTPUT_HANDLE);
    }
    if (!target || target==INVALID_HANDLE_VALUE) return 4;
    auto result=command(boardClass,instanceLock,argc,args);
    return writeResult(target,std::move(result.json))?result.code:4;
}

// 命令进程负责文件读写。常驻进程只收计划正文，不接受输入或输出文件路径。
// 回复放在调用者新建的会话内存中，不添加常驻线程、端口、临时文件或轮询。
desktop::Result desktop::Forward(HWND board,Operation op,std::string_view bytes) {
    Request request{{},op};
    if (bytes.size()>maxPlanBytes || FAILED(CoCreateGuid(&request.reply)))
        return Failure(3,L"无法发送计划。");
    winrt::handle mapping(CreateFileMappingW(INVALID_HANDLE_VALUE,nullptr,PAGE_READWRITE,0,
                                            replySize,replyName(request.reply).c_str()));
    if (!mapping || GetLastError()==ERROR_ALREADY_EXISTS) return Failure(4,L"无法创建回复区。");
    ViewPtr view(MapViewOfFile(mapping.get(),FILE_MAP_READ,0,0,replySize),UnmapViewOfFile);
    if (!view) return Failure(4,L"无法读取回复区。");
    std::string data(reinterpret_cast<const char*>(&request),sizeof(request));
    data+=bytes;
    COPYDATASTRUCT payload{AgentOperation(op)?agentMessage:planMessage,DWORD(data.size()),data.data()};
    const auto until=GetTickCount64()+5000;
    DWORD_PTR status{};
    for (;;) {
        if (!SendMessageTimeoutW(board,WM_COPYDATA,0,reinterpret_cast<LPARAM>(&payload),
            SMTO_ABORTIFHUNG|SMTO_BLOCK|SMTO_ERRORONEXIT,10000,&status))
            return Failure(7,L"未收到确认，请先重新读取清单核对状态。");
        if (status!=busyReply) break;
        // 仅在明确未处理（例如正在读取桌面）时等待。超时或结果不明绝不重放应用请求。
        if (GetTickCount64()>=until) return Failure(5,L"桌面正在更新或编辑，请稍后重试。");
        Sleep(80);
    }
    DWORD size{};
    std::memcpy(&size,view.get(),sizeof(size));
    if (!status || status>8 || !size || size>maxReplyBytes)
        return Failure(7,L"当前实例未返回有效结果，请核对版本并重新读取清单。");
    return {int(status-1),std::string(static_cast<const char*>(view.get())+sizeof(size),size)};
}

bool IsDesktopPlan(LPARAM data) {
    const auto* payload=reinterpret_cast<const COPYDATASTRUCT*>(data);
    if (!payload || !payload->lpData || payload->cbData<sizeof(Request) ||
        payload->cbData>sizeof(Request)+desktop::maxPlanBytes) return false;
    Request request{};
    std::memcpy(&request,payload->lpData,sizeof(request));
    return (payload->dwData==planMessage && request.operation<=desktop::Operation::Apply) ||
           (payload->dwData==agentMessage && desktop::AgentOperation(request.operation));
}

bool PlanNeedsDesktop(LPARAM data) {
    if (!IsDesktopPlan(data)) return false;
    const auto& payload=*reinterpret_cast<const COPYDATASTRUCT*>(data);
    if (payload.dwData==planMessage) return true;
    Request request{};
    std::memcpy(&request,payload.lpData,sizeof(request));
    return agent::NeedsDesktop(request.operation,
        {static_cast<const char*>(payload.lpData)+sizeof(request),payload.cbData-sizeof(request)});
}

bool PlanMutatesDesktop(LPARAM data) {
    if (!IsDesktopPlan(data)) return false;
    const auto& payload=*reinterpret_cast<const COPYDATASTRUCT*>(data);
    if (payload.dwData!=planMessage) return false;
    Request request{};
    std::memcpy(&request,payload.lpData,sizeof(request));
    return request.operation==desktop::Operation::Apply;
}

LRESULT HandleDesktopPlan(Model& current,const std::wstring& settings,LPARAM data,bool busy,bool& changed,bool incomplete,
                          const desktop::AgentHandler& handler) {
    changed=false;
    if (!IsDesktopPlan(data)) return 0;
    if (busy) return busyReply;
    const auto& payload=*reinterpret_cast<const COPYDATASTRUCT*>(data);
    Request request{};
    std::memcpy(&request,payload.lpData,sizeof(request));
    winrt::handle mapping(OpenFileMappingW(FILE_MAP_WRITE,FALSE,replyName(request.reply).c_str()));
    if (!mapping) return 0;
    ViewPtr view(MapViewOfFile(mapping.get(),FILE_MAP_WRITE,0,0,replySize),UnmapViewOfFile);
    if (!validReplyView(view.get())) return 0;
    Apartment apartment;
    std::string_view bytes(static_cast<const char*>(payload.lpData)+sizeof(request),payload.cbData-sizeof(request));
    if (payload.dwData==agentMessage && !handler) return 0;
    const auto result=incomplete?desktop::Failure(4,L"无法完整读取个人或公共桌面，未修改布局。"):
                      payload.dwData==agentMessage?handler(request.operation,bytes):
                      desktop::Evaluate(current,settings,request.operation,bytes);
    if (result.json.size()>desktop::maxReplyBytes) return 0;
    const auto size=DWORD(result.json.size());
    if (!writeSharedReply(view.get(),size,result.json.data())) return 0;
    changed=!result.code && request.operation==desktop::Operation::Apply;
    return result.code+1;
}
} // namespace lume
