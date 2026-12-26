// 数据目录解析测试：优先级、UNC/设备路径/相对路径拒绝、探测注入、兜底链、
// 尾分隔符规整。注入探针保证确定性；defaultProbe 另有一条真实文件系统用例。
#include "data_dir.hpp"
#include "test_temp.hpp"

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <map>
#include <string>

using scanner::data_dir::Options;
using scanner::data_dir::resolve;
using scanner::data_dir::Source;

namespace {

#define CHECK(x)                                                                          \
    do {                                                                                  \
        if (!(x)) {                                                                       \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #x);             \
            std::exit(1);                                                                 \
        }                                                                                 \
    } while (0)

using ProbeMap = std::map<std::string, bool>;

scanner::data_dir::Probe probeFrom(const ProbeMap& map) {
    return [map](const std::string& dir) {
        const auto it = map.find(dir);
        return it != map.end() && it->second;
    };
}

} // namespace

int main() {
    // 1. 环境变量有效且可写 → 直接使用（最高优先级）。
    {
        Options options;
        options.envValue = "D:/env-dir";
        options.exeDir = "E:/app";
        options.appDataBase = "C:/appdata";
        const auto result = resolve(options, probeFrom({{"D:/env-dir", true}}));
        CHECK(result.source == Source::EnvOverride);
        CHECK(result.directory == "D:/env-dir");
        CHECK(result.warning.empty());
    }

    // 2. UNC / 设备路径 / 相对路径 → 拒绝并回落 exe\data。
    for (const char* bad : {"\\\\server\\share", "\\\\.\\pipe", "//server/share", "data",
                            "D:", "D:relative", "/root", "1:/invalid"}) {
        Options options;
        options.envValue = bad;
        options.exeDir = "E:/app";
        options.appDataBase = "C:/appdata";
        const auto result =
            resolve(options, probeFrom({{"E:/app/data", true}, {"C:/appdata/Bh3_Scanner", true}}));
        CHECK(result.source == Source::ExeData);
        CHECK(result.directory == "E:/app/data");
        CHECK(!result.warning.empty());
    }

    // 3. 环境变量目录探测失败 → 回落 exe\data。
    {
        Options options;
        options.envValue = "D:/env-dir";
        options.exeDir = "E:/app";
        options.appDataBase = "C:/appdata";
        const auto result = resolve(options, probeFrom({{"E:/app/data", true}}));
        CHECK(result.source == Source::ExeData);
        CHECK(result.directory == "E:/app/data");
        CHECK(!result.warning.empty());
    }

    // 4. exe\data 探测失败 → 兜底 LOCALAPPDATA\Bh3_Scanner。
    {
        Options options;
        options.exeDir = "E:/app";
        options.appDataBase = "C:/appdata";
        const auto result = resolve(options, probeFrom({{"C:/appdata/Bh3_Scanner", true}}));
        CHECK(result.source == Source::AppDataFallback);
        CHECK(result.directory == "C:/appdata/Bh3_Scanner");
    }

    // 5. 三层全部失败 → None，目录为空。
    {
        Options options;
        options.envValue = "D:/env-dir";
        options.exeDir = "E:/app";
        options.appDataBase = "C:/appdata";
        const auto result = resolve(options, probeFrom({}));
        CHECK(result.source == Source::None);
        CHECK(result.directory.empty());
    }

    // 6. 尾部分隔符被规整。
    {
        Options options;
        options.envValue = "D:/env-dir\\";
        const auto result = resolve(options, probeFrom({{"D:/env-dir", true}}));
        CHECK(result.source == Source::EnvOverride);
        CHECK(result.directory == "D:/env-dir");
    }

    // 7. envValue 为空 → 不走环境变量层。
    {
        Options options;
        options.exeDir = "E:/app";
        options.appDataBase = "C:/appdata";
        const auto result = resolve(options, probeFrom({{"E:/app/data", true}}));
        CHECK(result.source == Source::ExeData);
        CHECK(result.warning.empty());
    }

    // 8. defaultProbe 真实文件系统：临时目录可写、不可创建的路径失败。
    {
        const auto root = test_support::makeScratchDir(L"data-dir-probe");
        const auto dir = root / L"中文目录";
        std::filesystem::create_directory(dir);
        const auto existing = dir / L".__data_probe";
        std::ofstream(existing) << "keep";
        const std::string scratch = test_support::utf8(dir.wstring());
        CHECK(scanner::data_dir::defaultProbe(scratch));
        CHECK(std::filesystem::file_size(existing) == 4);
        CHECK(!scanner::data_dir::defaultProbe(test_support::utf8(existing.wstring())));
        Options options;
        options.exeDir = scratch;
        const auto result = resolve(options); // 默认探测
        CHECK(result.source == Source::ExeData);
        CHECK(result.directory == scratch + "/data");
        test_support::removeScratchDir(root);
    }

    // 9. 覆盖值为盘符根目录时，不能去掉最后一个分隔符而退化为盘符相对路径。
    for (const char* root : {"D:/", "d:\\"}) {
        Options options;
        options.envValue = root;
        const auto result = resolve(options, probeFrom({{root, true}}));
        CHECK(result.source == Source::EnvOverride);
        CHECK(result.directory == root);
        CHECK(scanner::data_dir::pathFromUtf8(result.directory).is_absolute());

        options.envValue.clear();
        options.exeDir = root;
        const std::string expected = std::string(root) + "data";
        CHECK(resolve(options, probeFrom({{expected, true}})).directory == expected);
    }

    std::cout << "data_dir_tests passed\n";
    return 0;
}
