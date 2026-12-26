#include "ui/viewport_2d.hpp"

#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QWheelEvent>
#include <algorithm>
#include <cmath>
#include <vector>

using namespace source_core;

namespace hammer {

namespace {

constexpr double kDeg2Rad = 3.14159265358979323846 / 180.0;

const char *k2DVS = R"GLSL(
#version 330 core
layout(location = 0) in vec2 aPos;
layout(location = 1) in vec4 aCol;
uniform vec2 uPan;
uniform vec2 uScale; // (2*zoom/W, 2*zoom/H)
out vec4 vCol;
void main() {
  vCol = aCol;
  vec2 ndc = (aPos - uPan) * uScale;
  gl_Position = vec4(ndc, 0.0, 1.0);
}
)GLSL";

const char *k2DFS = R"GLSL(
#version 330 core
in vec4 vCol;
out vec4 FragColor;
void main() {
  FragColor = vCol;
}
)GLSL";

GLuint build_2d_program(QOpenGLFunctions_3_3_Core *gl) {
  auto comp = [&](GLenum t, const char *s) {
    GLuint sh = gl->glCreateShader(t);
    gl->glShaderSource(sh, 1, &s, nullptr);
    gl->glCompileShader(sh);
    return sh;
  };
  GLuint vs = comp(GL_VERTEX_SHADER, k2DVS);
  GLuint fs = comp(GL_FRAGMENT_SHADER, k2DFS);
  GLuint p = gl->glCreateProgram();
  gl->glAttachShader(p, vs);
  gl->glAttachShader(p, fs);
  gl->glLinkProgram(p);
  gl->glDeleteShader(vs);
  gl->glDeleteShader(fs);
  return p;
}

}  // namespace

Viewport2D::Viewport2D(MapDocument *doc, OrthoViewType type, QWidget *parent)
    : QOpenGLWidget(parent), doc_(doc), type_(type) {
  setMouseTracking(true);
  setFocusPolicy(Qt::StrongFocus);
}

Viewport2D::~Viewport2D() {
  makeCurrent();
  if (vbo_unsel_) glDeleteBuffers(1, &vbo_unsel_);
  if (vao_unsel_) glDeleteVertexArrays(1, &vao_unsel_);
  if (vbo_sel_) glDeleteBuffers(1, &vbo_sel_);
  if (vao_sel_) glDeleteVertexArrays(1, &vao_sel_);
  if (vbo_grid_) glDeleteBuffers(1, &vbo_grid_);
  if (vao_grid_) glDeleteVertexArrays(1, &vao_grid_);
  if (prog_) glDeleteProgram(prog_);
  doneCurrent();
}

int Viewport2D::axis_u() const { return (type_ == OrthoViewType::SideYZ) ? 1 : 0; }
int Viewport2D::axis_v() const { return (type_ == OrthoViewType::TopXY) ? 1 : 2; }
int Viewport2D::axis_depth() const {
  if (type_ == OrthoViewType::TopXY) return 2;
  if (type_ == OrthoViewType::FrontXZ) return 1;
  return 0;
}

QString Viewport2D::view_title() const {
  switch (type_) {
    case OrthoViewType::TopXY: return "top (x/y)";
    case OrthoViewType::FrontXZ: return "front (x/z)";
    case OrthoViewType::SideYZ: return "side (y/z)";
  }
  return "2D";
}

double Viewport2D::get_comp(const Vec3 &p, int ax) const {
  return (ax == 0) ? p.x : (ax == 1 ? p.y : p.z);
}

void Viewport2D::set_comp(Vec3 &p, int ax, double val) const {
  if (ax == 0) p.x = val;
  else if (ax == 1) p.y = val;
  else p.z = val;
}

QPointF Viewport2D::world_to_screen(double u, double v) const {
  return {width() * 0.5 + (u - pan_u_) * zoom_, height() * 0.5 - (v - pan_v_) * zoom_};
}

void Viewport2D::screen_to_world(const QPointF &p, double &u, double &v) const {
  u = pan_u_ + (p.x() - width() * 0.5) / zoom_;
  v = pan_v_ - (p.y() - height() * 0.5) / zoom_;
}

void Viewport2D::center_on(const Vec3 &pt) {
  pan_u_ = get_comp(pt, axis_u());
  pan_v_ = get_comp(pt, axis_v());
  update();
}

void Viewport2D::frame_bounds(const BBox &bb) {
  if (!bb.valid()) return;
  Vec3 c = bb.center(), s = bb.size();
  pan_u_ = get_comp(c, axis_u());
  pan_v_ = get_comp(c, axis_v());
  double zu = (width() * 0.75) / std::max(64.0, get_comp(s, axis_u()));
  double zv = (height() * 0.75) / std::max(64.0, get_comp(s, axis_v()));
  zoom_ = std::clamp(std::min(zu, zv), 0.015, 12.0);
  update();
}

void Viewport2D::initializeGL() {
  initializeOpenGLFunctions();
  prog_ = build_2d_program(this);
  auto mk = [&](GLuint &vao, GLuint &vbo) {
    glGenVertexArrays(1, &vao);
    glGenBuffers(1, &vbo);
    glBindVertexArray(vao);
    glBindBuffer(GL_ARRAY_BUFFER, vbo);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, sizeof(LineVert2D), reinterpret_cast<void *>(0));
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, sizeof(LineVert2D), reinterpret_cast<void *>(8));
    glBindVertexArray(0);
  };
  mk(vao_unsel_, vbo_unsel_);
  mk(vao_sel_, vbo_sel_);
  mk(vao_grid_, vbo_grid_);
  glClearColor(0.06f, 0.07f, 0.09f, 1.0f);
}

