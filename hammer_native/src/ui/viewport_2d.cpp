#include "ui/viewport_2d.hpp"

#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QWheelEvent>
#include <algorithm>
#include <cmath>

using namespace source_core;

namespace hammer {

Viewport2D::Viewport2D(MapDocument *doc, OrthoViewType type, QWidget *parent)
    : QWidget(parent), doc_(doc), type_(type) {
  setMouseTracking(true);
  setFocusPolicy(Qt::StrongFocus);
  setAutoFillBackground(false);
}

int Viewport2D::axis_u() const {
  return (type_ == OrthoViewType::SideYZ) ? 1 : 0;
}

int Viewport2D::axis_v() const {
  return (type_ == OrthoViewType::TopXY) ? 1 : 2;
}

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
  double sx = width() * 0.5 + (u - pan_u_) * zoom_;
  double sy = height() * 0.5 - (v - pan_v_) * zoom_;
  return {sx, sy};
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
  Vec3 c = bb.center();
  Vec3 s = bb.size();
  pan_u_ = get_comp(c, axis_u());
  pan_v_ = get_comp(c, axis_v());
  double span_u = std::max(64.0, get_comp(s, axis_u()));
  double span_v = std::max(64.0, get_comp(s, axis_v()));
  double zu = (width() * 0.75) / span_u;
  double zv = (height() * 0.75) / span_v;
  zoom_ = std::clamp(std::min(zu, zv), 0.015, 12.0);
  update();
}

int Viewport2D::hit_test_resize_handle(const QPointF &sp, const BBox &bb) const {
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
    if (std::abs(sp.x() - pts[i].x()) <= 7.0 && std::abs(sp.y() - pts[i].y()) <= 7.0) {
      return i;
    }
  }
  return -1;
}

