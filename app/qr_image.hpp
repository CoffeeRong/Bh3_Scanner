#pragma once
#include <QPixmap>
#include <QString>

#include <string>

namespace app {
// Renders a login URL as a QR code using OpenCV's encoder (no extra dependency).
// Returns a null pixmap and sets `error` when encoding fails.
QPixmap renderQrPixmap(const std::string& text, int pixels, QString& error);
} // namespace app