void Viewport2D::resizeGL(int w, int h) {
  glViewport(0, 0, std::max(1, w), std::max(1, h));
}

void Viewport2D::sync_gpu_buffers() {
  if (!doc_ || !prog_) return;
  if (synced_geom_rev_ == doc_->geometry_revision && synced_sel_rev_ == doc_->selection_revision) return;
  synced_geom_rev_ = doc_->geometry_revision;
  synced_sel_rev_ = doc_->selection_revision;

  const int au = axis_u(), av = axis_v();
  std::vector<LineVert2D> unsel, sel;
  auto push_seg = [](std::vector<LineVert2D> &dst, double u0, double v0, double u1, double v1,
                     float r, float g, float b, float a = 1.0f) {
    dst.push_back({static_cast<float>(u0), static_cast<float>(v0), r, g, b, a});
    dst.push_back({static_cast<float>(u1), static_cast<float>(v1), r, g, b, a});
  };

  for (const auto &s : doc_->solids) {
    if (!doc_->is_solid_visible(s)) continue;
    auto &dst = s.selected ? sel : unsel;
    float r = s.selected ? 1.0f : (s.wire_r / 255.0f);
    float g = s.selected ? 0.25f : (s.wire_g / 255.0f);
    float b = s.selected ? 0.22f : (s.wire_b / 255.0f);
    for (const auto &sd : s.brush.sides) {
      const auto &pts = sd.winding.pts;
      if (pts.size() < 2) continue;
      for (size_t k = 0; k < pts.size(); ++k) {
        const Vec3 &pa = pts[k];
        const Vec3 &pb = pts[(k + 1) % pts.size()];
        push_seg(dst, get_comp(pa, au), get_comp(pa, av), get_comp(pb, au), get_comp(pb, av), r, g, b);
      }
    }
  }

  for (const auto &e : doc_->entities) {
    if (e.is_brush_entity || !doc_->is_entity_visible(e)) continue;
    auto &dst = e.selected ? sel : unsel;
    float r = 0.88f, g = 0.42f, b = 0.92f;
    if (e.selected) { r = 1.0f; g = 0.25f; b = 0.22f; }
    else if (e.classname.rfind("info_player_", 0) == 0) { r = 0.24f; g = 0.90f; b = 0.36f; }
    else if (e.classname.rfind("light", 0) == 0) { r = 1.0f; g = 0.90f; b = 0.30f; }
    else if (e.classname.rfind("prop_", 0) == 0) { r = 0.96f; g = 0.62f; b = 0.22f; }
    BBox eb = e.point_bounds();
    double u0 = get_comp(eb.mins, au), u1 = get_comp(eb.maxs, au);
    double v0 = get_comp(eb.mins, av), v1 = get_comp(eb.maxs, av);
    push_seg(dst, u0, v0, u1, v0, r, g, b);
    push_seg(dst, u1, v0, u1, v1, r, g, b);
    push_seg(dst, u1, v1, u0, v1, r, g, b);
    push_seg(dst, u0, v1, u0, v0, r, g, b);
  }

  if (doc_->show_pointfile && doc_->pointfile_pts.size() >= 2) {
    for (size_t k = 0; k + 1 < doc_->pointfile_pts.size(); ++k) {
      push_seg(sel, get_comp(doc_->pointfile_pts[k], au), get_comp(doc_->pointfile_pts[k], av),
               get_comp(doc_->pointfile_pts[k + 1], au), get_comp(doc_->pointfile_pts[k + 1], av),
               1.0f, 0.15f, 0.15f);
    }
  }

  cnt_unsel_ = static_cast<uint32_t>(unsel.size());
  glBindBuffer(GL_ARRAY_BUFFER, vbo_unsel_);
  glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(unsel.size() * sizeof(LineVert2D)),
               unsel.empty() ? nullptr : unsel.data(), GL_STATIC_DRAW);

  cnt_sel_ = static_cast<uint32_t>(sel.size());
  glBindBuffer(GL_ARRAY_BUFFER, vbo_sel_);
  glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(sel.size() * sizeof(LineVert2D)),
               sel.empty() ? nullptr : sel.data(), GL_DYNAMIC_DRAW);
}

int Viewport2D::hit_test_handle(const QPointF &sp, const BBox &bb) const {
  if (!bb.valid()) return -1;
  double u0 = get_comp(bb.mins, axis_u()), u1 = get_comp(bb.maxs, axis_u());
  double v0 = get_comp(bb.mins, axis_v()), v1 = get_comp(bb.maxs, axis_v());
  double um = 0.5 * (u0 + u1), vm = 0.5 * (v0 + v1);
  // 0:TL 1:T 2:TR 3:R 4:BR 5:B 6:BL 7:L
  const QPointF pts[8] = {
      world_to_screen(u0, v1), world_to_screen(um, v1), world_to_screen(u1, v1),
      world_to_screen(u1, vm), world_to_screen(u1, v0), world_to_screen(um, v0),
      world_to_screen(u0, v0), world_to_screen(u0, vm),
  };
  for (int i = 0; i < 8; ++i) {
    if (handle_mode_ == HandleMode2D::Rotate && (i & 1) == 1) continue;  // corners only
    if (handle_mode_ == HandleMode2D::Skew && (i & 1) == 0) continue;    // edges only
    if (std::abs(sp.x() - pts[i].x()) <= 7.5 && std::abs(sp.y() - pts[i].y()) <= 7.5) return i;
  }
  return -1;
}