void Viewport2D::paintEvent(QPaintEvent *) {
  QPainter p(this);
  p.fillRect(rect(), QColor(18, 20, 24));
  if (!doc_) return;

  const int au = axis_u(), av = axis_v();
  double u_min = 0, u_max = 0, v_min = 0, v_max = 0;
  screen_to_world({0, static_cast<double>(height())}, u_min, v_min);
  screen_to_world({static_cast<double>(width()), 0}, u_max, v_max);

  // Adaptive Hammer grid (never turns into solid mush when zoomed out!)
  double step = std::max(1.0, doc_->grid_size);
  while (step * zoom_ < 8.0) step *= 2.0;
  double major_step = std::max(64.0, step * 8.0);

  double start_u = std::floor(u_min / step) * step;
  double start_v = std::floor(v_min / step) * step;

  QPen minor_pen(QColor(36, 40, 48), 1);
  QPen major_pen(QColor(54, 60, 72), 1);
  QPen super_pen(QColor(82, 55, 55), 1);  // 1024 HU Hammer major division
  QPen axis_pen(QColor(70, 125, 165), 1);

  for (double u = start_u; u <= u_max; u += step) {
    QPointF s = world_to_screen(u, 0);
    if (std::abs(u) < 0.01) p.setPen(axis_pen);
    else if (std::abs(std::fmod(u, 1024.0)) < 0.01) p.setPen(super_pen);
    else if (std::abs(std::fmod(u, major_step)) < 0.01) p.setPen(major_pen);
    else p.setPen(minor_pen);
    p.drawLine(QPointF(s.x(), 0), QPointF(s.x(), height()));
  }
  for (double v = start_v; v <= v_max; v += step) {
    QPointF s = world_to_screen(0, v);
    if (std::abs(v) < 0.01) p.setPen(axis_pen);
    else if (std::abs(std::fmod(v, 1024.0)) < 0.01) p.setPen(super_pen);
    else if (std::abs(std::fmod(v, major_step)) < 0.01) p.setPen(major_pen);
    else p.setPen(minor_pen);
    p.drawLine(QPointF(0, s.y()), QPointF(width(), s.y()));
  }

  // Draw brush wireframes (unselected first, then selected in bright red!)
  auto draw_solid = [&](const MapSolidItem &s, bool sel_pass) {
    if (s.selected != sel_pass || !doc_->is_solid_visible(s)) return;
    BBox bb = s.bounds();
    if (!bb.valid()) return;
    if (get_comp(bb.maxs, au) < u_min || get_comp(bb.mins, au) > u_max ||
        get_comp(bb.maxs, av) < v_min || get_comp(bb.mins, av) > v_max) {
      return;
    }
    QPen pen(sel_pass ? QColor(255, 70, 60) : QColor(s.wire_r, s.wire_g, s.wire_b), sel_pass ? 2 : 1);
    p.setPen(pen);
    for (const auto &sd : s.brush.sides) {
      const auto &pts = sd.winding.pts;
      if (pts.size() < 2) continue;
      for (size_t k = 0; k < pts.size(); ++k) {
        const Vec3 &a = pts[k];
        const Vec3 &b = pts[(k + 1) % pts.size()];
        p.drawLine(world_to_screen(get_comp(a, au), get_comp(a, av)),
                   world_to_screen(get_comp(b, au), get_comp(b, av)));
      }
    }
    // Center X mark (classic Hammer brush center)
    Vec3 cen = bb.center();
    QPointF sc = world_to_screen(get_comp(cen, au), get_comp(cen, av));
    p.drawLine(sc + QPointF(-3, -3), sc + QPointF(3, 3));
    p.drawLine(sc + QPointF(-3, 3), sc + QPointF(3, -3));
  };

  for (const auto &s : doc_->solids) draw_solid(s, false);
  for (const auto &s : doc_->solids) draw_solid(s, true);

  // Draw point entities
  for (const auto &e : doc_->entities) {
    if (e.is_brush_entity || !doc_->is_entity_visible(e)) continue;
    BBox eb = e.point_bounds();
    QPointF tl = world_to_screen(get_comp(eb.mins, au), get_comp(eb.maxs, av));
    QPointF br = world_to_screen(get_comp(eb.maxs, au), get_comp(eb.mins, av));
    QRectF r(tl, br);
    QColor col = e.selected ? QColor(255, 70, 60) : QColor(225, 110, 235);
    if (!e.selected) {
      if (e.classname.rfind("info_player_", 0) == 0) col = QColor(65, 225, 95);
      else if (e.classname.rfind("light", 0) == 0) col = QColor(255, 230, 80);
      else if (e.classname.rfind("prop_", 0) == 0) col = QColor(245, 155, 55);
    }
    p.setPen(QPen(col, e.selected ? 2 : 1));
    p.drawRect(r);
  }

  // Selection bounding box, 8 white resize handles & live W x H dimensions!
  if (doc_->has_selection()) {
    BBox sb = doc_->selection_bounds();
    if (sb.valid()) {
      double u0 = get_comp(sb.mins, au), u1 = get_comp(sb.maxs, au);
      double v0 = get_comp(sb.mins, av), v1 = get_comp(sb.maxs, av);
      double um = 0.5 * (u0 + u1), vm = 0.5 * (v0 + v1);
      QPointF tl = world_to_screen(u0, v1);
      QPointF br = world_to_screen(u1, v0);
      QPen dash(QColor(255, 240, 90), 1, Qt::DashLine);
      p.setPen(dash);
      p.drawRect(QRectF(tl, br));

      const QPointF handles[8] = {
          world_to_screen(u0, v1), world_to_screen(um, v1), world_to_screen(u1, v1),
          world_to_screen(u1, vm), world_to_screen(u1, v0), world_to_screen(um, v0),
          world_to_screen(u0, v0), world_to_screen(u0, vm),
      };
      p.setPen(QPen(Qt::black, 1));
      p.setBrush(Qt::white);
      for (const auto &h : handles) {
        p.drawRect(QRectF(h.x() - 3.5, h.y() - 3.5, 7.0, 7.0));
      }
      p.setBrush(Qt::NoBrush);

      // Dimension labels (exact Hammer++ style!)
      p.setPen(QColor(255, 240, 120));
      p.drawText(QPointF(0.5 * (tl.x() + br.x()) - 20, tl.y() - 8),
                 QString::number(std::round(u1 - u0)));
      p.drawText(QPointF(br.x() + 8, 0.5 * (tl.y() + br.y()) + 4),
                 QString::number(std::round(v1 - v0)));
    }
  }

  // Live Block Tool preview box
  if (doc_->has_block_preview && doc_->block_preview_box.valid()) {
    double u0 = get_comp(doc_->block_preview_box.mins, au);
    double u1 = get_comp(doc_->block_preview_box.maxs, au);
    double v0 = get_comp(doc_->block_preview_box.mins, av);
    double v1 = get_comp(doc_->block_preview_box.maxs, av);
    QPointF tl = world_to_screen(u0, v1);
    QPointF br = world_to_screen(u1, v0);
    p.setPen(QPen(QColor(95, 255, 130), 2, Qt::DashLine));
    p.setBrush(QColor(60, 220, 100, 32));
    p.drawRect(QRectF(tl, br));
    p.setBrush(Qt::NoBrush);
    p.setPen(QColor(150, 255, 170));
    p.drawText(QPointF(tl.x() + 4, tl.y() - 6),
               QString("%1 x %2 (Enter = Create)").arg(std::round(u1 - u0)).arg(std::round(v1 - v0)));
  }

  // Live Clipping Tool cut line
  if (doc_->has_clip_preview) {
    QPointF p0 = world_to_screen(get_comp(doc_->clip_p0, au), get_comp(doc_->clip_p0, av));
    QPointF p1 = world_to_screen(get_comp(doc_->clip_p1, au), get_comp(doc_->clip_p1, av));
    p.setPen(QPen(QColor(255, 80, 70), 2));
    p.drawLine(p0, p1);
    p.setBrush(Qt::white);
    p.drawEllipse(p0, 4.5, 4.5);
    p.drawEllipse(p1, 4.5, 4.5);
    p.setBrush(Qt::NoBrush);
    const char *mtxt = (doc_->clip_keep_mode == ClipKeepMode::KeepBoth)
                           ? "Keep Both"
                           : (doc_->clip_keep_mode == ClipKeepMode::KeepFront ? "Keep Front" : "Keep Back");
    p.setPen(QColor(255, 220, 130));
    p.drawText(p1 + QPointF(10, -6), QString("Clip: %1 (Shift+X cycle, Enter apply)").arg(mtxt));
  }

  // Top-left Hammer viewport label
  p.setPen(QColor(210, 215, 225));
  p.fillRect(QRect(4, 4, 130, 20), QColor(14, 16, 20, 190));
  p.drawText(QRect(8, 5, 122, 18), Qt::AlignLeft | Qt::AlignVCenter,
             QString("%1  [%2]").arg(view_title()).arg(doc_->grid_size));
}

