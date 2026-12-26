#pragma once

#include "map/map_document.hpp"

#include <QOpenGLFunctions_3_3_Core>
#include <QOpenGLWidget>
#include <QPoint>

namespace hammer {

enum class OrthoViewType {
  TopXY = 0,    // u=X, v=Y
  FrontXZ = 1,  // u=X, v=Z
  SideYZ = 2,   // u=Y, v=Z
};

enum class HandleMode2D {
  Resize = 0,
  Rotate = 1,
  Skew = 2,
};

// GPU-accelerated OpenGL 3.3 Core mirror of Valve Hammer's CMapView2D
class Viewport2D : public QOpenGLWidget, protected QOpenGLFunctions_3_3_Core {
  Q_OBJECT
 public:
  Viewport2D(MapDocument *doc, OrthoViewType type, QWidget *parent = nullptr);
  ~Viewport2D() override;

  OrthoViewType view_type() const { return type_; }
  void center_on(const source_core::Vec3 &pt);
  void frame_bounds(const source_core::BBox &bb);

 signals:
  void documentChanged();
  void selectionChanged();
  void cameraMoved();
  void cursorWorldMoved(double u, double v);
  void statusMessage(const QString &msg);
  void contextMenuRequested(const QPoint &global_pos);

 protected:
  void initializeGL() override;
  void resizeGL(int w, int h) override;
  void paintGL() override;

  void mousePressEvent(QMouseEvent *ev) override;
  void mouseMoveEvent(QMouseEvent *ev) override;
  void mouseReleaseEvent(QMouseEvent *ev) override;
  void wheelEvent(QWheelEvent *ev) override;
  void keyPressEvent(QKeyEvent *ev) override;
  void keyReleaseEvent(QKeyEvent *ev) override;

 private:
  struct LineVert2D {
    float x, y;
    float r, g, b, a;
  };

  int axis_u() const;
  int axis_v() const;
  int axis_depth() const;
  QString view_title() const;

  QPointF world_to_screen(double u, double v) const;
  void screen_to_world(const QPointF &p, double &u, double &v) const;
  double get_comp(const source_core::Vec3 &p, int ax) const;
  void set_comp(source_core::Vec3 &p, int ax, double val) const;

  int hit_test_handle(const QPointF &screen_pos, const source_core::BBox &sel_bb) const;
  void sync_gpu_buffers();

  MapDocument *doc_ = nullptr;
  OrthoViewType type_ = OrthoViewType::TopXY;
  double pan_u_ = 0.0;
  double pan_v_ = 0.0;
  double zoom_ = 0.25;

  // OpenGL 3.3 VBOs (zero CPU lag on huge maps!)
  GLuint prog_ = 0;
  GLuint vao_unsel_ = 0, vbo_unsel_ = 0;
  uint32_t cnt_unsel_ = 0;
  GLuint vao_sel_ = 0, vbo_sel_ = 0;
  uint32_t cnt_sel_ = 0;
  GLuint vao_grid_ = 0, vbo_grid_ = 0;
  uint64_t synced_geom_rev_ = 0;
  uint64_t synced_sel_rev_ = 0;

  enum class DragAction {
    None,
    Pan,
    MoveSelection,
    ResizeSelection,
    RotateSelection,
    SkewSelection,
    BoxSelect,
    CreateBlock,
    CreateClip,
    DragClipHandle0,
    DragClipHandle1,
    DragVertex,
    MoveCamera,
  };
  DragAction drag_ = DragAction::None;
  HandleMode2D handle_mode_ = HandleMode2D::Resize;
  bool space_held_ = false;
  bool moved_during_drag_ = false;
  QPoint last_mouse_{};
  double drag_start_u_ = 0.0, drag_start_v_ = 0.0;
  double cur_world_u_ = 0.0, cur_world_v_ = 0.0;
  double last_snapped_u_ = 0.0, last_snapped_v_ = 0.0;
  double last_rot_deg_ = 0.0;
  double last_skew_val_ = 0.0;
  int active_handle_ = -1;
  source_core::BBox orig_box_;
  source_core::Vec3 rot_pivot_{};
};

}  // namespace hammer