void Viewport2D::paintGL() {
  glClear(GL_COLOR_BUFFER_BIT);
  if (!doc_ || !prog_) return;
  sync_gpu_buffers();

  const int au = axis_u(), av = axis_v();
  double u_min = 0, u_max = 0, v_min = 0, v_max = 0;
  screen_to_world({0, static_cast<double>(height())}, u_min, v_min);
  screen_to_world({static_cast<double>(width()), 0}, u_max, v_max);

  glUseProgram(prog_);
  glUniform2f(glGetUniformLocation(prog_, "uPan"), static_cast<float>(pan_u_), static_cast<float>(pan_v_));
  glUniform2f(glGetUniformLocation(prog_, "uScale"),
              static_cast<float>(2.0 * zoom_ / std::max(1, width())),
              static_cast<float>(2.0 * zoom_ / std::max(1, height())));

  // 1. GPU Adaptive Hammer Grid
  if (doc_->show_2d_grid) {
    double step = std::max(1.0, doc_->grid_size);
    while (step * zoom_ < 8.0) step *= 2.0;
    double major_step = std::max(64.0, step * 8.0);
    std::vector<LineVert2D> glines;
    auto add_l = [&](double x0, double y0, double x1, double y1, float r, float g, float b) {
      glines.push_back({static_cast<float>(x0), static_cast<float>(y0), r, g, b, 1.0f});
      glines.push_back({static_cast<float>(x1), static_cast<float>(y1), r, g, b, 1.0f});
    };
    for (double u = std::floor(u_min / step) * step; u <= u_max; u += step) {
      if (std::abs(u) < 0.01) add_l(u, v_min, u, v_max, 0.25f, 0.52f, 0.72f);
      else if (std::abs(std::fmod(u, 1024.0)) < 0.01) add_l(u, v_min, u, v_max, 0.38f, 0.22f, 0.22f);
      else if (std::abs(std::fmod(u, major_step)) < 0.01) add_l(u, v_min, u, v_max, 0.22f, 0.24f, 0.28f);
      else add_l(u, v_min, u, v_max, 0.13f, 0.14f, 0.17f);
    }
    for (double v = std::floor(v_min / step) * step; v <= v_max; v += step) {
      if (std::abs(v) < 0.01) add_l(u_min, v, u_max, v, 0.25f, 0.52f, 0.72f);
      else if (std::abs(std::fmod(v, 1024.0)) < 0.01) add_l(u_min, v, u_max, v, 0.38f, 0.22f, 0.22f);
      else if (std::abs(std::fmod(v, major_step)) < 0.01) add_l(u_min, v, u_max, v, 0.22f, 0.24f, 0.28f);
      else add_l(u_min, v, u_max, v, 0.13f, 0.14f, 0.17f);
    }
    glBindVertexArray(vao_grid_);
    glBindBuffer(GL_ARRAY_BUFFER, vbo_grid_);
    glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(glines.size() * sizeof(LineVert2D)),
                 glines.data(), GL_STREAM_DRAW);
    glLineWidth(1.0f);
    glDrawArrays(GL_LINES, 0, static_cast<GLsizei>(glines.size()));
  }

  // 2. GPU Unselected & Selected Wireframes (144 FPS!)
  if (cnt_unsel_ > 0) {
    glBindVertexArray(vao_unsel_);
    glLineWidth(1.0f);
    glDrawArrays(GL_LINES, 0, static_cast<GLsizei>(cnt_unsel_));
  }
  if (cnt_sel_ > 0) {
    glBindVertexArray(vao_sel_);
    glLineWidth(2.0f);
    glDrawArrays(GL_LINES, 0, static_cast<GLsizei>(cnt_sel_));
    glLineWidth(1.0f);
  }
  glBindVertexArray(0);

  // 3. Crisp QPainter 2D CAD Overlays (Selection Handles, Dimensions, Box-Select, 3D Camera Frustum!)
  QPainter p(this);
  p.setRenderHint(QPainter::Antialiasing, true);

  // Live 3D Camera Frustum Icon in 2D!
  {
    double yr = doc_->cam_yaw_deg * kDeg2Rad;
    double pr = doc_->cam_pitch_deg * kDeg2Rad;
    Vec3 fwd{std::cos(pr) * std::cos(yr), std::cos(pr) * std::sin(yr), std::sin(pr)};
    QPointF cam_sp = world_to_screen(get_comp(doc_->cam_pos, au), get_comp(doc_->cam_pos, av));
    QPointF tip_sp = world_to_screen(get_comp(doc_->cam_pos + fwd * 140.0, au),
                                     get_comp(doc_->cam_pos + fwd * 140.0, av));
    QPointF d = tip_sp - cam_sp;
    QPointF perp(-d.y() * 0.45, d.x() * 0.45);
    p.setPen(QPen(QColor(80, 225, 255, 200), 1.5));
    p.drawLine(cam_sp, tip_sp + perp);
    p.drawLine(cam_sp, tip_sp - perp);
    p.setBrush(QColor(60, 210, 255));
    p.setPen(QPen(Qt::black, 1));
    p.drawEllipse(cam_sp, 5.0, 5.0);
    p.setBrush(Qt::NoBrush);
  }

  // Entity classname labels in 2D when zoomed in (classic Hammer!)
  if (zoom_ >= 0.42) {
    p.setPen(QColor(210, 218, 232, 200));
    for (const auto &e : doc_->entities) {
      if (e.is_brush_entity || !doc_->is_entity_visible(e)) continue;
      double eu = get_comp(e.origin, au), ev = get_comp(e.origin, av);
      if (eu < u_min || eu > u_max || ev < v_min || ev > v_max) continue;
      QPointF sp = world_to_screen(eu, ev);
      p.drawText(sp + QPointF(8, -6), QString::fromStdString(e.classname));
    }
  }

  // Stage 2: Vertex Tool (Shift+V) white corners + yellow edge midpoints + red selected!
  if (doc_->active_tool == ToolMode::Vertex && !doc_->vertex_handles.empty()) {
    for (const auto &vh : doc_->vertex_handles) {
      QPointF sp = world_to_screen(get_comp(vh.pos, au), get_comp(vh.pos, av));
      p.setPen(QPen(Qt::black, 1));
      if (vh.selected) p.setBrush(QColor(255, 55, 45));
      else if (vh.is_edge_mid) p.setBrush(QColor(255, 230, 60));
      else p.setBrush(Qt::white);
      double r = vh.is_edge_mid ? 3.5 : 4.5;
      p.drawRect(QRectF(sp.x() - r, sp.y() - r, r * 2.0, r * 2.0));
    }
    p.setBrush(Qt::NoBrush);
  }

  // Selection Bounding Box + Cyclic Hammer Handles (Resize / Rotate / Skew) + Dimensions
  if (doc_->has_selection() && doc_->active_tool != ToolMode::Vertex) {
    BBox sb = doc_->selection_bounds();
    if (sb.valid()) {
      double u0 = get_comp(sb.mins, au), u1 = get_comp(sb.maxs, au);
      double v0 = get_comp(sb.mins, av), v1 = get_comp(sb.maxs, av);
      double um = 0.5 * (u0 + u1), vm = 0.5 * (v0 + v1);
      QPointF tl = world_to_screen(u0, v1);
      QPointF br = world_to_screen(u1, v0);
      p.setPen(QPen(QColor(255, 235, 85), 1, Qt::DashLine));
      p.drawRect(QRectF(tl, br));

      const QPointF hpts[8] = {
          world_to_screen(u0, v1), world_to_screen(um, v1), world_to_screen(u1, v1),
          world_to_screen(u1, vm), world_to_screen(u1, v0), world_to_screen(um, v0),
          world_to_screen(u0, v0), world_to_screen(u0, vm),
      };
      p.setPen(QPen(Qt::black, 1));
      p.setBrush(Qt::white);
      for (int i = 0; i < 8; ++i) {
        if (handle_mode_ == HandleMode2D::Resize) {
          p.drawRect(QRectF(hpts[i].x() - 3.5, hpts[i].y() - 3.5, 7.0, 7.0));
        } else if (handle_mode_ == HandleMode2D::Rotate && (i & 1) == 0) {
          p.drawEllipse(hpts[i], 4.5, 4.5);
        } else if (handle_mode_ == HandleMode2D::Skew && (i & 1) == 1) {
          p.setBrush(QColor(140, 235, 255));
          p.drawRect(QRectF(hpts[i].x() - 4.0, hpts[i].y() - 4.0, 8.0, 8.0));
        }
      }
      if (handle_mode_ == HandleMode2D::Rotate) {
        QPointF cp = world_to_screen(um, vm);
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(QColor(255, 235, 90), 1.5));
        p.drawEllipse(cp, 5.0, 5.0);
        p.drawLine(cp + QPointF(-7, 0), cp + QPointF(7, 0));
        p.drawLine(cp + QPointF(0, -7), cp + QPointF(0, 7));
      }
      p.setBrush(Qt::NoBrush);
      p.setPen(QColor(255, 240, 120));
      p.drawText(QPointF(0.5 * (tl.x() + br.x()) - 18, tl.y() - 8),
                 QString::number(std::round(u1 - u0)));
      p.drawText(QPointF(br.x() + 8, 0.5 * (tl.y() + br.y()) + 4),
                 QString::number(std::round(v1 - v0)));
    }
  }

  // Marquee Box Selection rectangle
  if (drag_ == DragAction::BoxSelect) {
    QPointF p0 = world_to_screen(drag_start_u_, drag_start_v_);
    QPointF p1 = world_to_screen(cur_world_u_, cur_world_v_);
    p.setPen(QPen(QColor(255, 235, 95), 1.5, Qt::DashLine));
    p.setBrush(QColor(255, 235, 95, 28));
    p.drawRect(QRectF(p0, p1).normalized());
    p.setBrush(Qt::NoBrush);
  }

  // Block Tool preview
  if (doc_->has_block_preview && doc_->block_preview_box.valid()) {
    QPointF tl = world_to_screen(get_comp(doc_->block_preview_box.mins, au),
                                 get_comp(doc_->block_preview_box.maxs, av));
    QPointF br = world_to_screen(get_comp(doc_->block_preview_box.maxs, au),
                                 get_comp(doc_->block_preview_box.mins, av));
    p.setPen(QPen(QColor(95, 255, 130), 2, Qt::DashLine));
    p.setBrush(QColor(60, 220, 100, 32));
    p.drawRect(QRectF(tl, br));
    p.setBrush(Qt::NoBrush);
    p.setPen(QColor(150, 255, 170));
    p.drawText(QPointF(tl.x() + 4, tl.y() - 6),
               QString("%1 x %2 (Enter)")
                   .arg(std::round(get_comp(doc_->block_preview_box.maxs, au) - get_comp(doc_->block_preview_box.mins, au)))
                   .arg(std::round(get_comp(doc_->block_preview_box.maxs, av) - get_comp(doc_->block_preview_box.mins, av))));
  }

  // Clipping Tool cut line & draggable handles
  if (doc_->has_clip_preview) {
    QPointF p0 = world_to_screen(get_comp(doc_->clip_p0, au), get_comp(doc_->clip_p0, av));
    QPointF p1 = world_to_screen(get_comp(doc_->clip_p1, au), get_comp(doc_->clip_p1, av));
    p.setPen(QPen(QColor(255, 80, 70), 2));
    p.drawLine(p0, p1);
    p.setPen(QPen(Qt::black, 1));
    p.setBrush(Qt::white);
    p.drawEllipse(p0, 5.0, 5.0);
    p.drawEllipse(p1, 5.0, 5.0);
    p.setBrush(Qt::NoBrush);
    const char *mtxt = (doc_->clip_keep_mode == ClipKeepMode::KeepBoth)
                           ? "Keep Both"
                           : (doc_->clip_keep_mode == ClipKeepMode::KeepFront ? "Keep Front" : "Keep Back");
    p.setPen(QColor(255, 220, 130));
    p.drawText(p1 + QPointF(10, -6), QString("Clip: %1 (Shift+X / Enter)").arg(mtxt));
  }

  // Top-left label
  const char *hmode = (handle_mode_ == HandleMode2D::Resize) ? "" :
                      (handle_mode_ == HandleMode2D::Rotate ? " [ROTATE]" : " [SKEW]");
  p.fillRect(QRect(4, 4, 175, 20), QColor(12, 14, 18, 190));
  p.setPen(QColor(210, 218, 230));
  p.drawText(QRect(8, 5, 168, 18), Qt::AlignLeft | Qt::AlignVCenter,
             QString("%1  [%2]%3").arg(view_title()).arg(doc_->grid_size).arg(hmode));
}

