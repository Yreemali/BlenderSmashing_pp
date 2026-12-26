#pragma once

#include "map/map_document.hpp"

#include <QCheckBox>
#include <QDialog>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QOpenGLFunctions_3_3_Core>
#include <QOpenGLWidget>
#include <QTimer>
#include <string>
#include <vector>

namespace hammer {

// Visual Texture Browser (VPK + loose game dirs + Used Textures + lazy VTF 96x96 thumbnail grid!)
class TextureBrowserDialog : public QDialog {
  Q_OBJECT
 public:
  TextureBrowserDialog(MapDocument *doc, const std::string &initial_mat = "", QWidget *parent = nullptr);
  std::string selected_material() const { return selected_; }

 private:
  void populate_list();
  void load_next_thumb_batch();
  QIcon decode_material_icon(const std::string &mat);

  MapDocument *doc_ = nullptr;
  std::string selected_;
  std::vector<std::string> all_materials_;
  QLineEdit *filter_edit_ = nullptr;
  QCheckBox *chk_used_only_ = nullptr;
  QLabel *count_label_ = nullptr;
  QListWidget *grid_ = nullptr;
  QTimer *thumb_timer_ = nullptr;
  int next_thumb_row_ = 0;
};

// Interactive OpenGL 3.3 Core rotating 3D .MDL preview viewport
class ModelPreviewWidget : public QOpenGLWidget, protected QOpenGLFunctions_3_3_Core {
  Q_OBJECT
 public:
  explicit ModelPreviewWidget(MapDocument *doc, QWidget *parent = nullptr);
  ~ModelPreviewWidget() override;

  bool load_model(const std::string &mdl_path, QString &out_info);
  void set_auto_rotate(bool on) { auto_rotate_ = on; }

 protected:
  void initializeGL() override;
  void resizeGL(int w, int h) override;
  void paintGL() override;
  void mousePressEvent(QMouseEvent *ev) override;
  void mouseMoveEvent(QMouseEvent *ev) override;
  void wheelEvent(QWheelEvent *ev) override;

 private:
  struct Batch {
    GLuint tex = 0;
    uint32_t first = 0;
    uint32_t count = 0;
  };
  void clear_model_gl();

  MapDocument *doc_ = nullptr;
  GLuint prog_ = 0;
  GLuint vao_ = 0, vbo_ = 0;
  std::vector<Batch> batches_;
  std::vector<GLuint> owned_textures_;
  source_core::Vec3 center_{0, 0, 0};
  double radius_ = 64.0;
  double yaw_deg_ = 35.0;
  double pitch_deg_ = 18.0;
  double dist_scale_ = 2.6;
  bool auto_rotate_ = true;
  QPoint last_mouse_{};
  QTimer *spin_timer_ = nullptr;
};

// 3D Model Browser (searchable VPK .MDL list + live rotating OpenGL 3D preview!)
class ModelBrowserDialog : public QDialog {
  Q_OBJECT
 public:
  ModelBrowserDialog(MapDocument *doc, const std::string &initial_mdl = "", QWidget *parent = nullptr);
  std::string selected_model() const { return selected_; }

 private:
  void filter_models();

  MapDocument *doc_ = nullptr;
  std::string selected_;
  std::vector<std::string> all_models_;
  QLineEdit *filter_edit_ = nullptr;
  QListWidget *list_ = nullptr;
  QLabel *info_label_ = nullptr;
  ModelPreviewWidget *preview_ = nullptr;
};

}  // namespace hammer
