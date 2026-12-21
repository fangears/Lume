#include "Diagnostics.h"

#include <dbghelp.h>
#include <shlobj.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <mutex>
#include <sstream>
#include <vector>

#ifndef LUME_VERSION_TEXT
#define LUME_VERSION_TEXT L"0.0.0"
#endif

namespace lume {
namespace {

std::mutex gLogMutex;
std::mutex gThrottleMutex;
std::string gLastDecisionKey;
ULONGLONG gLastDecisionAt{};

// 静态固定缓冲区供未处理异常回调使用，避免崩溃态中分配堆内存。
struct CrashContext {
    std::atomic<bool> installed{false};
    std::atomic<bool> handling{false};
    wchar_t dumpDir[MAX_PATH]{};
    wchar_t stateFile[MAX_PATH]{};
    void (*recover)(){};
    LPTOP_LEVEL_EXCEPTION_FILTER previous{};
} gCrash;

using MiniDumpWriteDumpFn = BOOL(WINAPI*)(HANDLE, DWORD, HANDLE, MINIDUMP_TYPE,
                                          PMINIDUMP_EXCEPTION_INFORMATION,
                                          PMINIDUMP_USER_STREAM_INFORMATION,
                                          PMINIDUMP_CALLBACK_INFORMATION);

bool WriteDumpToPath(const wchar_t* filePath, EXCEPTION_POINTERS* exceptionInfo) {
    HMODULE dbghelp = LoadLibraryExW(L"DbgHelp.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!dbghelp) return false;
    const auto writeDump = reinterpret_cast<MiniDumpWriteDumpFn>(GetProcAddress(dbghelp, "MiniDumpWriteDump"));
    bool ok = false;
    if (writeDump) {
        HANDLE file = CreateFileW(filePath, GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS,
                                  FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file != INVALID_HANDLE_VALUE) {
            MINIDUMP_EXCEPTION_INFORMATION info{};
            PMINIDUMP_EXCEPTION_INFORMATION infoPtr = nullptr;
            if (exceptionInfo) {
                info.ThreadId = GetCurrentThreadId();
                info.ExceptionPointers = exceptionInfo;
                info.ClientPointers = FALSE;
                infoPtr = &info;
            }
            ok = writeDump(GetCurrentProcess(), GetCurrentProcessId(), file, MiniDumpNormal,
                           infoPtr, nullptr, nullptr) != FALSE;
            CloseHandle(file);
            if (!ok) DeleteFileW(filePath);
        }
    }
    FreeLibrary(dbghelp);
    return ok;
}

void WriteCrashMarkerMinimal(const wchar_t* statePath, std::int64_t nowSec) {
    if (!statePath || !statePath[0]) return;
    int prevCrashes = 0;
    std::int64_t prevLastCrash = 0;
    bool prevSafe = false;
    HANDLE in = CreateFileW(statePath, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                            OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (in != INVALID_HANDLE_VALUE) {
        char buf[512]{};
        DWORD read{};
        if (ReadFile(in, buf, sizeof(buf) - 1, &read, nullptr) && read > 0) {
            buf[read] = '\0';
            if (const char* p = std::strstr(buf, "crashes=")) prevCrashes = std::atoi(p + 8);
            if (const char* p = std::strstr(buf, "lastCrash=")) prevLastCrash = std::atoll(p + 10);
            if (const char* p = std::strstr(buf, "safeMode=")) prevSafe = std::atoi(p + 9) != 0;
        }
        CloseHandle(in);
    }
    int nextCrashes = 1;
    if (prevLastCrash > 0 && nowSec - prevLastCrash <= Diagnostics::crashWindowSeconds && nowSec >= prevLastCrash)
        nextCrashes = prevCrashes + 1;
    const bool nextSafe = prevSafe || nextCrashes >= Diagnostics::crashLoopThreshold;
    char out[256]{};
    const int n = std::snprintf(out, sizeof(out),
                                "active=1\ncrashed=1\nsafeMode=%d\npid=%lu\nstart=%lld\nlastCrash=%lld\ncrashes=%d\n",
                                nextSafe ? 1 : 0, static_cast<unsigned long>(GetCurrentProcessId()),
                                static_cast<long long>(nowSec), static_cast<long long>(nowSec), nextCrashes);
    if (n <= 0) return;
    HANDLE f = CreateFileW(statePath, GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f != INVALID_HANDLE_VALUE) {
        DWORD written{};
        WriteFile(f, out, static_cast<DWORD>(n), &written, nullptr);
        CloseHandle(f);
    }
}

LONG WINAPI CrashFilter(EXCEPTION_POINTERS* exceptionInfo) {
    if (!gCrash.handling.exchange(true)) {
        const auto nowSec = Diagnostics::NowEpochSeconds();
        WriteCrashMarkerMinimal(gCrash.stateFile, nowSec);
        if (gCrash.dumpDir[0]) {
            CreateDirectoryW(gCrash.dumpDir, nullptr);
            SYSTEMTIME st{};
            GetSystemTime(&st);
            wchar_t dumpPath[MAX_PATH]{};
            swprintf_s(dumpPath, L"%s\\lume-%04u%02u%02u-%02u%02u%02u-%lu.dmp",
                       gCrash.dumpDir, st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond,
                       static_cast<unsigned long>(GetCurrentProcessId()));
            WriteDumpToPath(dumpPath, exceptionInfo);
        }
        if (gCrash.recover) gCrash.recover();
    }
    return gCrash.previous ? gCrash.previous(exceptionInfo) : EXCEPTION_CONTINUE_SEARCH;
}

std::uint32_t Crc32(const std::uint8_t* data, size_t size) {
    std::uint32_t crc = 0xffffffffu;
    for (size_t i = 0; i < size; ++i) {
        crc ^= data[i];
        for (int b = 0; b < 8; ++b)
            crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1u)));
    }
    return ~crc;
}

// 纯原生零依赖无压缩标准 ZIP（STORE 方法），资源管理器可直接双击打开。
struct ZipEntry {
    std::string name;
    std::string bytes;
};

bool WriteZipStore(const std::filesystem::path& path, const std::vector<ZipEntry>& entries) {
    std::error_code ec;
    if (path.has_parent_path()) std::filesystem::create_directories(path.parent_path(), ec);
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) return false;