void Viewport2D::mousePressEvent(QMouseEvent *ev) {
  setFocus();
  last_mouse_ = ev->pos();
  moved_during_drag_ = false;
  if (!doc_) return;

  if (ev->button() == Qt::MiddleButton || (ev->button() == Qt::LeftButton && space_held_)) {
    drag_ = DragAction::Pan;
    setCursor(Qt::ClosedHandCursor);
    return;
  }
  if (ev->button() == Qt::RightButton) {
    if (doc_->active_tool == ToolMode::Magnify) {
      zoom_ = std::clamp(zoom_ / 1.5, 0.01, 24.0);
      update();
      return;
    }
    emit contextMenuRequested(ev->globalPosition().toPoint());
    return;
  }

  double wu = 0, wv = 0;
  screen_to_world(ev->position(), wu, wv);
  double su = doc_->snap(wu), sv = doc_->snap(wv);
  cur_world_u_ = wu; cur_world_v_ = wv;

  if (ev->button() == Qt::LeftButton) {
    if (doc_->active_tool == ToolMode::Magnify) {
      pan_u_ = wu; pan_v_ = wv;
      zoom_ = std::clamp(zoom_ * 1.5, 0.01, 24.0);
      update();
      return;
    }

    // Check clicking on 3D camera icon in 2D to drag it!
    QPointF cam_sp = world_to_screen(get_comp(doc_->cam_pos, axis_u()), get_comp(doc_->cam_pos, axis_v()));
    if (doc_->active_tool == ToolMode::Camera ||
        std::hypot(ev->position().x() - cam_sp.x(), ev->position().y() - cam_sp.y()) <= 8.0) {
      drag_ = DragAction::MoveCamera;
      set_comp(doc_->cam_pos, axis_u(), su);
      set_comp(doc_->cam_pos, axis_v(), sv);
      emit cameraMoved();
      return;
    }

    if (doc_->active_tool == ToolMode::Vertex) {
      // Pick closest vertex or edge midpoint handle!
      int hit_vi = -1;
      double best_d = 9.0;
      for (size_t i = 0; i < doc_->vertex_handles.size(); ++i) {
        const auto &vh = doc_->vertex_handles[i];
        QPointF sp = world_to_screen(get_comp(vh.pos, axis_u()), get_comp(vh.pos, axis_v()));
        double d = std::hypot(ev->position().x() - sp.x(), ev->position().y() - sp.y());
        if (d < best_d) { best_d = d; hit_vi = static_cast<int>(i); }
      }
      bool add = (ev->modifiers() & Qt::ControlModifier) != 0;
      if (hit_vi >= 0) {
        if (!add && !doc_->vertex_handles[static_cast<size_t>(hit_vi)].selected) {
          for (auto &vh : doc_->vertex_handles) vh.selected = false;
        }
        // Select all overlapping handles at this 2D position (so vertical stacks move together!)
        Vec3 target = doc_->vertex_handles[static_cast<size_t>(hit_vi)].pos;
        double tu = get_comp(target, axis_u()), tv = get_comp(target, axis_v());
        bool target_mid = doc_->vertex_handles[static_cast<size_t>(hit_vi)].is_edge_mid;
        for (auto &vh : doc_->vertex_handles) {
          if (vh.is_edge_mid == target_mid &&
              std::abs(get_comp(vh.pos, axis_u()) - tu) < 1.0 &&
              std::abs(get_comp(vh.pos, axis_v()) - tv) < 1.0) {
            vh.selected = add ? !vh.selected : true;
          }
        }
        doc_->push_undo("Move Vertices");
        drag_ = DragAction::DragVertex;
        last_snapped_u_ = su;
        last_snapped_v_ = sv;
        emit documentChanged();
        return;
      }
      if (!add) {
        for (auto &vh : doc_->vertex_handles) vh.selected = false;
        emit documentChanged();
      }
      return;
    }

    if (doc_->active_tool == ToolMode::Block) {
      drag_ = DragAction::CreateBlock;
      drag_start_u_ = su; drag_start_v_ = sv;
      doc_->has_block_preview = true;
      Vec3 mn{0, 0, 0}, mx{0, 0, 0};
      set_comp(mn, axis_u(), su); set_comp(mx, axis_u(), su + doc_->grid_size);
      set_comp(mn, axis_v(), sv); set_comp(mx, axis_v(), sv + doc_->grid_size);
      set_comp(mn, axis_depth(), doc_->last_brush_z0);
      set_comp(mx, axis_depth(), doc_->last_brush_z1);
      doc_->block_preview_box = {mn, mx};
      emit documentChanged();
      return;
    }

    if (doc_->active_tool == ToolMode::Clip) {
      if (doc_->has_clip_preview) {
        QPointF p0 = world_to_screen(get_comp(doc_->clip_p0, axis_u()), get_comp(doc_->clip_p0, axis_v()));
        QPointF p1 = world_to_screen(get_comp(doc_->clip_p1, axis_u()), get_comp(doc_->clip_p1, axis_v()));
        if (std::hypot(ev->position().x() - p0.x(), ev->position().y() - p0.y()) <= 9.0) {
          drag_ = DragAction::DragClipHandle0; return;
        }
        if (std::hypot(ev->position().x() - p1.x(), ev->position().y() - p1.y()) <= 9.0) {
          drag_ = DragAction::DragClipHandle1; return;
        }
      }
      drag_ = DragAction::CreateClip;
      doc_->has_clip_preview = true;
      doc_->clip_axis_u = axis_u(); doc_->clip_axis_v = axis_v();
      Vec3 pt{0, 0, 0};
      set_comp(pt, axis_u(), su); set_comp(pt, axis_v(), sv);
      doc_->clip_p0 = pt; doc_->clip_p1 = pt;
      emit documentChanged();
      return;
    }

    if (doc_->active_tool == ToolMode::Entity) {
      doc_->push_undo("Create Entity");
      Vec3 orig{0, 0, 0};
      set_comp(orig, axis_u(), su); set_comp(orig, axis_v(), sv);
      set_comp(orig, axis_depth(), 32.0);
      doc_->clear_selection();
      int ei = doc_->create_point_entity(doc_->current_entity_class, orig);
      if (ei >= 0) doc_->entities[static_cast<size_t>(ei)].selected = true;
      emit documentChanged();
      emit selectionChanged();
      return;
    }

    // Select Tool: check active handles (Resize / Rotate / Skew) first!
    if (doc_->has_selection()) {
      BBox sb = doc_->selection_bounds();
      int h = hit_test_handle(ev->position(), sb);
      if (h >= 0) {
        active_handle_ = h;
        orig_box_ = sb;
        drag_start_u_ = su; drag_start_v_ = sv;
        rot_pivot_ = sb.center();
        if (handle_mode_ == HandleMode2D::Resize) {
          doc_->push_undo("Resize Selection");
          drag_ = DragAction::ResizeSelection;
        } else if (handle_mode_ == HandleMode2D::Rotate) {
          doc_->push_undo("Rotate Selection");
          drag_ = DragAction::RotateSelection;
          last_rot_deg_ = 0.0;
        } else {
          doc_->push_undo("Skew Selection");
          drag_ = DragAction::SkewSelection;
          last_skew_val_ = 0.0;
        }
        return;
      }
      double u0 = get_comp(sb.mins, axis_u()), u1 = get_comp(sb.maxs, axis_u());
      double v0 = get_comp(sb.mins, axis_v()), v1 = get_comp(sb.maxs, axis_v());
      if (wu >= u0 && wu <= u1 && wv >= v0 && wv <= v1) {
        if (ev->modifiers() & Qt::ShiftModifier) doc_->duplicate_selection({0, 0, 0});
        else doc_->push_undo("Move Selection");
        drag_ = DragAction::MoveSelection;
        last_snapped_u_ = su; last_snapped_v_ = sv;
        return;
      }
    }

    // Pick object under cursor, or start Marquee Box Select if clicking empty space!
    double tol = 10.0 / zoom_;
    PickHit hit = doc_->pick_2d(wu, wv, axis_u(), axis_v(), tol);
    bool add = (ev->modifiers() & Qt::ControlModifier) != 0;
    if (hit.hit) {
      if (!add) doc_->clear_selection();
      if (hit.solid_index >= 0) {
        auto &s = doc_->solids[static_cast<size_t>(hit.solid_index)];
        s.selected = add ? !s.selected : true;
      } else if (hit.entity_index >= 0) {
        auto &e = doc_->entities[static_cast<size_t>(hit.entity_index)];
        e.selected = add ? !e.selected : true;
      }
      handle_mode_ = HandleMode2D::Resize;
      doc_->mark_selection_dirty();
      emit selectionChanged();
      update();
    } else {
      drag_ = DragAction::BoxSelect;
      drag_start_u_ = wu; drag_start_v_ = wv;
      if (!add) {
        doc_->clear_selection();
        emit selectionChanged();
      }
      update();
    }
  }
}

