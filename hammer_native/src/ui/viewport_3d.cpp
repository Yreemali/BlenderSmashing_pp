#include "ui/viewport_3d.hpp"

#include <QCursor>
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
  double yr = yaw_deg_ * kDegToRad;
  double pr = pitch_deg_ * kDegToRad;
  fwd = {std::cos(pr) * std::cos(yr), std::cos(pr) * std::sin(yr), std::sin(pr)};
  fwd = fwd.normalized();
  right = fwd.cross({0, 0, 1}).normalized();
  up = right.cross(fwd).normalized();
}

void Viewport3D::build_mvp(float out_mvp[16]) const {
  Vec3 fwd, right, up;
  compute_camera_vectors(fwd, right, up);
  float aspect = static_cast<float>(std::max(1, width())) / static_cast<float>(std::max(1, height()));
  float f = 1.0f / std::tan(static_cast<float>(fov_deg_ * kDegToRad * 0.5));
  float zn = 4.0f, zf = 65536.0f;

  float proj[16] = {};
  proj[0] = f / aspect;
  proj[5] = f;
  proj[10] = (zf + zn) / (zn - zf);
  proj[11] = -1.0f;
  proj[14] = (2.0f * zf * zn) / (zn - zf);

  // OpenGL view matrix (camera looks along -Z in view space)
  Vec3 s = right, u = up, b = fwd * -1.0;
  float view[16] = {
      static_cast<float>(s.x), static_cast<float>(u.x), static_cast<float>(b.x), 0,
      static_cast<float>(s.y), static_cast<float>(u.y), static_cast<float>(b.y), 0,
      static_cast<float>(s.z), static_cast<float>(u.z), static_cast<float>(b.z), 0,
      static_cast<float>(-s.dot(cam_pos_)), static_cast<float>(-u.dot(cam_pos_)),
      static_cast<float>(-b.dot(cam_pos_)), 1,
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
  out_orig = cam_pos_;
  out_dir = (fwd + right * (nx * aspect * tan_half) + up * (ny * tan_half)).normalized();
}

void Viewport3D::focus_on(const Vec3 &target) {
  Vec3 fwd, right, up;
  compute_camera_vectors(fwd, right, up);
  cam_pos_ = target - fwd * 360.0;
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
    float cpos[3] = {static_cast<float>(cam_pos_.x), static_cast<float>(cam_pos_.y),
                     static_cast<float>(cam_pos_.z)};
    renderer_.render(mvp, cpos, mode_, show_grid_, doc_->grid_size, show_io_links_);
  }

  // Crisp 2D HUD overlay (camera info, crosshair in mouselook, selected WxDxH)
  QPainter p(this);
  p.setRenderHint(QPainter::Antialiasing, true);

  const char *mode_name = "3D Textured Shaded";
  if (mode_ == RenderMode3D::TexturedLit) mode_name = "3D Textured + Lights";
  else if (mode_ == RenderMode3D::Flat) mode_name = "3D Flat";
  else if (mode_ == RenderMode3D::Wireframe) mode_name = "3D Wireframe";

  QString hud = QString("%1  |  %2 FPS  |  (%3, %4, %5)")
                    .arg(mode_name)
                    .arg(static_cast<int>(std::round(fps_)))
                    .arg(static_cast<int>(cam_pos_.x))
                    .arg(static_cast<int>(cam_pos_.y))
                    .arg(static_cast<int>(cam_pos_.z));
  p.fillRect(QRect(4, 4, 340, 22), QColor(14, 16, 20, 185));
  p.setPen(QColor(225, 230, 240));
  p.drawText(QRect(10, 5, 330, 20), Qt::AlignLeft | Qt::AlignVCenter, hud);

  if (doc_ && doc_->has_selection()) {
    BBox sb = doc_->selection_bounds();
    if (sb.valid()) {
      Vec3 sz = sb.size();
      QString dim = QString("Selected: %1  |  Size: %2 x %3 x %4 HU")
                        .arg(doc_->selected_count())
                        .arg(std::round(sz.x))
                        .arg(std::round(sz.y))
                        .arg(std::round(sz.z));
      p.fillRect(QRect(4, height() - 26, 300, 22), QColor(14, 16, 20, 195));
      p.setPen(QColor(255, 235, 115));
      p.drawText(QRect(10, height() - 25, 290, 20), Qt::AlignLeft | Qt::AlignVCenter, dim);
    }
  }

  // Center crosshair when holding MMB or in Z-mouselook (authentic Hammer++ feel!)
  if (mmb_look_ || z_toggle_look_) {
    QPoint c = rect().center();
    p.setPen(QPen(QColor(255, 255, 255, 210), 1.5));
    p.drawLine(c.x() - 7, c.y(), c.x() + 7, c.y());
    p.drawLine(c.x(), c.y() - 7, c.x(), c.y() + 7);
  }
}