    auto u16 = [&](std::uint16_t v) {
        const char b[2]{static_cast<char>(v & 0xff), static_cast<char>((v >> 8) & 0xff)};
        out.write(b, 2);
    };
    auto u32 = [&](std::uint32_t v) {
        const char b[4]{static_cast<char>(v & 0xff), static_cast<char>((v >> 8) & 0xff),
                        static_cast<char>((v >> 16) & 0xff), static_cast<char>((v >> 24) & 0xff)};
        out.write(b, 4);
    };

    struct Central {
        std::string name;
        std::uint32_t crc{};
        std::uint32_t size{};
        std::uint32_t offset{};
    };
    std::vector<Central> directory;
    directory.reserve(entries.size());

    SYSTEMTIME st{};
    GetLocalTime(&st);
    const std::uint16_t dosTime = static_cast<std::uint16_t>(((st.wHour & 0x1f) << 11) |
                                                             ((st.wMinute & 0x3f) << 5) |
                                                             ((st.wSecond / 2) & 0x1f));
    const std::uint16_t dosDate = static_cast<std::uint16_t>(((std::max<int>(1980, st.wYear) - 1980) << 9) |
                                                             ((st.wMonth & 0x0f) << 5) |
                                                             (st.wDay & 0x1f));

    for (const auto& entry : entries) {
        const auto pos = static_cast<std::uint64_t>(out.tellp());
        if (pos > 0xffffffffull || entry.bytes.size() > 0xffffffffull || entry.name.size() > 0xffffu) return false;
        const auto offset = static_cast<std::uint32_t>(pos);
        const auto size = static_cast<std::uint32_t>(entry.bytes.size());
        const auto crc = Crc32(reinterpret_cast<const std::uint8_t*>(entry.bytes.data()), entry.bytes.size());

        u32(0x04034b50u); // Local file header signature
        u16(20);          // Version needed
        u16(0x0800u);     // UTF-8 filename flag
        u16(0);           // Method = STORE
        u16(dosTime);
        u16(dosDate);
        u32(crc);
        u32(size);
        u32(size);
        u16(static_cast<std::uint16_t>(entry.name.size()));
        u16(0);
        out.write(entry.name.data(), static_cast<std::streamsize>(entry.name.size()));
        if (size) out.write(entry.bytes.data(), static_cast<std::streamsize>(size));
        directory.push_back({entry.name, crc, size, offset});
    }

