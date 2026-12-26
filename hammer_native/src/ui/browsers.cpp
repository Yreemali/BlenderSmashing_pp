#include "ui/browsers.hpp"

#include <QDialogButtonBox>
#include <QHBoxLayout>
#include <QImage>
#include <QMouseEvent>
#include <QPixmap>
#include <QPushButton>
#include <QSplitter>
#include <QVBoxLayout>
#include <QWheelEvent>
#include <algorithm>
#include <cmath>
#include <set>
#include <unordered_map>

using namespace source_core;

namespace hammer {

namespace {

constexpr double kDeg2Rad = 3.14159265358979323846 / 180.0;

std::string lower_s(std::string s) {
  std::transform(s.begin(), s.end(), s.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  std::replace(s.begin(), s.end(), '\\', '/');
  return s;
}

// Persistent session cache so reopening Texture/Model Browser is instantaneous!
std::vector<std::string> &cached_material_index(const MapDocument &doc) {
  static std::vector<std::string> cache;
  if (cache.empty()) {
    auto raw = doc.assets.list_files("materials", ".vmt");
    cache.reserve(raw.size());
    for (auto &f : raw) {
      if (f.rfind("materials/", 0) == 0) f = f.substr(10);
      if (f.size() > 4 && f.substr(f.size() - 4) == ".vmt") f.resize(f.size() - 4);
      // Skip internal skybox/vgui/models-only textures from cluttering top unless searched
      if (f.rfind("vgui/", 0) == 0 || f.rfind("hud/", 0) == 0 || f.rfind("console/", 0) == 0) continue;
      cache.push_back(std::move(f));
    }
  }
  return cache;
}

std::vector<std::string> &cached_model_index(const MapDocument &doc) {
  static std::vector<std::string> cache;
  if (cache.empty()) {
    cache = doc.assets.list_files("models", ".mdl");
  }
  return cache;
}

std::unordered_map<std::string, QIcon> &cached_tex_icons() {
  static std::unordered_map<std::string, QIcon> icons;
  return icons;
}

const char *kMdlVS = R"GLSL(
#version 330 core
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec3 aNorm;
layout(location = 2) in vec2 aUV;
uniform mat4 uMVP;
out vec3 vNorm;
out vec2 vUV;
void main() {
  vNorm = aNorm;
  vUV = aUV;
  gl_Position = uMVP * vec4(aPos, 1.0);
}
)GLSL";

const char *kMdlFS = R"GLSL(
#version 330 core
in vec3 vNorm;
in vec2 vUV;
uniform sampler2D uTex;
out vec4 FragColor;
void main() {
  vec3 N = normalize(vNorm);
  float l1 = max(dot(N, normalize(vec3(0.5, 0.4, 0.8))), 0.0);
  float l2 = max(dot(N, normalize(vec3(-0.6, -0.5, 0.3))), 0.0);
  vec3 lit = vec3(0.28, 0.31, 0.36) + vec3(0.95, 0.92, 0.86) * l1 * 0.85 + vec3(0.45, 0.55, 0.72) * l2 * 0.4;
  vec4 t = texture(uTex, vUV);
  FragColor = vec4(t.rgb * lit, 1.0);
}
)GLSL";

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

// =========================================================================
// TextureBrowserDialog
// =========================================================================
TextureBrowserDialog::TextureBrowserDialog(MapDocument *doc, const std::string &initial_mat,
                                           QWidget *parent)
    : QDialog(parent), doc_(doc), selected_(initial_mat) {
  setWindowTitle("Браузер текстур / Texture Browser (VPK + Game Assets)");
  resize(920, 660);

  auto *root = new QVBoxLayout(this);
  auto *top = new QHBoxLayout();
  filter_edit_ = new QLineEdit();
  filter_edit_->setPlaceholderText("Фильтр (например: brick, concrete, snow, metal, wood, tools/)...");
  chk_used_only_ = new QCheckBox("Только используемые на карте");
  count_label_ = new QLabel();
  top->addWidget(new QLabel("Filter:"));
  top->addWidget(filter_edit_, 1);
  top->addWidget(chk_used_only_);
  top->addWidget(count_label_);
  root->addLayout(top);

  grid_ = new QListWidget();
  grid_->setViewMode(QListView::IconMode);
  grid_->setIconSize(QSize(96, 96));
  grid_->setGridSize(QSize(124, 134));
  grid_->setResizeMode(QListView::Adjust);
  grid_->setMovement(QListView::Static);
  grid_->setUniformItemSizes(true);
  grid_->setWordWrap(true);
  root->addWidget(grid_, 1);

  auto *btns = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
  root->addWidget(btns);

  if (doc_) all_materials_ = cached_material_index(*doc_);

  thumb_timer_ = new QTimer(this);
  thumb_timer_->setInterval(12);
  connect(thumb_timer_, &QTimer::timeout, this, &TextureBrowserDialog::load_next_thumb_batch);

  connect(filter_edit_, &QLineEdit::textChanged, this, &TextureBrowserDialog::populate_list);
  connect(chk_used_only_, &QCheckBox::toggled, this, &TextureBrowserDialog::populate_list);
  connect(grid_, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem *it) {
    if (it) { selected_ = it->data(Qt::UserRole).toString().toStdString(); accept(); }
  });
  connect(btns, &QDialogButtonBox::accepted, this, [this]() {
    if (auto *it = grid_->currentItem()) {
      selected_ = it->data(Qt::UserRole).toString().toStdString();
    }
    accept();
  });
  connect(btns, &QDialogButtonBox::rejected, this, &QDialog::reject);

