#pragma once

#include <QColor>
#include <QIcon>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QPolygonF>
#include <string>

namespace hammer {

// Crisp programmatic 24x24 Hammer++ vector icons (high-DPI clean, zero external PNG dependencies)
inline QIcon make_hammer_icon(const std::string &id) {
  QPixmap pm(24, 24);
  pm.fill(Qt::transparent);
  QPainter p(&pm);
  p.setRenderHint(QPainter::Antialiasing, true);

  if (id == "select") {
    QPolygonF poly({{5, 3}, {5, 19}, {9.5, 15}, {13, 21}, {15.5, 19.8}, {12, 14}, {18, 14}});
    p.setPen(QPen(Qt::black, 1.3));
    p.setBrush(QColor(240, 244, 250));
    p.drawPolygon(poly);
  } else if (id == "magnify") {
    p.setPen(QPen(QColor(150, 210, 255), 2.2));
    p.drawEllipse(QRectF(4, 4, 11, 11));
    p.drawLine(QPointF(13.5, 13.5), QPointF(20, 20));
  } else if (id == "camera") {
    p.setPen(QPen(QColor(40, 45, 55), 1.2));
    p.setBrush(QColor(95, 185, 250));
    p.drawRoundedRect(QRectF(3, 7, 12, 10), 2, 2);
    QPolygonF lens({{15, 10}, {21, 7}, {21, 17}, {15, 14}});
    p.drawPolygon(lens);
  } else if (id == "entity") {
    p.setPen(QPen(QColor(255, 225, 80), 1.8));
    p.setBrush(QColor(255, 210, 60));
    p.drawEllipse(QRectF(7, 3, 10, 10));
    p.setBrush(QColor(170, 178, 190));
    p.setPen(QPen(Qt::black, 1));
    p.drawRect(QRectF(9, 13, 6, 4));
    p.drawRect(QRectF(10, 17, 4, 3));
  } else if (id == "block") {
    // Classic Hammer wireframe-shaded cube
    p.setPen(QPen(QColor(120, 235, 245), 1.5));
    p.setBrush(QColor(45, 130, 155, 150));
    QPolygonF top({{12, 3}, {20, 7}, {12, 11}, {4, 7}});
    QPolygonF left({{4, 7}, {12, 11}, {12, 20}, {4, 16}});
    QPolygonF right({{20, 7}, {12, 11}, {12, 20}, {20, 16}});
    p.drawPolygon(top);
    p.setBrush(QColor(35, 95, 120, 170));
    p.drawPolygon(left);
    p.setBrush(QColor(60, 155, 180, 170));
    p.drawPolygon(right);
  } else if (id == "texture") {
    // Classic Hammer multi-color Face Edit Sheet cube
    QColor cols[4] = {{230, 85, 75}, {80, 195, 110}, {80, 155, 240}, {240, 205, 75}};
    for (int r = 0; r < 2; ++r)
      for (int c = 0; c < 2; ++c) {
        p.fillRect(QRect(4 + c * 8, 4 + r * 8, 8, 8), cols[r * 2 + c]);
      }
    p.setPen(QPen(Qt::white, 1.2));
    p.drawRect(4, 4, 16, 16);
  } else if (id == "decal") {
    p.setPen(QPen(QColor(80, 235, 120), 1.6));
    p.setBrush(QColor(50, 175, 85, 140));
    p.drawRoundedRect(QRectF(4, 4, 16, 16), 3, 3);
    p.drawText(QRect(4, 4, 16, 16), Qt::AlignCenter, "D");
  } else if (id == "overlay") {
    p.setPen(QPen(QColor(235, 115, 245), 1.6));
    p.setBrush(QColor(165, 65, 195, 140));
    p.drawRect(QRectF(4, 6, 16, 12));
    p.drawLine(4, 6, 20, 18);
    p.drawLine(20, 6, 4, 18);
  } else if (id == "clip") {
    p.setPen(QPen(QColor(180, 195, 210), 1.4));
    p.setBrush(QColor(95, 115, 140, 140));
    p.drawRect(4, 5, 16, 14);
    p.setPen(QPen(QColor(255, 75, 65), 2.2));
    p.drawLine(3, 19, 21, 5);
    p.setBrush(Qt::white);
    p.setPen(Qt::black);
    p.drawEllipse(QPointF(5, 17.5), 2.5, 2.5);
    p.drawEllipse(QPointF(19, 6.5), 2.5, 2.5);
  } else if (id == "vertex") {
    p.setPen(QPen(QColor(140, 190, 225), 1.5));
    p.drawRect(5, 5, 14, 14);
    p.setPen(Qt::black);
    p.setBrush(QColor(255, 240, 90));
    p.drawRect(3, 3, 5, 5); p.drawRect(16, 3, 5, 5);
    p.drawRect(3, 16, 5, 5); p.drawRect(16, 16, 5, 5);
  } else if (id == "grid") {
    p.setPen(QPen(QColor(160, 185, 210), 1.2));
    for (int i = 4; i <= 20; i += 4) {
      p.drawLine(i, 4, i, 20);
      p.drawLine(4, i, 20, i);
    }
  } else if (id == "grid_down") {
    p.setPen(QPen(QColor(160, 195, 230), 1.4));
    p.drawRect(4, 4, 16, 16);
    p.drawLine(8, 12, 16, 12);
  } else if (id == "grid_up") {
    p.setPen(QPen(QColor(160, 195, 230), 1.4));
    p.drawRect(4, 4, 16, 16);
    p.drawLine(8, 12, 16, 12);
    p.drawLine(12, 8, 12, 16);
  } else if (id == "texlock") {
    p.setPen(QPen(QColor(245, 210, 90), 1.8));
    p.drawArc(QRectF(7, 3, 10, 10), 0, 180 * 16);
    p.setBrush(QColor(235, 185, 65));
    p.drawRoundedRect(QRectF(5, 10, 14, 10), 2, 2);
  } else if (id == "carve") {
    p.setPen(QPen(QColor(120, 205, 245), 1.5));
    p.drawRect(3, 5, 12, 14);
    p.setPen(QPen(QColor(255, 95, 85), 1.6, Qt::DashLine));
    p.drawRect(9, 8, 12, 11);
  } else if (id == "hollow") {
    p.setPen(QPen(QColor(115, 225, 165), 2.0));
    p.drawRect(4, 4, 16, 16);
    p.drawRect(8, 8, 8, 8);
  } else if (id == "hide") {
    p.setPen(QPen(QColor(235, 130, 110), 1.8));
    p.drawEllipse(QRectF(3, 7, 18, 10));
    p.drawLine(5, 19, 19, 5);
  } else if (id == "unhide") {
    p.setPen(QPen(QColor(115, 225, 145), 1.8));
    p.drawEllipse(QRectF(3, 7, 18, 10));
    p.setBrush(QColor(115, 225, 145));
    p.drawEllipse(QPointF(12, 12), 3, 3);
  } else if (id == "models") {
    p.setPen(QPen(QColor(245, 175, 75), 1.6));
    p.setBrush(QColor(225, 145, 45, 150));
    QPolygonF tri({{12, 3}, {20, 19}, {4, 19}});
    p.drawPolygon(tri);
  } else if (id == "helpers") {
    p.setPen(QPen(QColor(95, 225, 245), 1.8));
    p.drawLine(12, 3, 12, 21);
    p.drawLine(3, 12, 21, 12);
    p.drawEllipse(QPointF(12, 12), 5, 5);
  } else if (id == "run") {
    p.setPen(QPen(QColor(60, 235, 110), 1.5));
    p.setBrush(QColor(55, 210, 95));
    QPolygonF play({{6, 4}, {20, 12}, {6, 20}});
    p.drawPolygon(play);
  } else if (id == "check") {
    p.setPen(QPen(QColor(255, 210, 75), 2.0));
    p.drawEllipse(QRectF(4, 4, 16, 16));
    p.drawLine(8, 12, 11, 15);
    p.drawLine(11, 15, 17, 9);
  } else if (id == "undo") {
    p.setPen(QPen(QColor(190, 210, 235), 2.0));
    p.drawArc(QRectF(6, 7, 13, 12), 0, 160 * 16);
    p.drawLine(6, 11, 10, 7);
    p.drawLine(6, 11, 11, 13);
  } else if (id == "redo") {
    p.setPen(QPen(QColor(190, 210, 235), 2.0));
    p.drawArc(QRectF(5, 7, 13, 12), 20 * 16, 160 * 16);
    p.drawLine(18, 11, 14, 7);
    p.drawLine(18, 11, 13, 13);
  } else if (id == "open") {
    p.setPen(QPen(QColor(240, 200, 95), 1.5));
    p.setBrush(QColor(215, 170, 65, 170));
    QPolygonF f({{3, 6}, {9, 6}, {11, 9}, {21, 9}, {19, 19}, {3, 19}});
    p.drawPolygon(f);
  } else if (id == "save") {
    p.setPen(QPen(QColor(115, 185, 245), 1.5));
    p.setBrush(QColor(65, 125, 195, 180));
    p.drawRect(4, 4, 16, 16);
    p.fillRect(7, 4, 10, 6, QColor(230, 235, 245));
    p.fillRect(7, 13, 10, 7, QColor(210, 220, 235));
  } else if (id == "obj") {
    p.setPen(QPen(QColor(245, 165, 95), 1.5));
    p.drawPolygon(QPolygonF({{12, 3}, {20, 8}, {17, 19}, {7, 19}, {4, 8}}));
    p.drawLine(12, 3, 12, 19);
  }
  return QIcon(pm);
}

}  // namespace hammer
