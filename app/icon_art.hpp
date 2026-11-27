#pragma once
#include <QLinearGradient>
#include <QPainter>
#include <QPixmap>
#include <QPointF>
#include <QRectF>

// The application's drawn icon: a blue rounded tile with the three QR finder
// squares and the reader's lens dot. Drawn in code so the build needs no binary
// image asset; icon_export renders it to PNG files for the .ico resource.
namespace app {

inline QPixmap drawAppIcon(int size) {
    QPixmap canvas(size, size);
    canvas.fill(Qt::transparent);
    QPainter painter(&canvas);
    painter.setRenderHint(QPainter::Antialiasing);
    const qreal s = size / 64.0;

    QLinearGradient background(QPointF(0, 0), QPointF(0, size));
    background.setColorAt(0.0, QColor(0x3b, 0x76, 0xff));
    background.setColorAt(1.0, QColor(0x1d, 0x4e, 0xd8));
    painter.setPen(Qt::NoPen);
    painter.setBrush(background);
    painter.drawRoundedRect(QRectF(2 * s, 2 * s, 60 * s, 60 * s), 14 * s, 14 * s);

    painter.setBrush(Qt::white);
    const QRectF corners[] = {
        QRectF(15 * s, 15 * s, 13 * s, 13 * s),
        QRectF(36 * s, 15 * s, 13 * s, 13 * s),
        QRectF(15 * s, 36 * s, 13 * s, 13 * s),
    };
    for (const QRectF& corner : corners) {
        painter.drawRoundedRect(corner, 3 * s, 3 * s);
    }
    painter.drawEllipse(QRectF(36 * s, 36 * s, 13 * s, 13 * s));
    painter.end();
    return canvas;
}

} // namespace app