void Viewport2D::mouseMoveEvent(QMouseEvent *ev) {
  if (!doc_) return;
  double wu = 0, wv = 0;
  screen_to_world(ev->position(), wu, wv);
  double su = doc_->snap(wu), sv = doc_->snap(wv);
  cur_world_u_ = wu; cur_world_v_ = wv;
  emit cursorWorldMoved(su, sv);

  if (drag_ == DragAction::Pan) {
    QPoint d = ev->pos() - last_mouse_;
    pan_u_ -= d.x() / zoom_;
    pan_v_ += d.y() / zoom_;
    last_mouse_ = ev->pos();
    update();
    return;
  }

  if (drag_ == DragAction::MoveCamera) {
    set_comp(doc_->cam_pos, axis_u(), su);
    set_comp(doc_->cam_pos, axis_v(), sv);
    emit cameraMoved();
    return;
  }

  if (drag_ == DragAction::BoxSelect) {
    moved_during_drag_ = true;
    update();
    return;
  }

  if (drag_ == DragAction::DragVertex) {
    double du = su - last_snapped_u_, dv = sv - last_snapped_v_;
    if (std::abs(du) > 1e-6 || std::abs(dv) > 1e-6) {
      moved_during_drag_ = true;
      Vec3 delta{0, 0, 0};
      set_comp(delta, axis_u(), du);
      set_comp(delta, axis_v(), dv);
      doc_->move_selected_vertices(delta);
      last_snapped_u_ = su;
      last_snapped_v_ = sv;
      emit documentChanged();
    }
    return;
  }

  if (drag_ == DragAction::MoveSelection) {
    double du = su - last_snapped_u_, dv = sv - last_snapped_v_;
    if (std::abs(du) > 1e-6 || std::abs(dv) > 1e-6) {
      moved_during_drag_ = true;
      Vec3 delta{0, 0, 0};
      set_comp(delta, axis_u(), du); set_comp(delta, axis_v(), dv);
      doc_->translate_selection(delta, doc_->texture_lock);
      last_snapped_u_ = su; last_snapped_v_ = sv;
      emit documentChanged();
    }
    return;
  }

  if (drag_ == DragAction::ResizeSelection) {
    moved_during_drag_ = true;
    BBox cur = doc_->selection_bounds(), nb = cur;
    double du = su - drag_start_u_, dv = sv - drag_start_v_;
    double u0 = get_comp(orig_box_.mins, axis_u()), u1 = get_comp(orig_box_.maxs, axis_u());
    double v0 = get_comp(orig_box_.mins, axis_v()), v1 = get_comp(orig_box_.maxs, axis_v());
    if (active_handle_ == 0 || active_handle_ == 6 || active_handle_ == 7) u0 = std::min(u1 - doc_->grid_size, u0 + du);
    if (active_handle_ == 2 || active_handle_ == 3 || active_handle_ == 4) u1 = std::max(u0 + doc_->grid_size, u1 + du);
    if (active_handle_ == 4 || active_handle_ == 5 || active_handle_ == 6) v0 = std::min(v1 - doc_->grid_size, v0 + dv);
    if (active_handle_ == 0 || active_handle_ == 1 || active_handle_ == 2) v1 = std::max(v0 + doc_->grid_size, v1 + dv);
    set_comp(nb.mins, axis_u(), u0); set_comp(nb.maxs, axis_u(), u1);
    set_comp(nb.mins, axis_v(), v0); set_comp(nb.maxs, axis_v(), v1);
    if (cur.valid() && nb.valid()) {
      doc_->scale_selection(cur, nb);
      emit documentChanged();
    }
    return;
  }

  if (drag_ == DragAction::RotateSelection) {
    moved_during_drag_ = true;
    double pu = get_comp(rot_pivot_, axis_u()), pv = get_comp(rot_pivot_, axis_v());
    double a0 = std::atan2(drag_start_v_ - pv, drag_start_u_ - pu);
    double a1 = std::atan2(wv - pv, wu - pu);
    double deg = (a1 - a0) / kDeg2Rad;
    if (!(ev->modifiers() & Qt::ShiftModifier)) deg = std::round(deg / 15.0) * 15.0;
    double step_deg = deg - last_rot_deg_;
    if (std::abs(step_deg) > 0.1) {
      double sign = (type_ == OrthoViewType::FrontXZ) ? -1.0 : 1.0;
      doc_->rotate_selection(axis_depth(), step_deg * sign, rot_pivot_);
      last_rot_deg_ = deg;
      emit statusMessage(QString("Rotate: %1°").arg(deg));
      emit documentChanged();
    }
    return;
  }

  if (drag_ == DragAction::SkewSelection) {
    moved_during_drag_ = true;
    double span_u = std::max(16.0, get_comp(orig_box_.maxs, axis_u()) - get_comp(orig_box_.mins, axis_u()));
    double span_v = std::max(16.0, get_comp(orig_box_.maxs, axis_v()) - get_comp(orig_box_.mins, axis_v()));
    bool horiz = (active_handle_ == 1 || active_handle_ == 5);
    double val = horiz ? ((su - drag_start_u_) / span_v) : ((sv - drag_start_v_) / span_u);
    if (active_handle_ == 5 || active_handle_ == 7) val = -val;
    double step_s = val - last_skew_val_;
    if (std::abs(step_s) > 0.01) {
      doc_->skew_selection(horiz ? axis_u() : axis_v(), horiz ? axis_v() : axis_u(), step_s, rot_pivot_);
      last_skew_val_ = val;
      emit documentChanged();
    }
    return;
  }

  if (drag_ == DragAction::CreateBlock) {
    Vec3 mn = doc_->block_preview_box.mins, mx = doc_->block_preview_box.maxs;
    set_comp(mn, axis_u(), std::min(drag_start_u_, su));
    set_comp(mx, axis_u(), std::max(drag_start_u_, su));
    set_comp(mn, axis_v(), std::min(drag_start_v_, sv));
    set_comp(mx, axis_v(), std::max(drag_start_v_, sv));
    doc_->block_preview_box = {mn, mx};
    emit documentChanged();
    return;
  }

  if (drag_ == DragAction::CreateClip || drag_ == DragAction::DragClipHandle1) {
    Vec3 pt = doc_->clip_p1;
    set_comp(pt, axis_u(), su); set_comp(pt, axis_v(), sv);
    doc_->clip_p1 = pt;
    emit documentChanged();
    return;
  }
  if (drag_ == DragAction::DragClipHandle0) {
    Vec3 pt = doc_->clip_p0;
    set_comp(pt, axis_u(), su); set_comp(pt, axis_v(), sv);
    doc_->clip_p0 = pt;
    emit documentChanged();
    return;
  }

  if (doc_->active_tool == ToolMode::Select && doc_->has_selection()) {
    int h = hit_test_handle(ev->position(), doc_->selection_bounds());
    if (h >= 0) {
      if (handle_mode_ == HandleMode2D::Rotate) setCursor(Qt::PointingHandCursor);
      else if (h == 1 || h == 5) setCursor(Qt::SizeVerCursor);
      else if (h == 3 || h == 7) setCursor(Qt::SizeHorCursor);
      else if (h == 0 || h == 4) setCursor(Qt::SizeFDiagCursor);
      else setCursor(Qt::SizeBDiagCursor);
    } else {
      setCursor(Qt::ArrowCursor);
    }
  }
}

