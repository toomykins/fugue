// Compact skin icons, drawn rather than typed: the menu bars and the triangles are glyphs (U+2630, U+25B4 ...) that a phone's
// default font may not have (the menu one rendered as a missing-glyph box on Android), so the buttons carry a drawn icon.
#pragma once

#include <QColor>
#include <QIcon>
#include <QPainter>
#include <QPixmap>
#include <QPolygonF>

namespace fugue::shell::compactIcon {

enum class Glyph { Bars, Up, Down, Right, Left };

inline QIcon make(Glyph g, int px, const QColor& color, qreal dpr = 2.0) {
    if (px < 8) px = 8;
    QPixmap pm(int(px * dpr), int(px * dpr));
    pm.setDevicePixelRatio(dpr);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(Qt::NoPen);
    p.setBrush(color);
    const qreal s = px;
    auto poly = [&](std::initializer_list<QPointF> pts) {
        QPolygonF f;
        for (const QPointF& pt : pts) f << QPointF(pt.x() * s, pt.y() * s);
        p.drawPolygon(f);
    };
    switch (g) {
        case Glyph::Bars:
            for (int i = 0; i < 3; ++i) p.drawRoundedRect(QRectF(s * 0.12, s * (0.20 + i * 0.25), s * 0.76, s * 0.13), s * 0.05, s * 0.05);
            break;
        case Glyph::Down: poly({{0.20, 0.34}, {0.80, 0.34}, {0.50, 0.72}}); break;
        case Glyph::Up: poly({{0.20, 0.68}, {0.80, 0.68}, {0.50, 0.30}}); break;
        case Glyph::Right: poly({{0.34, 0.20}, {0.34, 0.80}, {0.72, 0.50}}); break;
        case Glyph::Left: poly({{0.66, 0.20}, {0.66, 0.80}, {0.28, 0.50}}); break;
    }
    p.end();
    return QIcon(pm);
}

}  // namespace fugue::shell::compactIcon