    const auto cdStart = static_cast<std::uint32_t>(out.tellp());
    for (const auto& c : directory) {
        u32(0x02014b50u); // Central directory header
        u16(20);
        u16(20);
        u16(0x0800u);
        u16(0);
        u16(dosTime);
        u16(dosDate);
        u32(c.crc);
        u32(c.size);
        u32(c.size);
        u16(static_cast<std::uint16_t>(c.name.size()));
        u16(0);
        u16(0);
        u16(0);
        u16(0);
        u32(0);
        u32(c.offset);
        out.write(c.name.data(), static_cast<std::streamsize>(c.name.size()));
    }
    const auto cdEnd = static_cast<std::uint32_t>(out.tellp());
    u32(0x06054b50u); // End of central directory
    u16(0);
    u16(0);
    u16(static_cast<std::uint16_t>(directory.size()));
    u16(static_cast<std::uint16_t>(directory.size()));
    u32(cdEnd - cdStart);
    u32(cdStart);
    u16(0);
    out.flush();
    return out.good();
}

std::string WideToUtf8(std::wstring_view text) {
    if (text.empty()) return {};
    const int needed = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
                                           nullptr, 0, nullptr, nullptr);
    if (needed <= 0) return {};
    std::string out(static_cast<size_t>(needed), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
                        out.data(), needed, nullptr, nullptr);
    return out;
}

bool AsciiEqNoCase(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i)
        if (std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i])))
            return false;
    return true;
}

bool IsPathSep(char c) { return c == '\\' || c == '/'; }

bool IsEmailChar(char c) {
    const auto u = static_cast<unsigned char>(c);
    return std::isalnum(u) || c == '.' || c == '_' || c == '-' || c == '+';
}

} // namespace

Diagnostics::Diagnostics(std::filesystem::path root)
    : root_(root.empty() ? DefaultRoot() : std::move(root)) {}

std::filesystem::path Diagnostics::DefaultRoot() {
    PWSTR raw{};
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, KF_FLAG_DEFAULT, nullptr, &raw)) && raw) {
        std::filesystem::path dir(raw);
        CoTaskMemFree(raw);
        return dir / L"Lume" / L"diagnostics";
    }
    if (raw) CoTaskMemFree(raw);
    wchar_t temp[MAX_PATH]{};
    if (GetTempPathW(MAX_PATH, temp)) return std::filesystem::path(temp) / L"Lume" / L"diagnostics";
    return L"diagnostics";
}

std::int64_t Diagnostics::NowEpochSeconds() {
    using namespace std::chrono;
    return duration_cast<seconds>(system_clock::now().time_since_epoch()).count();
}

std::string Diagnostics::UtcDateNow() {
    SYSTEMTIME st{};
    GetSystemTime(&st);
    char buf[16]{};
    std::snprintf(buf, sizeof(buf), "%04u-%02u-%02u", st.wYear, st.wMonth, st.wDay);
    return buf;
}