void Viewport3D::set_mouselook(bool active) {
  if (active) {
    saved_cursor_global_ = QCursor::pos();
    setCursor(Qt::BlankCursor);
    ignore_warp_ = true;
    QCursor::setPos(mapToGlobal(rect().center()));
  } else {
    unsetCursor();
    QCursor::setPos(saved_cursor_global_);
  }
  update();
}

void Viewport3D::tick_camera() {
  // Always read physical modifier/WASD keys independently of MMB state so releasing MMB NEVER stops WASD!
  if (held_keys_.isEmpty()) return;
  Vec3 fwd, right, up;
  compute_camera_vectors(fwd, right, up);
  double speed = 14.0;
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
    cam_pos_ += move.normalized() * speed;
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
  if (ev->button() == Qt::LeftButton && doc_ && !z_toggle_look_) {
    Vec3 ro, rd;
    screen_ray(ev->position(), ro, rd);
    PickHit hit = doc_->pick_ray(ro, rd);
    if (doc_->active_tool == ToolMode::TextureApply && hit.hit && hit.solid_index >= 0) {
      if (ev->modifiers() & Qt::AltModifier) {
        // Eyedropper
        doc_->current_material =
            doc_->solids[static_cast<size_t>(hit.solid_index)].brush.sides[static_cast<size_t>(hit.side_index)].material;
        emit statusMessage(QString("Picked material: %1").arg(QString::fromStdString(doc_->current_material)));
      } else {
        doc_->apply_material_to_face(hit.solid_index, hit.side_index, doc_->current_material);
        emit documentChanged();
      }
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
  if (!mmb_look_ && !z_toggle_look_) return;
  if (ignore_warp_) {
    ignore_warp_ = false;
    return;
  }
  QPoint center = rect().center();
  QPoint delta = ev->pos() - center;
  if (delta.x() == 0 && delta.y() == 0) return;

  // Classic Hammer / Source in-game mouselook around centered cursor!
  constexpr double kSens = 0.22;
  yaw_deg_ -= delta.x() * kSens;
  pitch_deg_ = std::clamp(pitch_deg_ - delta.y() * kSens, -89.0, 89.0);

  ignore_warp_ = true;
  QCursor::setPos(mapToGlobal(center));
  update();
}

void Viewport3D::mouseReleaseEvent(QMouseEvent *ev) {
  if (ev->button() == Qt::MiddleButton && mmb_look_) {
    mmb_look_ = false;
    if (!z_toggle_look_) set_mouselook(false);
    // Note: held_keys_ is intentionally NOT cleared so WASD + Shift/Ctrl continues uninterrupted!
  }
}

void Viewport3D::wheelEvent(QWheelEvent *ev) {
  Vec3 fwd, right, up;
  compute_camera_vectors(fwd, right, up);
  double step = (ev->angleDelta().y() > 0) ? 96.0 : -96.0;
  cam_pos_ += fwd * step;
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
  // Never intercept Ctrl+Z / Ctrl+S / Ctrl+C / Shift+B shortcuts as flight keys!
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
  if (mmb_look_ || z_toggle_look_) {
    mmb_look_ = false;
    z_toggle_look_ = false;
    unsetCursor();
  }
  QOpenGLWidget::focusOutEvent(ev);
}

}  // namespace hammer