  populate_list();
}

void TextureBrowserDialog::populate_list() {
  thumb_timer_->stop();
  grid_->clear();
  next_thumb_row_ = 0;

  std::vector<std::string> source_list;
  if (chk_used_only_->isChecked() && doc_) {
    std::set<std::string> used;
    for (const auto &s : doc_->solids) {
      for (const auto &sd : s.brush.sides) used.insert(lower_s(sd.material));
    }
    source_list.assign(used.begin(), used.end());
  } else {
    source_list = all_materials_;
  }

  std::string q = lower_s(filter_edit_->text().trimmed().toStdString());
  std::vector<std::string> tokens;
  {
    std::istringstream iss(q);
    std::string tok;
    while (iss >> tok) tokens.push_back(tok);
  }

  QPixmap ph(96, 96);
  ph.fill(QColor(34, 38, 46));
  QIcon placeholder(ph);

  size_t total_matches = 0;
  constexpr size_t kMaxShown = 180;
  auto &icon_cache = cached_tex_icons();

  for (const auto &mat : source_list) {
    bool ok = true;
    for (const auto &tok : tokens) {
      if (mat.find(tok) == std::string::npos) { ok = false; break; }
    }
    if (!ok) continue;
    ++total_matches;
    if (grid_->count() >= static_cast<int>(kMaxShown)) continue;

    auto slash = mat.rfind('/');
    QString short_lbl = QString::fromStdString(slash == std::string::npos ? mat : mat.substr(slash + 1));
    auto it = icon_cache.find(mat);
    auto *item = new QListWidgetItem(it != icon_cache.end() ? it->second : placeholder, short_lbl);
    item->setToolTip(QString::fromStdString(mat));
    item->setData(Qt::UserRole, QString::fromStdString(mat));
    item->setData(Qt::UserRole + 1, it != icon_cache.end());
    grid_->addItem(item);
  }

  count_label_->setText(QString("%1 / %2").arg(grid_->count()).arg(total_matches));
  thumb_timer_->start();
}