std::string Diagnostics::UtcTimestampNow() {
    SYSTEMTIME st{};
    GetSystemTime(&st);
    char buf[32]{};
    std::snprintf(buf, sizeof(buf), "%04u-%02u-%02uT%02u:%02u:%02u.%03uZ",
                  st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
    return buf;
}

std::string Diagnostics::EscapeJson(std::string_view text) {
    std::string out;
    out.reserve(text.size() + 8);
    for (unsigned char c : text) {
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\b': out += "\\b"; break;
        case '\f': out += "\\f"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (c < 0x20) {
                char hex[8]{};
                std::snprintf(hex, sizeof(hex), "\\u%04x", c);
                out += hex;
            } else out.push_back(static_cast<char>(c));
        }
    }
    return out;
}

Diagnostics::State Diagnostics::ReadState() const {
    State s{};
    std::ifstream in(StateFile(), std::ios::binary);
    if (!in) return s;
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const auto eq = line.find('=');
        if (eq == std::string::npos) continue;
        const auto k = line.substr(0, eq);
        const auto v = line.substr(eq + 1);
        if (k == "active") s.active = v == "1";
        else if (k == "crashed") s.crashed = v == "1";
        else if (k == "safeMode") s.safeMode = v == "1";
        else if (k == "pid") s.pid = static_cast<DWORD>(std::strtoul(v.c_str(), nullptr, 10));
        else if (k == "start") s.startSec = std::strtoll(v.c_str(), nullptr, 10);
        else if (k == "lastCrash") s.lastCrashSec = std::strtoll(v.c_str(), nullptr, 10);
        else if (k == "crashes") s.crashCount = std::atoi(v.c_str());
    }
    return s;
}

