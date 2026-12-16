#include "Services/UpdateInstall.h"
#include <fstream>

// 仅作为隔离升级的下一版，绝不启动桌面或访问用户设置。
int wmain(int argc,wchar_t** argv) {
    using namespace lume::update;
    if (argc!=2) return 1;
    const std::wstring_view args(argv[1]);
    if (!args.starts_with(successOption) || !CleanAfterRestart(args.substr(std::size(successOption)-1))) return 2;
    std::ofstream("updated.txt")<<"updated";
    return 0;
}