QIcon TextureBrowserDialog::decode_material_icon(const std::string &mat) {
  auto &cache = cached_tex_icons();
  auto it = cache.find(mat);
  if (it != cache.end()) return it->second;

  QImage img;
  if (doc_) {
    VmtMaterial vmt;
    VtfImage vtf;
    if (doc_->assets.load_vmt(mat, vmt)) {
      std::string bt = !vmt.basetexture.empty() ? vmt.basetexture : vmt.tooltexture;
      if (!bt.empty() && doc_->assets.load_vtf(bt, vtf) && vtf.width > 0 && vtf.height > 0 &&
          vtf.rgba.size() >= static_cast<size_t>(vtf.width) * vtf.height * 4) {
        img = QImage(vtf.rgba.data(), static_cast<int>(vtf.width), static_cast<int>(vtf.height),
                     QImage::Format_RGBA8888)
                  .scaled(96, 96, Qt::KeepAspectRatio, Qt::SmoothTransformation)
                  .copy();
      }
    }
  }
  if (img.isNull()) {
    img = QImage(96, 96, QImage::Format_RGBA8888);
    uint32_t h = 2166136261u;
    for (char ch : mat) h = (h ^ static_cast<uint8_t>(ch)) * 16777619u;
    img.fill(QColor(80 + (h & 0x5F), 80 + ((h >> 8) & 0x5F), 80 + ((h >> 16) & 0x5F)));
  }
  QIcon ic(QPixmap::fromImage(img));
  cache[mat] = ic;
  return ic;
}

void TextureBrowserDialog::load_next_thumb_batch() {
  int loaded = 0;
  while (next_thumb_row_ < grid_->count() && loaded < 8) {
    auto *item = grid_->item(next_thumb_row_++);
    if (!item || item->data(Qt::UserRole + 1).toBool()) continue;
    std::string mat = item->data(Qt::UserRole).toString().toStdString();
    item->setIcon(decode_material_icon(mat));
    item->setData(Qt::UserRole + 1, true);
    ++loaded;
  }
  if (next_thumb_row_ >= grid_->count()) thumb_timer_->stop();
}

// =========================================================================
// ModelPreviewWidget (Interactive 3D OpenGL .MDL Viewer)
// =========================================================================
ModelPreviewWidget::ModelPreviewWidget(MapDocument *doc, QWidget *parent)
    : QOpenGLWidget(parent), doc_(doc) {
  spin_timer_ = new QTimer(this);
  spin_timer_->setInterval(20);
  connect(spin_timer_, &QTimer::timeout, this, [this]() {
    if (auto_rotate_ && !batches_.empty()) {
      yaw_deg_ = std::fmod(yaw_deg_ + 0.8, 360.0);
      update();
    }
  });
  spin_timer_->start();
}

ModelPreviewWidget::~ModelPreviewWidget() {
  makeCurrent();
  clear_model_gl();
  if (vbo_) glDeleteBuffers(1, &vbo_);
  if (vao_) glDeleteVertexArrays(1, &vao_);
  if (prog_) glDeleteProgram(prog_);
  doneCurrent();
}

void ModelPreviewWidget::initializeGL() {
  initializeOpenGLFunctions();
  auto comp = [&](GLenum t, const char *s) {
    GLuint sh = glCreateShader(t);
    glShaderSource(sh, 1, &s, nullptr);
    glCompileShader(sh);
    return sh;
  };
  GLuint vs = comp(GL_VERTEX_SHADER, kMdlVS);
  GLuint fs = comp(GL_FRAGMENT_SHADER, kMdlFS);
  prog_ = glCreateProgram();
  glAttachShader(prog_, vs);
  glAttachShader(prog_, fs);
  glLinkProgram(prog_);
  glDeleteShader(vs);
  glDeleteShader(fs);

  glGenVertexArrays(1, &vao_);
  glGenBuffers(1, &vbo_);
  glBindVertexArray(vao_);
  glBindBuffer(GL_ARRAY_BUFFER, vbo_);
  glEnableVertexAttribArray(0);
  glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 8 * sizeof(float), reinterpret_cast<void *>(0));
  glEnableVertexAttribArray(1);
  glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, 8 * sizeof(float), reinterpret_cast<void *>(12));
  glEnableVertexAttribArray(2);
  glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, 8 * sizeof(float), reinterpret_cast<void *>(24));
  glBindVertexArray(0);
  glClearColor(0.11f, 0.13f, 0.16f, 1.0f);
}