bool Diagnostics::WriteState(const State& state) const {
    std::error_code ec;
    std::filesystem::create_directories(root_, ec);
    const auto target = StateFile();
    const auto temp = root_ / L"session.state.tmp";
    {
        std::ofstream out(temp, std::ios::binary | std::ios::trunc);
        if (!out) return false;
        out << "active=" << (state.active ? 1 : 0) << "\n"
            << "crashed=" << (state.crashed ? 1 : 0) << "\n"
            << "safeMode=" << (state.safeMode ? 1 : 0) << "\n"
            << "pid=" << static_cast<unsigned long>(state.pid) << "\n"
            << "start=" << state.startSec << "\n"
            << "lastCrash=" << state.lastCrashSec << "\n"
            << "crashes=" << state.crashCount << "\n";
        out.flush();
        if (!out.good()) return false;
    }
    return MoveFileExW(temp.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != FALSE;
}

SessionOutcome Diagnostics::BeginSession(std::int64_t nowSec, DWORD pid, bool forceSafeMode) {
    SessionOutcome outcome{};
    std::error_code ec;
    std::filesystem::create_directories(LogsDir(), ec);
    std::filesystem::create_directories(DumpsDir(), ec);
    PruneLogs();
    PruneDumps();

    const State prev = ReadState();
    int crashes = prev.crashCount;
    std::int64_t lastCrash = prev.lastCrashSec;
    bool safe = forceSafeMode || prev.safeMode;

    // 超过崩溃统计时间窗后自动清零历史崩溃计数。
    if (lastCrash > 0 && (nowSec < lastCrash || nowSec - lastCrash > crashWindowSeconds)) {
        crashes = 0;
        if (!forceSafeMode) safe = false;
    }

    if (prev.active) {
        outcome.recoveredFromUnclean = true;
        if (prev.crashed) {
            // 异常钩子已经写过 crashed=1 和 crashes++；此处按窗口直接判定是否进入安全模式。
            if (crashes >= crashLoopThreshold) safe = true;
        } else {
            const std::int64_t lived = prev.startSec > 0 && nowSec >= prev.startSec ? (nowSec - prev.startSec) : 0;
            if (lived >= healthyRuntimeSeconds) {
                // 上次健康运行超过阈值后才异常断电/强制关机：只标记需恢复外壳，不误判为崩溃循环。
                outcome.previousPowerLoss = true;
            } else {
                // 短时间启动即死（如未捕获原生崩溃/快速强退循环）：计入崩溃循环。
                if (lastCrash > 0 && nowSec >= lastCrash && nowSec - lastCrash <= crashWindowSeconds) ++crashes;
                else crashes = 1;
                lastCrash = nowSec;
                if (crashes >= crashLoopThreshold) safe = true;
            }
        }
    }

    safeMode_ = safe;
    crashCount_ = crashes;
    sessionPid_ = pid;
    sessionStart_ = nowSec;
    lastCrash_ = lastCrash;
    outcome.safeMode = safeMode_;
    outcome.crashCount = crashCount_;

    WriteState({true, false, safeMode_, sessionPid_, sessionStart_, lastCrash_, crashCount_});
    if (outcome.safeMode) {
        Log("warn", "lifecycle", "safe_mode_entered", forceSafeMode ? "cli_flag" : "crash_loop",
            "crashes=" + std::to_string(crashCount_));
    } else if (outcome.previousPowerLoss) {
        Log("warn", "lifecycle", "unclean_previous_session", "power_loss_or_kill", "shell_recovery_requested");
    } else if (outcome.recoveredFromUnclean) {
        Log("warn", "lifecycle", "unclean_previous_session", "previous_crash",
            "crashes=" + std::to_string(crashCount_));
    } else {
        Log("info", "lifecycle", "session_start", "normal", "");
    }
    return outcome;
}

void Diagnostics::MarkHealthy(std::int64_t nowSec) {
    crashCount_ = 0;
    lastCrash_ = 0;
    safeMode_ = false;
    WriteState({true, false, false, sessionPid_, sessionStart_ ? sessionStart_ : nowSec, 0, 0});
    Log("info", "lifecycle", "session_healthy", "stability_window_reached", "");
}

void Diagnostics::MarkCrash(std::int64_t nowSec) {
    if (lastCrash_ > 0 && nowSec >= lastCrash_ && nowSec - lastCrash_ <= crashWindowSeconds) ++crashCount_;
    else crashCount_ = 1;
    lastCrash_ = nowSec;
    if (crashCount_ >= crashLoopThreshold) safeMode_ = true;
    WriteState({true, true, safeMode_, sessionPid_, sessionStart_ ? sessionStart_ : nowSec, lastCrash_, crashCount_});
    Log("error", "lifecycle", "crash_recorded", safeMode_ ? "crash_loop" : "unhandled_exception",
        "crashes=" + std::to_string(crashCount_));
}

void Diagnostics::EndSession(std::int64_t nowSec) {
    // 正常退出后清除活跃与安全模式标记，下次启动恢复正常模式。
    Log("info", "lifecycle", "session_end", "clean_exit", "");
    safeMode_ = false;
    crashCount_ = 0;
    lastCrash_ = 0;
    WriteState({false, false, false, 0, nowSec, 0, 0});
}

void Diagnostics::Log(std::string_view level, std::string_view category, std::string_view event,
                      std::string_view reason, std::string_view detail, std::string_view dateOverride) {
    std::lock_guard<std::mutex> lock(gLogMutex);
    std::error_code ec;
    const auto dir = LogsDir();
    std::filesystem::create_directories(dir, ec);
    const std::string date = dateOverride.empty() ? UtcDateNow() : std::string(dateOverride);
    const auto file = dir / (L"lume-" + std::wstring(date.begin(), date.end()) + L".jsonl");

    const auto existingSize = std::filesystem::exists(file, ec) ? std::filesystem::file_size(file, ec) : 0ull;
    if (!ec && existingSize >= maxLogBytesPerDay) return;

    std::string line;
    line.reserve(160 + detail.size());
    line += "{\"ts\":\"";
    line += UtcTimestampNow();
    line += "\",\"level\":\"";
    line += EscapeJson(level);
    line += "\",\"cat\":\"";
    line += EscapeJson(category);
    line += "\",\"event\":\"";
    line += EscapeJson(event);
    if (!reason.empty()) {
        line += "\",\"reason\":\"";
        line += EscapeJson(reason);
    }
    if (!detail.empty()) {
        line += "\",\"detail\":\"";
        line += EscapeJson(Redact(detail));
    }
    line += "\"}\n";

    std::ofstream out(file, std::ios::binary | std::ios::app);
    if (out) out.write(line.data(), static_cast<std::streamsize>(line.size()));
}

void Diagnostics::PruneLogs() {
    std::error_code ec;
    const auto dir = LogsDir();
    if (!std::filesystem::exists(dir, ec)) return;
    std::vector<std::filesystem::path> files;
    for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
        if (!entry.is_regular_file(ec)) continue;
        const auto name = entry.path().filename().wstring();
        if (name.starts_with(L"lume-") && name.ends_with(L".jsonl")) files.push_back(entry.path());
    }
    if (static_cast<int>(files.size()) <= maxLogDays) return;
    std::sort(files.begin(), files.end()); // YYYY-MM-DD 字典序即时间序
    const size_t removeCount = files.size() - static_cast<size_t>(maxLogDays);
    for (size_t i = 0; i < removeCount; ++i) std::filesystem::remove(files[i], ec);
}

