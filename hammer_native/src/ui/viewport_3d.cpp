#include "ui/viewport_3d.hpp"

#include <QCursor>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QWheelEvent>
#include <algorithm>
#include <cmath>

using namespace source_core;

namespace hammer {

namespace {
constexpr double kDegToRad = 3.14159265358979323846 / 180.0;

void mat4_mul(const float a[16], const float b[16], float out[16]) {
  for (int col = 0; col < 4; ++col) {
    for (int row = 0; row < 4; ++row) {
      float s = 0.0f;
      for (int k = 0; k < 4; ++k) s += a[k * 4 + row] * b[col * 4 + k];
      out[col * 4 + row] = s;
    }
  }
}

bool project_world_to_screen(const Vec3 &p, const float mvp[16], int w, int h, QPointF &out) {
  float x = static_cast<float>(p.x), y = static_cast<float>(p.y), z = static_cast<float>(p.z);
  float cx = mvp[0] * x + mvp[4] * y + mvp[8] * z + mvp[12];
  float cy = mvp[1] * x + mvp[5] * y + mvp[9] * z + mvp[13];
  float cw = mvp[3] * x + mvp[7] * y + mvp[11] * z + mvp[15];
  if (cw <= 0.1f) return false;
  out.setX((cx / cw * 0.5 + 0.5) * w);
  out.setY((0.5 - cy / cw * 0.5) * h);
  return true;
}

double dist_point_to_seg(const QPointF &p, const QPointF &a, const QPointF &b) {
  QPointF ab = b - a;
  double len2 = ab.x() * ab.x() + ab.y() * ab.y();
  if (len2 < 1e-4) return std::hypot(p.x() - a.x(), p.y() - a.y());
  double t = std::clamp(((p.x() - a.x()) * ab.x() + (p.y() - a.y()) * ab.y()) / len2, 0.0, 1.0);
  QPointF proj = a + ab * t;
  return std::hypot(p.x() - proj.x(), p.y() - proj.y());
}

}  // namespace

Viewport3D::Viewport3D(MapDocument *doc, QWidget *parent)
    : QOpenGLWidget(parent), doc_(doc) {
  setMouseTracking(true);
  setFocusPolicy(Qt::StrongFocus);
  fly_timer_ = new QTimer(this);
  fly_timer_->setInterval(16);
  connect(fly_timer_, &QTimer::timeout, this, &Viewport3D::tick_camera);
  fly_timer_->start();
  frame_timer_.start();
}

Viewport3D::~Viewport3D() {
  makeCurrent();
  renderer_.shutdown();
  doneCurrent();
}

void Viewport3D::initializeGL() {
  initializeOpenGLFunctions();
  renderer_.initialize(this);
  glClearColor(0.11f, 0.13f, 0.17f, 1.0f);
}

void Viewport3D::resizeGL(int w, int h) {
  glViewport(0, 0, std::max(1, w), std::max(1, h));
}

void Viewport3D::compute_camera_vectors(Vec3 &fwd, Vec3 &right, Vec3 &up) const {
  double yr = (doc_ ? doc_->cam_yaw_deg : 45.0) * kDegToRad;
  double pr = (doc_ ? doc_->cam_pitch_deg : -25.0) * kDegToRad;
  fwd = {std::cos(pr) * std::cos(yr), std::cos(pr) * std::sin(yr), std::sin(pr)};
  fwd = fwd.normalized();
  right = fwd.cross({0, 0, 1}).normalized();
  up = right.cross(fwd).normalized();
}

void Viewport3D::build_mvp(float out_mvp[16]) const {
  Vec3 fwd, right, up;
  compute_camera_vectors(fwd, right, up);
  Vec3 cpos = doc_ ? doc_->cam_pos : Vec3{-380, -380, 260};
  float aspect = static_cast<float>(std::max(1, width())) / static_cast<float>(std::max(1, height()));
  float f = 1.0f / std::tan(static_cast<float>(fov_deg_ * kDegToRad * 0.5));
  float zn = 4.0f, zf = 65536.0f;

  float proj[16] = {};
  proj[0] = f / aspect;
  proj[5] = f;
  proj[10] = (zf + zn) / (zn - zf);
  proj[11] = -1.0f;
  proj[14] = (2.0f * zf * zn) / (zn - zf);

  Vec3 s = right, u = up, b = fwd * -1.0;
  float view[16] = {
      static_cast<float>(s.x), static_cast<float>(u.x), static_cast<float>(b.x), 0,
      static_cast<float>(s.y), static_cast<float>(u.y), static_cast<float>(b.y), 0,
      static_cast<float>(s.z), static_cast<float>(u.z), static_cast<float>(b.z), 0,
      static_cast<float>(-s.dot(cpos)), static_cast<float>(-u.dot(cpos)),
      static_cast<float>(-b.dot(cpos)), 1,
  };
  mat4_mul(proj, view, out_mvp);
}

void Viewport3D::screen_ray(const QPointF &pos, Vec3 &out_orig, Vec3 &out_dir) const {
  Vec3 fwd, right, up;
  compute_camera_vectors(fwd, right, up);
  double aspect = static_cast<double>(std::max(1, width())) / static_cast<double>(std::max(1, height()));
  double tan_half = std::tan(fov_deg_ * kDegToRad * 0.5);
  double nx = (2.0 * pos.x() / std::max(1, width())) - 1.0;
  double ny = 1.0 - (2.0 * pos.y() / std::max(1, height()));
  out_orig = doc_ ? doc_->cam_pos : Vec3{};
  out_dir = (fwd + right * (nx * aspect * tan_half) + up * (ny * tan_half)).normalized();
}

int Viewport3D::hit_test_gizmo(const QPointF &sp) const {
  if (!doc_ || !doc_->has_selection() || doc_->active_tool != ToolMode::Select) return -1;
  BBox sb = doc_->selection_bounds();
  if (!sb.valid()) return -1;
  Vec3 cen = sb.center();
  double dist = (cen - doc_->cam_pos).length();
  double g_scale = std::clamp(dist * 0.16, 28.0, 240.0);
  float mvp[16];
  build_mvp(mvp);
  QPointF p0;
  if (!project_world_to_screen(cen, mvp, width(), height(), p0)) return -1;

  const Vec3 dirs[3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
  int best = -1;
  double best_d = 12.0;
  for (int a = 0; a < 3; ++a) {
    QPointF p1;
    if (project_world_to_screen(cen + dirs[a] * g_scale, mvp, width(), height(), p1)) {
      double d = dist_point_to_seg(sp, p0, p1);
      if (d < best_d) { best_d = d; best = a; }
    }
  }
  return best;
}

double Viewport3D::project_ray_onto_axis(const QPointF &sp, const Vec3 &origin, int axis) const {
  Vec3 ro, rd;
  screen_ray(sp, ro, rd);
  const Vec3 ax = (axis == 0) ? Vec3{1, 0, 0} : (axis == 1 ? Vec3{0, 1, 0} : Vec3{0, 0, 1});
  Vec3 w0 = origin - ro;
  double b = ax.dot(rd);
  double d = ax.dot(w0);
  double e = rd.dot(w0);
  double denom = 1.0 - b * b;
  if (std::abs(denom) < 1e-5) return 0.0;
  return (b * e - d) / denom;
}

void Viewport3D::focus_on(const Vec3 &target) {
  if (!doc_) return;
  Vec3 fwd, right, up;
  compute_camera_vectors(fwd, right, up);
  doc_->cam_pos = target - fwd * 360.0;
  emit cameraMoved();
  update();
}

QImage Viewport3D::get_material_thumbnail(const std::string &material) {
  if (!doc_) return {};
  makeCurrent();
  QImage img = renderer_.get_material_thumbnail(*doc_, material);
  doneCurrent();
  return img;
}

void Viewport3D::paintGL() {
  qint64 dt_ns = frame_timer_.nsecsElapsed();
  frame_timer_.restart();
  if (dt_ns > 0) {
    float cur_fps = 1e9f / static_cast<float>(dt_ns);
    fps_ = fps_ * 0.85f + cur_fps * 0.15f;
  }

  glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
  if (doc_) {
    renderer_.sync_document(*doc_);
    float mvp[16];
    build_mvp(mvp);
    float cpos[3] = {static_cast<float>(doc_->cam_pos.x), static_cast<float>(doc_->cam_pos.y),
                     static_cast<float>(doc_->cam_pos.z)};
    int active_ax = (dragging_gizmo_axis_ >= 0) ? dragging_gizmo_axis_ : hovered_gizmo_axis_;
    renderer_.render(*doc_, mvp, cpos, mode_, active_ax);
  }

  QPainter p(this);
  p.setRenderHint(QPainter::Antialiasing, true);

  const char *mode_name = "3D Shaded Textured";
  if (mode_ == RenderMode3D::TexturedLit) mode_name = "3D Lighting Preview";
  else if (mode_ == RenderMode3D::Flat) mode_name = "3D Flat";
  else if (mode_ == RenderMode3D::Wireframe) mode_name = "3D Wireframe";
  else if (mode_ == RenderMode3D::LightmapGrid) mode_name = "3D Lightmap Grid";

  QString hud = QString("%1  |  %2 FPS").arg(mode_name).arg(static_cast<int>(std::round(fps_)));
  p.fillRect(QRect(4, 4, 225, 20), QColor(12, 14, 18, 185));
  p.setPen(QColor(225, 232, 242));
  p.drawText(QRect(8, 5, 218, 18), Qt::AlignLeft | Qt::AlignVCenter, hud);

  if (dragging_gizmo_axis_ >= 0) {
    static const char *kAx[3] = {"X", "Y", "Z"};
    QString msg = QString("Move %1: %2%3 HU")
                      .arg(kAx[dragging_gizmo_axis_])
                      .arg(gizmo_total_delta_ >= 0 ? "+" : "")
                      .arg(std::round(gizmo_total_delta_));
    p.fillRect(QRect(width() / 2 - 70, 8, 140, 22), QColor(20, 24, 30, 215));
    p.setPen(QColor(255, 235, 90));
    p.drawText(QRect(width() / 2 - 66, 9, 132, 20), Qt::AlignCenter, msg);
  }

  if (mmb_look_ || z_toggle_look_) {
    QPoint c = rect().center();
    p.setPen(QPen(QColor(255, 255, 255, 215), 1.5));
    p.drawLine(c.x() - 7, c.y(), c.x() + 7, c.y());
    p.drawLine(c.x(), c.y() - 7, c.x(), c.y() + 7);
  }
}

void Viewport3D::set_mouselook(bool active) {
  const bool is_wayland = QGuiApplication::platformName().contains("wayland", Qt::CaseInsensitive);
  if (active) {
    saved_cursor_global_ = QCursor::pos();
    setCursor(Qt::BlankCursor);
    has_last_look_ = false;
    pending_warp_ = false;
    if (!is_wayland) {
      QPoint center = rect().center();
      warp_target_global_ = center;
      last_look_pos_ = center;
      pending_warp_ = true;
      QCursor::setPos(mapToGlobal(center));
    }
  } else {
    has_last_look_ = false;
    pending_warp_ = false;
    unsetCursor();
    if (!is_wayland) {
      QCursor::setPos(saved_cursor_global_);
    }
  }
  update();
}

void Viewport3D::tick_camera() {
  if (!doc_ || held_keys_.isEmpty()) return;
  Vec3 fwd, right, up;
  compute_camera_vectors(fwd, right, up);
  double speed = 15.0;
  if (held_keys_.contains(Qt::Key_Shift)) speed *= 2.6;
  if (held_keys_.contains(Qt::Key_Control)) speed *= 0.30;

  Vec3 move{0, 0, 0};
  if (held_keys_.contains(Qt::Key_W)) move += fwd;
  if (held_keys_.contains(Qt::Key_S)) move -= fwd;
  if (held_keys_.contains(Qt::Key_D)) move += right;
  if (held_keys_.contains(Qt::Key_A)) move -= right;
  if (held_keys_.contains(Qt::Key_E) || held_keys_.contains(Qt::Key_Space)) move += Vec3{0, 0, 1};
  if (held_keys_.contains(Qt::Key_Q)) move -= Vec3{0, 0, 1};

  if (move.length_sq() > 1e-6) {
    doc_->cam_pos += move.normalized() * speed;
    emit cameraMoved();
    update();
  }
}

void Viewport3D::mousePressEvent(QMouseEvent *ev) {
  setFocus();
  if (ev->button() == Qt::MiddleButton) {
    mmb_look_ = true;
    set_mouselook(true);
    return;
  }
  if (ev->button() == Qt::RightButton && !mmb_look_ && !z_toggle_look_) {
    if (doc_ && doc_->active_tool == ToolMode::TextureApply) {
      Vec3 ro, rd;
      screen_ray(ev->position(), ro, rd);
      PickHit hit = doc_->pick_ray(ro, rd);
      if (doc_->disp_brush_mode != DispBrushMode::None && hit.hit) {
        doc_->push_undo("Sculpt Displacement");
        sculpting_rmb_ = true;
        doc_->has_disp_cursor = true;
        doc_->disp_cursor_pos = hit.hit_point;
        doc_->disp_cursor_normal = hit.hit_normal;
        doc_->sculpt_displacement_at(hit.hit_point, doc_->disp_brush_radius,
                                     doc_->disp_brush_strength * 0.4, false, false,
                                     doc_->disp_brush_mode == DispBrushMode::PaintAlpha);
        emit documentChanged();
        return;
      }
      if (hit.hit && hit.solid_index >= 0) {
        // Classic Hammer++ Shift+A muscle memory: RMB instantly paints texture on clicked face!
        doc_->apply_material_to_face(hit.solid_index, hit.side_index, doc_->current_material);
        emit documentChanged();
        emit statusMessage(QString("Applied %1").arg(QString::fromStdString(doc_->current_material)));
        return;
      }
    }
    emit contextMenuRequested(ev->globalPosition().toPoint());
    return;
  }
  if (ev->button() == Qt::LeftButton && doc_ && !z_toggle_look_) {
    // 1. Check 3D Gizmo axis hit first!
    int g_ax = hit_test_gizmo(ev->position());
    if (g_ax >= 0) {
      if (ev->modifiers() & Qt::ShiftModifier) {
        doc_->duplicate_selection({0, 0, 0});
      } else {
        doc_->push_undo("3D Gizmo Move");
      }
      dragging_gizmo_axis_ = g_ax;
      gizmo_origin_ = doc_->selection_bounds().center();
      gizmo_last_snapped_ = doc_->snap(project_ray_onto_axis(ev->position(), gizmo_origin_, g_ax));
      gizmo_total_delta_ = 0.0;
      update();
      return;
    }

    // 2. Normal 3D ray picking
    Vec3 ro, rd;
    screen_ray(ev->position(), ro, rd);
    PickHit hit = doc_->pick_ray(ro, rd);
    if (doc_->active_tool == ToolMode::TextureApply) {
      if (doc_->disp_brush_mode != DispBrushMode::None && hit.hit) {
        doc_->push_undo("Sculpt Displacement");
        sculpting_lmb_ = true;
        doc_->has_disp_cursor = true;
        doc_->disp_cursor_pos = hit.hit_point;
        doc_->disp_cursor_normal = hit.hit_normal;
        bool smooth = (ev->modifiers() & Qt::ShiftModifier) != 0;
        doc_->sculpt_displacement_at(hit.hit_point, doc_->disp_brush_radius,
                                     doc_->disp_brush_strength * 0.4, true, smooth,
                                     doc_->disp_brush_mode == DispBrushMode::PaintAlpha);
        emit documentChanged();
        return;
      }
      if (hit.hit && hit.solid_index >= 0) {
        bool add = (ev->modifiers() & Qt::ControlModifier) != 0;
        doc_->select_face(hit.solid_index, hit.side_index, add);
        emit faceSelectionChanged();
        update();
      }
      return;
    }
    if (doc_->active_tool == ToolMode::Decal && hit.hit && hit.solid_index >= 0) {
      doc_->create_decal_at(hit.hit_point + hit.hit_normal * 0.5, doc_->current_material);
      emit documentChanged();
      emit statusMessage("Placed infodecal");
      return;
    }
    if (doc_->active_tool == ToolMode::Overlay && hit.hit && hit.solid_index >= 0) {
      doc_->create_overlay_at(hit.hit_point + hit.hit_normal * 0.5, hit.hit_normal, doc_->current_material);
      emit documentChanged();
      emit statusMessage("Placed info_overlay");
      return;
    }
    if (doc_->active_tool == ToolMode::Entity && hit.hit) {
      doc_->push_undo("Place Entity 3D");
      Vec3 pt = doc_->snap_vec(hit.hit_point + hit.hit_normal * 16.0);
      doc_->clear_selection();
      int ei = doc_->create_point_entity(doc_->current_entity_class, pt);
      if (ei >= 0) doc_->entities[static_cast<size_t>(ei)].selected = true;
      emit documentChanged();
      emit selectionChanged();
      return;
    }

    bool add = (ev->modifiers() & Qt::ControlModifier) != 0;
    if (!add) doc_->clear_selection();
    if (hit.hit) {
      if (hit.solid_index >= 0) {
        auto &s = doc_->solids[static_cast<size_t>(hit.solid_index)];
        s.selected = add ? !s.selected : true;
      } else if (hit.entity_index >= 0) {
        auto &e = doc_->entities[static_cast<size_t>(hit.entity_index)];
        e.selected = add ? !e.selected : true;
      }
    }
    doc_->mark_selection_dirty();
    emit selectionChanged();
    update();
  }
}

void Viewport3D::mouseMoveEvent(QMouseEvent *ev) {
  if (dragging_gizmo_axis_ >= 0 && doc_) {
    double cur = doc_->snap(project_ray_onto_axis(ev->position(), gizmo_origin_, dragging_gizmo_axis_));
    double delta = cur - gizmo_last_snapped_;
    if (std::abs(delta) > 1e-5) {
      Vec3 mv{0, 0, 0};
      if (dragging_gizmo_axis_ == 0) mv.x = delta;
      else if (dragging_gizmo_axis_ == 1) mv.y = delta;
      else mv.z = delta;
      doc_->translate_selection(mv, doc_->texture_lock);
      gizmo_last_snapped_ = cur;
      gizmo_total_delta_ += delta;
      emit documentChanged();
    }
    return;
  }

  if (!mmb_look_ && !z_toggle_look_) {
    // Live 3D Displacement Sculpt Brush hover & drag!
    if (doc_ && doc_->active_tool == ToolMode::TextureApply &&
        doc_->disp_brush_mode != DispBrushMode::None) {
      Vec3 ro, rd;
      screen_ray(ev->position(), ro, rd);
      PickHit hit = doc_->pick_ray(ro, rd);
      doc_->has_disp_cursor = hit.hit;
      if (hit.hit) {
        doc_->disp_cursor_pos = hit.hit_point;
        doc_->disp_cursor_normal = hit.hit_normal;
        if (sculpting_lmb_ || sculpting_rmb_) {
          bool smooth = (ev->modifiers() & Qt::ShiftModifier) != 0;
          doc_->sculpt_displacement_at(hit.hit_point, doc_->disp_brush_radius,
                                       doc_->disp_brush_strength * 0.25, sculpting_lmb_, smooth,
                                       doc_->disp_brush_mode == DispBrushMode::PaintAlpha);
          emit documentChanged();
        }
      }
      update();
      return;
    }

    int h = hit_test_gizmo(ev->position());
    if (h != hovered_gizmo_axis_) {
      hovered_gizmo_axis_ = h;
      setCursor(h >= 0 ? Qt::OpenHandCursor : Qt::ArrowCursor);
      update();
    }
    return;
  }

  // Bulletproof widget-local relative-delta mouselook (works identically on Wayland, XWayland, X11 & Windows!)
  QPoint cur = ev->position().toPoint();
  if (pending_warp_) {
    pending_warp_ = false;
    last_look_pos_ = cur;
    has_last_look_ = true;
    return;
  }
  if (!has_last_look_) {
    last_look_pos_ = cur;
    has_last_look_ = true;
    return;
  }

  QPoint delta = cur - last_look_pos_;
  last_look_pos_ = cur;
  if (delta.x() == 0 && delta.y() == 0) return;
  if (std::abs(delta.x()) > 160 || std::abs(delta.y()) > 160) return;

  if (doc_) {
    constexpr double kSens = 0.18;
    doc_->cam_yaw_deg -= delta.x() * kSens;
    doc_->cam_pitch_deg = std::clamp(doc_->cam_pitch_deg - delta.y() * kSens, -89.0, 89.0);
    emit cameraMoved();
  }

  const bool is_wayland = QGuiApplication::platformName().contains("wayland", Qt::CaseInsensitive);
  if (!is_wayland) {
    QPoint center = rect().center();
    if (std::abs(cur.x() - center.x()) > 120 || std::abs(cur.y() - center.y()) > 120) {
      warp_target_global_ = center;
      last_look_pos_ = center;
      pending_warp_ = true;
      QCursor::setPos(mapToGlobal(center));
    }
  }
  update();
}

void Viewport3D::mouseReleaseEvent(QMouseEvent *ev) {
  if (ev->button() == Qt::LeftButton) {
    sculpting_lmb_ = false;
    if (dragging_gizmo_axis_ >= 0) {
      dragging_gizmo_axis_ = -1;
      update();
      return;
    }
  }
  if (ev->button() == Qt::RightButton) {
    sculpting_rmb_ = false;
  }
  if (ev->button() == Qt::MiddleButton && mmb_look_) {
    mmb_look_ = false;
    if (!z_toggle_look_) set_mouselook(false);
  }
}

void Viewport3D::wheelEvent(QWheelEvent *ev) {
  if (!doc_) return;
  Vec3 fwd, right, up;
  compute_camera_vectors(fwd, right, up);
  double step = (ev->angleDelta().y() > 0) ? 96.0 : -96.0;
  doc_->cam_pos += fwd * step;
  emit cameraMoved();
  update();
}

void Viewport3D::keyPressEvent(QKeyEvent *ev) {
  if (ev->key() == Qt::Key_Z && ev->modifiers() == Qt::NoModifier) {
    z_toggle_look_ = !z_toggle_look_;
    set_mouselook(z_toggle_look_);
    return;
  }
  if (ev->key() == Qt::Key_Escape && z_toggle_look_) {
    z_toggle_look_ = false;
    set_mouselook(false);
    return;
  }
  bool has_ctrl_shortcut = (ev->modifiers() & Qt::ControlModifier) &&
                           ev->key() != Qt::Key_Control &&
                           ev->key() != Qt::Key_W && ev->key() != Qt::Key_A &&
                           ev->key() != Qt::Key_S && ev->key() != Qt::Key_D &&
                           ev->key() != Qt::Key_E && ev->key() != Qt::Key_Q;
  if (has_ctrl_shortcut) {
    QOpenGLWidget::keyPressEvent(ev);
    return;
  }
  if (ev->key() == Qt::Key_W || ev->key() == Qt::Key_A || ev->key() == Qt::Key_S ||
      ev->key() == Qt::Key_D || ev->key() == Qt::Key_E || ev->key() == Qt::Key_Q ||
      ev->key() == Qt::Key_Space || ev->key() == Qt::Key_Shift || ev->key() == Qt::Key_Control) {
    held_keys_.insert(ev->key());
    return;
  }
  QOpenGLWidget::keyPressEvent(ev);
}

void Viewport3D::keyReleaseEvent(QKeyEvent *ev) {
  held_keys_.remove(ev->key());
  QOpenGLWidget::keyReleaseEvent(ev);
}

void Viewport3D::focusOutEvent(QFocusEvent *ev) {
  held_keys_.clear();
  dragging_gizmo_axis_ = -1;
  if (mmb_look_ || z_toggle_look_) {
    mmb_look_ = false;
    z_toggle_look_ = false;
    unsetCursor();
  }
  QOpenGLWidget::focusOutEvent(ev);
}

}  // namespace hammer