void ModelPreviewWidget::resizeGL(int w, int h) {
  glViewport(0, 0, std::max(1, w), std::max(1, h));
}

void ModelPreviewWidget::clear_model_gl() {
  for (GLuint t : owned_textures_) if (t) glDeleteTextures(1, &t);
  owned_textures_.clear();
  batches_.clear();
}

bool ModelPreviewWidget::load_model(const std::string &mdl_path, QString &out_info) {
  if (!doc_) return false;
  MdlModel mdl;
  if (!doc_->assets.load_mdl(mdl_path, mdl) || mdl.vertices.empty() || mdl.indices.empty()) {
    out_info = "Не удалось загрузить .mdl (нет .vvd/.dx90.vtx или битая модель)";
    return false;
  }

  makeCurrent();
  clear_model_gl();

  BBox bb;
  for (const auto &v : mdl.vertices) bb.expand(v.pos);
  center_ = bb.valid() ? bb.center() : Vec3{0, 0, 0};
  Vec3 sz = bb.valid() ? bb.size() : Vec3{64, 64, 64};
  radius_ = std::max(16.0, sz.length() * 0.5);
  dist_scale_ = 2.4;

  auto upload_tex = [&](const std::string &mat) -> GLuint {
    VmtMaterial vmt;
    VtfImage vtf;
    bool ok = false;
    if (!mat.empty() && doc_->assets.load_vmt(mat, vmt)) {
      std::string bt = !vmt.basetexture.empty() ? vmt.basetexture : vmt.tooltexture;
      if (!bt.empty() && doc_->assets.load_vtf(bt, vtf) && vtf.width > 0 && vtf.height > 0 &&
          vtf.rgba.size() >= static_cast<size_t>(vtf.width) * vtf.height * 4) {
        ok = true;
      }
    }
    GLuint tex = 0;
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    if (ok) {
      glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, static_cast<GLsizei>(vtf.width),
                   static_cast<GLsizei>(vtf.height), 0, GL_RGBA, GL_UNSIGNED_BYTE, vtf.rgba.data());
    } else {
      uint8_t fallback[4 * 4] = {
          190, 195, 205, 255, 175, 180, 190, 255,
          175, 180, 190, 255, 190, 195, 205, 255,
      };
      glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 2, 2, 0, GL_RGBA, GL_UNSIGNED_BYTE, fallback);
    }
    glGenerateMipmap(GL_TEXTURE_2D);
    owned_textures_.push_back(tex);
    return tex;
  };

  std::unordered_map<int32_t, std::vector<float>> by_mid;
  size_t ntris = mdl.indices.size() / 3;
  for (size_t t = 0; t < ntris; ++t) {
    int32_t mid = (t < mdl.face_materials.size()) ? mdl.face_materials[t] : 0;
    auto &buf = by_mid[mid];
    for (int vi = 0; vi < 3; ++vi) {
      uint32_t idx = mdl.indices[t * 3 + static_cast<size_t>(vi)];
      if (idx >= mdl.vertices.size()) continue;
      const auto &mv = mdl.vertices[idx];
      buf.push_back(static_cast<float>(mv.pos.x));
      buf.push_back(static_cast<float>(mv.pos.y));
      buf.push_back(static_cast<float>(mv.pos.z));
      buf.push_back(static_cast<float>(mv.normal.x));
      buf.push_back(static_cast<float>(mv.normal.y));
      buf.push_back(static_cast<float>(mv.normal.z));
      buf.push_back(static_cast<float>(mv.uv.x));
      buf.push_back(static_cast<float>(mv.uv.y));
    }
  }

  std::vector<float> flat;
  for (auto &[mid, vec] : by_mid) {
    std::string mat = (mid >= 0 && static_cast<size_t>(mid) < mdl.materials.size())
                          ? mdl.materials[static_cast<size_t>(mid)]
                          : "";
    Batch b{};
    b.tex = upload_tex(mat);
    b.first = static_cast<uint32_t>(flat.size() / 8);
    b.count = static_cast<uint32_t>(vec.size() / 8);
    flat.insert(flat.end(), vec.begin(), vec.end());
    batches_.push_back(b);
  }

  glBindBuffer(GL_ARRAY_BUFFER, vbo_);
  glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(flat.size() * sizeof(float)),
               flat.empty() ? nullptr : flat.data(), GL_STATIC_DRAW);
  doneCurrent();

  out_info = QString("Verts: %1 | Tris: %2 | Materials: %3 | Size: %4 x %5 x %6 HU")
                 .arg(mdl.vertices.size())
                 .arg(ntris)
                 .arg(mdl.materials.size())
                 .arg(std::round(sz.x))
                 .arg(std::round(sz.y))
                 .arg(std::round(sz.z));
  update();
  return true;
}