void Diagnostics::PruneDumps() {
    std::error_code ec;
    const auto dir = DumpsDir();
    if (!std::filesystem::exists(dir, ec)) return;
    std::vector<std::filesystem::path> files;
    for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
        if (!entry.is_regular_file(ec)) continue;
        if (entry.path().extension() == L".dmp") files.push_back(entry.path());
    }
    if (static_cast<int>(files.size()) <= maxDumps) return;
    std::sort(files.begin(), files.end());
    const size_t removeCount = files.size() - static_cast<size_t>(maxDumps);
    for (size_t i = 0; i < removeCount; ++i) std::filesystem::remove(files[i], ec);
}

std::filesystem::path Diagnostics::WriteMiniDump(EXCEPTION_POINTERS* exceptionInfo) {
    std::error_code ec;
    const auto dir = DumpsDir();
    std::filesystem::create_directories(dir, ec);
    SYSTEMTIME st{};
    GetSystemTime(&st);
    static std::atomic<unsigned> seq{0};
    wchar_t name[96]{};
    swprintf_s(name, L"lume-%04u%02u%02u-%02u%02u%02u-%lu-%u.dmp",
               st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond,
               static_cast<unsigned long>(GetCurrentProcessId()), ++seq);
    const auto path = dir / name;
    if (!WriteDumpToPath(path.c_str(), exceptionInfo)) return {};
    PruneDumps();
    return path;
}

