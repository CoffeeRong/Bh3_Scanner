// One-shot exporter: renders the drawn application icon (app/icon_art.hpp) to
// PNG files of every Windows icon size, ready to be packed into appicon.ico by
// tools/pack_icon.mjs. Usage: icon_export.exe <output-directory>
#include <QGuiApplication>
#include <QPixmap>

#include <cstdio>
#include <filesystem>

#include "icon_art.hpp"

int main(int argc, char** argv) {
    QGuiApplication app(argc, argv);
    if (argc < 2) {
        std::puts("usage: icon_export.exe <output-directory>");
        return 1;
    }
    const std::filesystem::path outDir = argv[1];
    std::filesystem::create_directories(outDir);
    for (int size : {16, 24, 32, 48, 64, 128, 256}) {
        const auto path = outDir / ("icon_" + std::to_string(size) + ".png");
        const QPixmap canvas = app::drawAppIcon(size);
        if (!canvas.save(QString::fromStdWString(path.wstring()))) {
            std::printf("FAILED: %ls\n", path.wstring().c_str());
            return 1;
        }
        std::printf("wrote %ls (%dx%d)\n", path.wstring().c_str(), canvas.width(), canvas.height());
    }
    return 0;
}