void ModelPreviewWidget::paintGL() {
  glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
  if (!prog_ || batches_.empty()) return;

  glEnable(GL_DEPTH_TEST);
  double dist = radius_ * dist_scale_;
  double yr = yaw_deg_ * kDeg2Rad, pr = pitch_deg_ * kDeg2Rad;
  Vec3 eye{center_.x + dist * std::cos(pr) * std::cos(yr),
           center_.y + dist * std::cos(pr) * std::sin(yr),
           center_.z + dist * std::sin(pr)};
  Vec3 fwd = (center_ - eye).normalized();
  Vec3 right = fwd.cross({0, 0, 1}).normalized();
  Vec3 up = right.cross(fwd).normalized();

  float aspect = static_cast<float>(std::max(1, width())) / static_cast<float>(std::max(1, height()));
  float f = 1.0f / std::tan(static_cast<float>(45.0 * kDeg2Rad * 0.5));
  float zn = std::max(0.5f, static_cast<float>(dist * 0.02));
  float zf = static_cast<float>(dist * 10.0);
  float proj[16] = {};
  proj[0] = f / aspect; proj[5] = f;
  proj[10] = (zf + zn) / (zn - zf); proj[11] = -1.0f;
  proj[14] = (2.0f * zf * zn) / (zn - zf);

  Vec3 b = fwd * -1.0;
  float view[16] = {
      static_cast<float>(right.x), static_cast<float>(up.x), static_cast<float>(b.x), 0,
      static_cast<float>(right.y), static_cast<float>(up.y), static_cast<float>(b.y), 0,
      static_cast<float>(right.z), static_cast<float>(up.z), static_cast<float>(b.z), 0,
      static_cast<float>(-right.dot(eye)), static_cast<float>(-up.dot(eye)),
      static_cast<float>(-b.dot(eye)), 1,
  };
  float mvp[16];
  mat4_mul(proj, view, mvp);

  glUseProgram(prog_);
  glUniformMatrix4fv(glGetUniformLocation(prog_, "uMVP"), 1, GL_FALSE, mvp);
  glActiveTexture(GL_TEXTURE0);
  glUniform1i(glGetUniformLocation(prog_, "uTex"), 0);
  glBindVertexArray(vao_);
  for (const auto &bt : batches_) {
    glBindTexture(GL_TEXTURE_2D, bt.tex);
    glDrawArrays(GL_TRIANGLES, static_cast<GLint>(bt.first), static_cast<GLsizei>(bt.count));
  }
  glBindVertexArray(0);
}