std::string Diagnostics::Redact(std::string_view input) {
    std::string out;
    out.reserve(input.size());
    size_t i = 0;
    while (i < input.size()) {
        // 1. 脱敏 Windows 用户目录路径：X:\Users\<username> 或 X:/Users/<username>
        if (i + 9 <= input.size() && std::isalpha(static_cast<unsigned char>(input[i])) &&
            input[i + 1] == ':' && IsPathSep(input[i + 2]) &&
            AsciiEqNoCase(input.substr(i + 3, 5), "users") && IsPathSep(input[i + 8])) {
            out.append(input.substr(i, 9));
            out += "<USER>";
            i += 9;
            while (i < input.size() && !IsPathSep(input[i]) && !std::isspace(static_cast<unsigned char>(input[i])) &&
                   input[i] != '"' && input[i] != '\'' && input[i] != ',' && input[i] != ';') ++i;
            continue;
        }
        // 2. 脱敏 UNC 共享路径：\\server\share...
        if (i + 3 < input.size() && input[i] == '\\' && input[i + 1] == '\\' &&
            std::isalnum(static_cast<unsigned char>(input[i + 2]))) {
            out += "\\\\<HOST>";
            i += 2;
            while (i < input.size() && !IsPathSep(input[i]) && !std::isspace(static_cast<unsigned char>(input[i])) &&
                   input[i] != '"' && input[i] != '\'') ++i;
            if (i < input.size() && IsPathSep(input[i])) {
                out += "\\<SHARE>";
                ++i;
                while (i < input.size() && !IsPathSep(input[i]) && !std::isspace(static_cast<unsigned char>(input[i])) &&
                       input[i] != '"' && input[i] != '\'') ++i;
            }
            continue;
        }
        // 3. 脱敏邮箱地址 local@domain.tld
        if (input[i] == '@' && !out.empty() && IsEmailChar(out.back())) {
            size_t domainEnd = i + 1;
            bool hasDot = false;
            while (domainEnd < input.size() && IsEmailChar(input[domainEnd])) {
                if (input[domainEnd] == '.') hasDot = true;
                ++domainEnd;
            }
            if (hasDot && domainEnd > i + 3) {
                while (!out.empty() && IsEmailChar(out.back())) out.pop_back();
                out += "<EMAIL>";
                i = domainEnd;
                continue;
            }
        }
        out.push_back(input[i++]);
    }
    return out;
}

