#pragma once

#include "map/map_document.hpp"

#include <QPoint>
#include <QWidget>

namespace hammer {

enum class OrthoViewType {
  TopXY = 0,    // u=X, v=Y (v flipped up)
  FrontXZ = 1,  // u=X, v=Z
  SideYZ = 2,   // u=Y, v=Z
};

// Clean-room mirror of Valve Hammer's CMapView2D (Top / Front / Side orthographic CAD view)
class Viewport2D : public QWidget {
  Q_OBJECT
 public:
  Viewport2D(MapDocument *doc, OrthoViewType type, QWidget *parent = nullptr);

  OrthoViewType view_type() const { return type_; }
  void center_on(const source_core::Vec3 &pt);
  void frame_bounds(const source_core::BBox &bb);

 signals:
  void documentChanged();
  void selectionChanged();
  void statusMessage(const QString &msg);

 protected:
  void paintEvent(QPaintEvent *ev) override;
  void mousePressEvent(QMouseEvent *ev) override;
  void mouseMoveEvent(QMouseEvent *ev) override;
  void mouseReleaseEvent(QMouseEvent *ev) override;
  void wheelEvent(QWheelEvent *ev) override;
  void keyPressEvent(QKeyEvent *ev) override;
  void keyReleaseEvent(QKeyEvent *ev) override;

 private:
  int axis_u() const;
  int axis_v() const;
  int axis_depth() const;
  QString view_title() const;

  QPointF world_to_screen(double u, double v) const;
  void screen_to_world(const QPointF &p, double &u, double &v) const;
  double get_comp(const source_core::Vec3 &p, int ax) const;
  void set_comp(source_core::Vec3 &p, int ax, double val) const;

  int hit_test_resize_handle(const QPointF &screen_pos, const source_core::BBox &sel_bb) const;

  MapDocument *doc_ = nullptr;
  OrthoViewType type_ = OrthoViewType::TopXY;
  double pan_u_ = 0.0;
  double pan_v_ = 0.0;
  double zoom_ = 0.25;  // pixels per Hammer Unit

  enum class DragAction {
    None,
    Pan,
    MoveSelection,
    ResizeSelection,
    CreateBlock,
    CreateClip,
  };
  DragAction drag_ = DragAction::None;
  bool space_held_ = false;
  QPoint last_mouse_{};
  double drag_start_u_ = 0.0, drag_start_v_ = 0.0;
  double last_snapped_u_ = 0.0, last_snapped_v_ = 0.0;
  int resize_handle_ = -1;  // 0..7 around selection bbox
  source_core::BBox resize_orig_box_;
};

}  // namespace hammer