void ModelPreviewWidget::mousePressEvent(QMouseEvent *ev) {
  last_mouse_ = ev->pos();
  auto_rotate_ = false;
}

void ModelPreviewWidget::mouseMoveEvent(QMouseEvent *ev) {
  QPoint d = ev->pos() - last_mouse_;
  last_mouse_ = ev->pos();
  yaw_deg_ -= d.x() * 0.6;
  pitch_deg_ = std::clamp(pitch_deg_ + d.y() * 0.5, -85.0, 85.0);
  update();
}

void ModelPreviewWidget::wheelEvent(QWheelEvent *ev) {
  dist_scale_ = std::clamp(dist_scale_ * (ev->angleDelta().y() > 0 ? 0.88 : 1.14), 0.7, 8.0);
  update();
}

// =========================================================================
// ModelBrowserDialog
// =========================================================================
ModelBrowserDialog::ModelBrowserDialog(MapDocument *doc, const std::string &initial_mdl,
                                       QWidget *parent)
    : QDialog(parent), doc_(doc), selected_(initial_mdl) {
  setWindowTitle("3D Model Browser (.MDL — VPK + Game Assets)");
  resize(960, 620);

  auto *root = new QVBoxLayout(this);
  auto *split = new QSplitter(Qt::Horizontal);

  // Left: Searchable .mdl list
  auto *left = new QWidget();
  auto *ll = new QVBoxLayout(left);
  filter_edit_ = new QLineEdit();
  filter_edit_->setPlaceholderText("Поиск .mdl (например: tree, lamp, bench, crate, door)...");
  list_ = new QListWidget();
  ll->addWidget(filter_edit_);
  ll->addWidget(list_, 1);
  split->addWidget(left);

  // Right: Live rotating 3D OpenGL preview
  auto *right = new QWidget();
  auto *rl = new QVBoxLayout(right);
  preview_ = new ModelPreviewWidget(doc_);
  preview_->setMinimumSize(380, 380);
  info_label_ = new QLabel("Выберите .mdl модель слева (ЛКМ вращать, колёсико зум)");
  auto *chk_spin = new QCheckBox("Автовращение");
  chk_spin->setChecked(true);
  connect(chk_spin, &QCheckBox::toggled, preview_, &ModelPreviewWidget::set_auto_rotate);
  rl->addWidget(preview_, 1);
  rl->addWidget(info_label_);
  rl->addWidget(chk_spin);
  split->addWidget(right);
  split->setSizes({420, 520});
  root->addWidget(split, 1);

  auto *btns = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
  root->addWidget(btns);

  if (doc_) all_models_ = cached_model_index(*doc_);

  connect(filter_edit_, &QLineEdit::textChanged, this, &ModelBrowserDialog::filter_models);
  connect(list_, &QListWidget::currentTextChanged, this, [this](const QString &t) {
    if (t.isEmpty()) return;
    selected_ = t.toStdString();
    QString info;
    preview_->load_model(selected_, info);
    info_label_->setText(info);
  });
  connect(list_, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem *it) {
    if (it) { selected_ = it->text().toStdString(); accept(); }
  });
  connect(btns, &QDialogButtonBox::accepted, this, &QDialog::accept);
  connect(btns, &QDialogButtonBox::rejected, this, &QDialog::reject);

  filter_models();
}

void ModelBrowserDialog::filter_models() {
  list_->clear();
  std::string q = lower_s(filter_edit_->text().trimmed().toStdString());
  std::vector<std::string> tokens;
  {
    std::istringstream iss(q);
    std::string tok;
    while (iss >> tok) tokens.push_back(tok);
  }
  int shown = 0;
  for (const auto &m : all_models_) {
    bool ok = true;
    for (const auto &tok : tokens) {
      if (m.find(tok) == std::string::npos) { ok = false; break; }
    }
    if (!ok) continue;
    list_->addItem(QString::fromStdString(m));
    if (++shown >= 350) break;
  }
}

}  // namespace hammer