ExportResult Diagnostics::ExportBundle(const DiagnosticsSummary& summary,
                                       const std::filesystem::path& targetZip,
                                       bool includeRawDumps) {
    ExportResult result{};
    std::error_code ec;
    std::filesystem::path dest = targetZip;
    if (dest.empty()) {
        std::filesystem::create_directories(ExportsDir(), ec);
        SYSTEMTIME st{};
        GetLocalTime(&st);
        wchar_t name[96]{};
        swprintf_s(name, L"lume-diagnostics-%04u%02u%02u-%02u%02u%02u.zip",
                   st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
        dest = ExportsDir() / name;
    }

    std::vector<ZipEntry> entries;
    std::vector<std::filesystem::path> dumpFiles;
    if (std::filesystem::exists(DumpsDir(), ec)) {
        for (const auto& entry : std::filesystem::directory_iterator(DumpsDir(), ec)) {
            if (entry.is_regular_file(ec) && entry.path().extension() == L".dmp")
                dumpFiles.push_back(entry.path());
        }
        std::sort(dumpFiles.begin(), dumpFiles.end());
    }

    // 读取并脱敏最近日志文件。
    if (std::filesystem::exists(LogsDir(), ec)) {
        std::vector<std::filesystem::path> logFiles;
        for (const auto& entry : std::filesystem::directory_iterator(LogsDir(), ec)) {
            if (entry.is_regular_file(ec) && entry.path().extension() == L".jsonl")
                logFiles.push_back(entry.path());
        }
        std::sort(logFiles.begin(), logFiles.end());
        for (const auto& logPath : logFiles) {
            std::ifstream in(logPath, std::ios::binary);
            if (!in) continue;
            std::ostringstream ss;
            ss << in.rdbuf();
            entries.push_back({"logs/" + WideToUtf8(logPath.filename().wstring()), Redact(ss.str())});
            ++result.logFiles;
        }
    }

    // 原始转储默认不入包，仅记录文件名与数量元数据供排障定位。
    if (includeRawDumps) {
        for (const auto& dumpPath : dumpFiles) {
            std::ifstream in(dumpPath, std::ios::binary);
            if (!in) continue;
            std::ostringstream ss;
            ss << in.rdbuf();
            entries.push_back({"dumps/" + WideToUtf8(dumpPath.filename().wstring()), ss.str()});
        }
    } else {
        result.dumpFilesSkipped = static_cast<int>(dumpFiles.size());
    }

    // 构造脱敏汇总 summary.json。
    std::ostringstream json;
    const std::string ver = summary.version.empty() ? WideToUtf8(LUME_VERSION_TEXT) : summary.version;
    json << "{\n"
         << "  \"schema\": \"lume-diagnostics-1\",\n"
         << "  \"exportedAtUtc\": \"" << UtcTimestampNow() << "\",\n"
         << "  \"version\": \"" << EscapeJson(ver) << "\",\n"
         << "  \"windowsVersion\": \"" << EscapeJson(summary.windowsVersion) << "\",\n"
         << "  \"safeMode\": " << (summary.safeMode || safeMode_ ? "true" : "false") << ",\n"
         << "  \"crashCount\": " << std::max(summary.crashCount, crashCount_) << ",\n"
         << "  \"rawDumpsIncluded\": " << (includeRawDumps ? "true" : "false") << ",\n"
         << "  \"dumpCount\": " << dumpFiles.size() << ",\n"
         << "  \"dumps\": [";
    for (size_t i = 0; i < dumpFiles.size(); ++i) {
        if (i) json << ", ";
        json << "\"" << EscapeJson(WideToUtf8(dumpFiles[i].filename().wstring())) << "\"";
    }
    json << "],\n"
         << "  \"settings\": {\n"
         << "    \"showDock\": " << (summary.showDock ? "true" : "false") << ",\n"
         << "    \"showMenuBar\": " << (summary.showMenuBar ? "true" : "false") << ",\n"
         << "    \"hideTaskbar\": " << (summary.hideTaskbar ? "true" : "false") << ",\n"
         << "    \"showZones\": " << (summary.showZones ? "true" : "false") << ",\n"
         << "    \"stageMode\": " << (summary.stageMode ? "true" : "false") << ",\n"
         << "    \"displayCount\": " << summary.displayCount << "\n"
         << "  }\n"
         << "}\n";
    entries.insert(entries.begin(), {"summary.json", Redact(json.str())});

    if (!WriteZipStore(dest, entries)) {
        result.error = "无法写入诊断包文件。";
        return result;
    }
    result.ok = true;
    result.path = dest;
    Log("info", "diagnostics", "bundle_exported", includeRawDumps ? "with_dumps" : "redacted_no_dumps",
        "logs=" + std::to_string(result.logFiles) + ",dumpsSkipped=" + std::to_string(result.dumpFilesSkipped));
    return result;
}

Diagnostics& Diagnostics::Instance() {
    static Diagnostics instance;
    return instance;
}

void Diagnostics::InstallCrashHandler(Diagnostics& target, void (*onCrashRecover)()) {
    std::error_code ec;
    std::filesystem::create_directories(target.DumpsDir(), ec);
    const auto dDir = target.DumpsDir().wstring();
    const auto sFile = target.StateFile().wstring();
    wcsncpy_s(gCrash.dumpDir, dDir.c_str(), _TRUNCATE);
    wcsncpy_s(gCrash.stateFile, sFile.c_str(), _TRUNCATE);
    gCrash.recover = onCrashRecover;
    gCrash.handling = false;
    if (!gCrash.installed.exchange(true)) {
        gCrash.previous = SetUnhandledExceptionFilter(CrashFilter);
    }
}

void Diagnostics::UninstallCrashHandler() {
    if (gCrash.installed.exchange(false)) {
        SetUnhandledExceptionFilter(gCrash.previous);
        gCrash.previous = nullptr;
        gCrash.recover = nullptr;
    }
}

void Diagnostics::LogDecision(std::string_view category, std::string_view event,
                              std::string_view reason, std::string_view detail) {
    std::string key;
    key.reserve(category.size() + event.size() + reason.size() + 4);
    key.append(category);
    key.push_back('|');
    key.append(event);
    key.push_back('|');
    key.append(reason);
    const auto now = GetTickCount64();
    {
        std::lock_guard<std::mutex> lock(gThrottleMutex);
        if (key == gLastDecisionKey && now - gLastDecisionAt < 1500) return;
        gLastDecisionKey = std::move(key);
        gLastDecisionAt = now;
    }
    Instance().Log("info", category, event, reason, detail);
}

} // namespace lume
