#pragma once

#include "map/map_document.hpp"
#include "render/gl_scene.hpp"

#include <QElapsedTimer>
#include <QOpenGLFunctions_3_3_Core>
#include <QOpenGLWidget>
#include <QSet>
#include <QTimer>

namespace hammer {

// Clean-room mirror of Valve Hammer's CMapView3D (OpenGL 3.3 Core, MDL models, Skybox, 3D Gizmo!)
class Viewport3D : public QOpenGLWidget, protected QOpenGLFunctions_3_3_Core {
  Q_OBJECT
 public:
  explicit Viewport3D(MapDocument *doc, QWidget *parent = nullptr);
  ~Viewport3D() override;

  void set_render_mode(RenderMode3D m) { mode_ = m; update(); }
  RenderMode3D render_mode() const { return mode_; }
  void focus_on(const source_core::Vec3 &target);
  QImage get_material_thumbnail(const std::string &material);

 signals:
  void documentChanged();
  void selectionChanged();
  void faceSelectionChanged();
  void cameraMoved();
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
  void focusOutEvent(QFocusEvent *ev) override;

 private:
  void tick_camera();
  void compute_camera_vectors(source_core::Vec3 &fwd, source_core::Vec3 &right,
                              source_core::Vec3 &up) const;
  void build_mvp(float out_mvp[16]) const;
  void screen_ray(const QPointF &pos, source_core::Vec3 &out_orig, source_core::Vec3 &out_dir) const;
  int hit_test_gizmo(const QPointF &screen_pos) const;
  double project_ray_onto_axis(const QPointF &screen_pos, const source_core::Vec3 &origin, int axis) const;
  void set_mouselook(bool active);

  MapDocument *doc_ = nullptr;
  GlSceneRenderer renderer_;
  RenderMode3D mode_ = RenderMode3D::TexturedShaded;
  double fov_deg_ = 70.0;

  bool mmb_look_ = false;
  bool z_toggle_look_ = false;
  bool has_last_look_ = false;
  bool pending_warp_ = false;
  QPoint last_look_pos_{};
  QPoint warp_target_global_{};
  QPoint saved_cursor_global_{};
  QSet<int> held_keys_;
  QTimer *fly_timer_ = nullptr;
  QElapsedTimer frame_timer_;
  float fps_ = 60.0f;

  // Interactive 3D Gizmo & Displacement Sculpt drag state
  int hovered_gizmo_axis_ = -1;
  int dragging_gizmo_axis_ = -1;
  source_core::Vec3 gizmo_origin_{};
  double gizmo_last_snapped_ = 0.0;
  double gizmo_total_delta_ = 0.0;
  bool sculpting_lmb_ = false;
  bool sculpting_rmb_ = false;
};

}  // namespace hammer