void Viewport2D::mouseReleaseEvent(QMouseEvent *ev) {
  if (drag_ == DragAction::Pan) setCursor(Qt::ArrowCursor);
  if (drag_ == DragAction::BoxSelect && moved_during_drag_ && doc_) {
    bool add = (ev->modifiers() & Qt::ControlModifier) != 0;
    doc_->select_in_box_2d(drag_start_u_, drag_start_v_, cur_world_u_, cur_world_v_,
                           axis_u(), axis_v(), add);
    emit selectionChanged();
    update();
  } else if (drag_ == DragAction::MoveSelection && !moved_during_drag_) {
    // Classic Hammer behavior: single click inside selection cycles Resize -> Rotate -> Skew!
    handle_mode_ = static_cast<HandleMode2D>((static_cast<int>(handle_mode_) + 1) % 3);
    update();
  }
  drag_ = DragAction::None;
  active_handle_ = -1;
}

void Viewport2D::wheelEvent(QWheelEvent *ev) {
  double bu = 0, bv = 0;
  screen_to_world(ev->position(), bu, bv);
  double factor = (ev->angleDelta().y() > 0) ? 1.2 : (1.0 / 1.2);
  zoom_ = std::clamp(zoom_ * factor, 0.01, 24.0);
  double au = 0, av = 0;
  screen_to_world(ev->position(), au, av);
  pan_u_ += (bu - au);
  pan_v_ += (bv - av);
  update();
}