void Viewport2D::mousePressEvent(QMouseEvent *ev) {
  setFocus();
  last_mouse_ = ev->pos();
  if (!doc_) return;

  if (ev->button() == Qt::MiddleButton || (ev->button() == Qt::LeftButton && space_held_)) {
    drag_ = DragAction::Pan;
    setCursor(Qt::ClosedHandCursor);
    return;
  }

  double wu = 0, wv = 0;
  screen_to_world(ev->position(), wu, wv);
  double su = doc_->snap(wu), sv = doc_->snap(wv);

  if (ev->button() == Qt::LeftButton) {
    if (doc_->active_tool == ToolMode::Block) {
      drag_ = DragAction::CreateBlock;
      drag_start_u_ = su;
      drag_start_v_ = sv;
      doc_->has_block_preview = true;
      Vec3 mn{0, 0, 0}, mx{0, 0, 0};
      set_comp(mn, axis_u(), su); set_comp(mx, axis_u(), su + doc_->grid_size);
      set_comp(mn, axis_v(), sv); set_comp(mx, axis_v(), sv + doc_->grid_size);
      set_comp(mn, axis_depth(), 0.0); set_comp(mx, axis_depth(), 128.0);
      doc_->block_preview_box = {mn, mx};
      emit documentChanged();
      return;
    }

    if (doc_->active_tool == ToolMode::Clip) {
      drag_ = DragAction::CreateClip;
      doc_->has_clip_preview = true;
      doc_->clip_axis_u = axis_u();
      doc_->clip_axis_v = axis_v();
      Vec3 pt{0, 0, 0};
      set_comp(pt, axis_u(), su);
      set_comp(pt, axis_v(), sv);
      doc_->clip_p0 = pt;
      doc_->clip_p1 = pt;
      emit documentChanged();
      return;
    }

    if (doc_->active_tool == ToolMode::Entity) {
      doc_->push_undo("Create Entity");
      Vec3 orig{0, 0, 0};
      set_comp(orig, axis_u(), su);
      set_comp(orig, axis_v(), sv);
      set_comp(orig, axis_depth(), 32.0);
      doc_->clear_selection();
      int ei = doc_->create_point_entity(doc_->current_entity_class, orig);
      if (ei >= 0) doc_->entities[static_cast<size_t>(ei)].selected = true;
      emit documentChanged();
      emit selectionChanged();
      return;
    }

    // Select tool: check 8 resize handles first!
    if (doc_->has_selection()) {
      BBox sb = doc_->selection_bounds();
      int h = hit_test_resize_handle(ev->position(), sb);
      if (h >= 0) {
        doc_->push_undo("Resize Selection");
        drag_ = DragAction::ResizeSelection;
        resize_handle_ = h;
        resize_orig_box_ = sb;
        drag_start_u_ = su;
        drag_start_v_ = sv;
        return;
      }
      // Inside selection bounds -> drag move (Shift+Drag clones!)
      double u0 = get_comp(sb.mins, axis_u()), u1 = get_comp(sb.maxs, axis_u());
      double v0 = get_comp(sb.mins, axis_v()), v1 = get_comp(sb.maxs, axis_v());
      if (wu >= u0 && wu <= u1 && wv >= v0 && wv <= v1) {
        if (ev->modifiers() & Qt::ShiftModifier) {
          doc_->duplicate_selection({0, 0, 0});
        } else {
          doc_->push_undo("Move Selection");
        }
        drag_ = DragAction::MoveSelection;
        last_snapped_u_ = su;
        last_snapped_v_ = sv;
        return;
      }
    }

    // Pick object under cursor
    double tol = 10.0 / zoom_;
    PickHit hit = doc_->pick_2d(wu, wv, axis_u(), axis_v(), tol);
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

void Viewport2D::mouseMoveEvent(QMouseEvent *ev) {
  if (!doc_) return;
  double wu = 0, wv = 0;
  screen_to_world(ev->position(), wu, wv);
  double su = doc_->snap(wu), sv = doc_->snap(wv);

  if (drag_ == DragAction::Pan) {
    QPoint d = ev->pos() - last_mouse_;
    pan_u_ -= d.x() / zoom_;
    pan_v_ += d.y() / zoom_;
    last_mouse_ = ev->pos();
    update();
    return;
  }

  if (drag_ == DragAction::MoveSelection) {
    double du = su - last_snapped_u_;
    double dv = sv - last_snapped_v_;
    if (std::abs(du) > 1e-6 || std::abs(dv) > 1e-6) {
      Vec3 delta{0, 0, 0};
      set_comp(delta, axis_u(), du);
      set_comp(delta, axis_v(), dv);
      doc_->translate_selection(delta, doc_->texture_lock);
      last_snapped_u_ = su;
      last_snapped_v_ = sv;
      emit documentChanged();
    }
    return;
  }

  if (drag_ == DragAction::ResizeSelection) {
    BBox cur = doc_->selection_bounds();
    BBox nb = cur;
    double du = su - drag_start_u_;
    double dv = sv - drag_start_v_;
    double u0 = get_comp(resize_orig_box_.mins, axis_u());
    double u1 = get_comp(resize_orig_box_.maxs, axis_u());
    double v0 = get_comp(resize_orig_box_.mins, axis_v());
    double v1 = get_comp(resize_orig_box_.maxs, axis_v());
    // 0:TL 1:T 2:TR 3:R 4:BR 5:B 6:BL 7:L
    if (resize_handle_ == 0 || resize_handle_ == 6 || resize_handle_ == 7) u0 = std::min(u1 - doc_->grid_size, u0 + du);
    if (resize_handle_ == 2 || resize_handle_ == 3 || resize_handle_ == 4) u1 = std::max(u0 + doc_->grid_size, u1 + du);
    if (resize_handle_ == 4 || resize_handle_ == 5 || resize_handle_ == 6) v0 = std::min(v1 - doc_->grid_size, v0 + dv);
    if (resize_handle_ == 0 || resize_handle_ == 1 || resize_handle_ == 2) v1 = std::max(v0 + doc_->grid_size, v1 + dv);
    set_comp(nb.mins, axis_u(), u0); set_comp(nb.maxs, axis_u(), u1);
    set_comp(nb.mins, axis_v(), v0); set_comp(nb.maxs, axis_v(), v1);
    if (cur.valid() && nb.valid()) {
      doc_->scale_selection(cur, nb);
      emit documentChanged();
    }
    return;
  }

  if (drag_ == DragAction::CreateBlock) {
    Vec3 mn = doc_->block_preview_box.mins;
    Vec3 mx = doc_->block_preview_box.maxs;
    set_comp(mn, axis_u(), std::min(drag_start_u_, su));
    set_comp(mx, axis_u(), std::max(drag_start_u_, su));
    set_comp(mn, axis_v(), std::min(drag_start_v_, sv));
    set_comp(mx, axis_v(), std::max(drag_start_v_, sv));
    doc_->block_preview_box = {mn, mx};
    emit documentChanged();
    return;
  }

  if (drag_ == DragAction::CreateClip) {
    Vec3 pt{0, 0, 0};
    set_comp(pt, axis_u(), su);
    set_comp(pt, axis_v(), sv);
    doc_->clip_p1 = pt;
    emit documentChanged();
    return;
  }

  // Cursor feedback for resize handles
  if (doc_->active_tool == ToolMode::Select && doc_->has_selection()) {
    int h = hit_test_resize_handle(ev->position(), doc_->selection_bounds());
    if (h == 1 || h == 5) setCursor(Qt::SizeVerCursor);
    else if (h == 3 || h == 7) setCursor(Qt::SizeHorCursor);
    else if (h == 0 || h == 4) setCursor(Qt::SizeFDiagCursor);
    else if (h == 2 || h == 6) setCursor(Qt::SizeBDiagCursor);
    else setCursor(Qt::ArrowCursor);
  }
}

void Viewport2D::mouseReleaseEvent(QMouseEvent *) {
  if (drag_ == DragAction::Pan) setCursor(Qt::ArrowCursor);
  drag_ = DragAction::None;
  resize_handle_ = -1;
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
      doc_->push_undo("Create Brush");
      doc_->clear_selection();
      int idx = doc_->create_box_brush(doc_->block_preview_box.mins, doc_->block_preview_box.maxs,
                                       doc_->current_material);
      if (idx >= 0) doc_->solids[static_cast<size_t>(idx)].selected = true;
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
  if (ev->key() == Qt::Key_Escape && doc_) {
    doc_->has_block_preview = false;
    doc_->has_clip_preview = false;
    emit documentChanged();
    return;
  }
  QWidget::keyPressEvent(ev);
}

void Viewport2D::keyReleaseEvent(QKeyEvent *ev) {
  if (ev->key() == Qt::Key_Space) {
    space_held_ = false;
    if (drag_ != DragAction::Pan) setCursor(Qt::ArrowCursor);
    return;
  }
  QWidget::keyReleaseEvent(ev);
}

}  // namespace hammer