void Viewport2D::keyPressEvent(QKeyEvent *ev) {
  if (ev->key() == Qt::Key_Space) {
    space_held_ = true;
    setCursor(Qt::OpenHandCursor);
    return;
  }
  if ((ev->key() == Qt::Key_Return || ev->key() == Qt::Key_Enter) && doc_) {
    if (doc_->active_tool == ToolMode::Block && doc_->has_block_preview && doc_->block_preview_box.valid()) {
      doc_->push_undo("Create Primitive");
      doc_->clear_selection();
      int idx = doc_->create_primitive(doc_->active_primitive, doc_->block_preview_box.mins,
                                       doc_->block_preview_box.maxs, doc_->primitive_faces,
                                       doc_->current_material);
      if (idx >= 0 && doc_->active_primitive != PrimitiveType::Arch) {
        doc_->solids[static_cast<size_t>(idx)].selected = true;
      }
      doc_->has_block_preview = false;
      emit documentChanged();
      emit selectionChanged();
      return;
    }
    if (doc_->active_tool == ToolMode::Clip && doc_->has_clip_preview) {
      Vec3 d = doc_->clip_p1 - doc_->clip_p0;
      if (d.length() > 1.0) {
        Vec3 depth_dir{0, 0, 0};
        set_comp(depth_dir, axis_depth(), 1.0);
        Vec3 n = d.cross(depth_dir).normalized();
        Plane clip_plane{n, n.dot(doc_->clip_p0)};
        int cnt = doc_->clip_selection(clip_plane, doc_->clip_keep_mode, "TOOLS/TOOLSNODRAW");
        doc_->has_clip_preview = false;
        emit statusMessage(QString("Clipped %1 brush(es)").arg(cnt));
        emit documentChanged();
        emit selectionChanged();
        return;
      }
    }
  }
  if (ev->key() == Qt::Key_F && (ev->modifiers() & Qt::ControlModifier) &&
      doc_ && doc_->active_tool == ToolMode::Vertex) {
    int m = doc_->merge_selected_vertices();
    if (m >= 2) {
      emit statusMessage(QString("Merged %1 vertices").arg(m));
      emit documentChanged();
    }
    return;
  }
  if (ev->key() == Qt::Key_Escape && doc_) {
    doc_->has_block_preview = false;
    doc_->has_clip_preview = false;
    emit documentChanged();
    return;
  }
  QOpenGLWidget::keyPressEvent(ev);
}

void Viewport2D::keyReleaseEvent(QKeyEvent *ev) {
  if (ev->key() == Qt::Key_Space) {
    space_held_ = false;
    if (drag_ != DragAction::Pan) setCursor(Qt::ArrowCursor);
    return;
  }
  QOpenGLWidget::keyReleaseEvent(ev);
}

}  // namespace hammer
