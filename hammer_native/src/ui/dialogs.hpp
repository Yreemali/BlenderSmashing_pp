#pragma once

#include "map/map_document.hpp"

#include <QComboBox>
#include <QCheckBox>
#include <QDialog>
#include <QDoubleSpinBox>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QProcess>
#include <QPushButton>
#include <QSpinBox>
#include <QTableWidget>
#include <functional>

namespace hammer {

// Alt+Enter: Smart FGD-Driven Object Properties (Class Info, Flags, Outputs I/O, Color/Model pickers!)
class ObjectPropertiesDialog : public QDialog {
  Q_OBJECT
 public:
  ObjectPropertiesDialog(MapDocument *doc, QWidget *parent = nullptr);
  void refresh();

 signals:
  void documentChanged();

 private:
  void apply_changes();
  void rebuild_fgd_flags_and_help();
  MapDocument *doc_ = nullptr;
  int target_entity_idx_ = -1;
  QComboBox *cls_combo_ = nullptr;
  QLabel *cls_help_ = nullptr;
  QTableWidget *kv_table_ = nullptr;
  QListWidget *flags_list_ = nullptr;
  QTableWidget *io_table_ = nullptr;
};

// Map -> Entity Report (filterable list of all entities with Go To & Delete!)
class EntityReportDialog : public QDialog {
  Q_OBJECT
 public:
  EntityReportDialog(MapDocument *doc, QWidget *parent = nullptr);

 signals:
  void focusEntityRequested(const source_core::Vec3 &pos);
  void documentChanged();

 private:
  void populate();
  MapDocument *doc_ = nullptr;
  QLineEdit *filter_edit_ = nullptr;
  QListWidget *list_ = nullptr;
  std::vector<int> row_to_ent_;
};

// Map -> Map Properties (worldspawn skyname, detailvbsp, etc.)
class MapPropertiesDialog : public QDialog {
  Q_OBJECT
 public:
  MapPropertiesDialog(MapDocument *doc, QWidget *parent = nullptr);

 signals:
  void documentChanged();

 private:
  MapDocument *doc_ = nullptr;
  QTableWidget *kv_table_ = nullptr;
};

// Alt+P: Check For Problems (powered by source_core::check_map_problems)
class CheckProblemsDialog : public QDialog {
  Q_OBJECT
 public:
  CheckProblemsDialog(MapDocument *doc, QWidget *parent = nullptr);

 private:
  MapDocument *doc_ = nullptr;
  QListWidget *list_ = nullptr;
  QPlainTextEdit *desc_ = nullptr;
  std::vector<source_core::MapProblem> problems_;
};

// F9: Valve Standard Run Map Dialog (Native C++20 vbsp/vvis/vrad + GMod launcher)
class RunMapDialog : public QDialog {
  Q_OBJECT
 public:
  RunMapDialog(MapDocument *doc, QWidget *parent = nullptr);

 private:
  void start_compile();
  void run_next_step();
  std::string find_compiler_bin(const char *name) const;

  MapDocument *doc_ = nullptr;
  QComboBox *bsp_mode_ = nullptr;
  QComboBox *vis_mode_ = nullptr;
  QComboBox *rad_mode_ = nullptr;
  QCheckBox *chk_hdr_ = nullptr;
  QCheckBox *chk_staticprop_ = nullptr;
  QCheckBox *chk_texshadows_ = nullptr;
  QCheckBox *chk_copy_gmod_ = nullptr;
  QCheckBox *chk_launch_gmod_ = nullptr;
  QPlainTextEdit *log_view_ = nullptr;

  struct Step {
    QString program;
    QStringList args;
  };
  std::vector<Step> steps_;
  size_t step_idx_ = 0;
  QProcess *proc_ = nullptr;
};

// Shift+A: Non-Modal Hammer++ Face Edit Sheet (Material UV + Displacement Sculpting!)
class FaceEditDialog : public QDialog {
  Q_OBJECT
 public:
  FaceEditDialog(MapDocument *doc, QWidget *parent = nullptr);
  void refresh_from_selection();

 signals:
  void documentChanged();
  void dialogClosed();

 protected:
  void closeEvent(QCloseEvent *ev) override;

 private:
  void apply_uv_fields();
  MapDocument *doc_ = nullptr;
  QLineEdit *mat_edit_ = nullptr;
  QDoubleSpinBox *scale_x_ = nullptr;
  QDoubleSpinBox *scale_y_ = nullptr;
  QDoubleSpinBox *shift_x_ = nullptr;
  QDoubleSpinBox *shift_y_ = nullptr;
  QDoubleSpinBox *rot_spin_ = nullptr;
  QSpinBox *lm_scale_ = nullptr;
  QSpinBox *smooth_grp_ = nullptr;

  // Displacement controls
  QComboBox *disp_power_ = nullptr;
  QPushButton *btn_paint_geo_ = nullptr;
  QPushButton *btn_paint_alpha_ = nullptr;
  QDoubleSpinBox *brush_rad_ = nullptr;
  QDoubleSpinBox *brush_str_ = nullptr;
};

// Ctrl+Shift+V: Paste Special (copies + move offset + rotation step)
class PasteSpecialDialog : public QDialog {
  Q_OBJECT
 public:
  PasteSpecialDialog(MapDocument *doc, QWidget *parent = nullptr);

 signals:
  void documentChanged();

 private:
  MapDocument *doc_ = nullptr;
  QSpinBox *copies_spin_ = nullptr;
  QLineEdit *mx_ = nullptr, *my_ = nullptr, *mz_ = nullptr;
  QLineEdit *rx_ = nullptr, *ry_ = nullptr, *rz_ = nullptr;
};

// Ctrl+M: Exact Transform Dialog (Move / Rotate / Scale by exact numbers)
class TransformDialog : public QDialog {
  Q_OBJECT
 public:
  TransformDialog(MapDocument *doc, QWidget *parent = nullptr);

 signals:
  void documentChanged();

 private:
  MapDocument *doc_ = nullptr;
  QComboBox *mode_combo_ = nullptr;
  QLineEdit *x_edit_ = nullptr;
  QLineEdit *y_edit_ = nullptr;
  QLineEdit *z_edit_ = nullptr;
};

// Ctrl+K: Modern Command Palette
class CommandPaletteDialog : public QDialog {
  Q_OBJECT
 public:
  struct Entry {
    QString label;
    QString shortcut;
    std::function<void()> action;
  };
  CommandPaletteDialog(const std::vector<Entry> &entries, QWidget *parent = nullptr);

 private:
  void filter_list(const QString &q);
  std::vector<Entry> entries_;
  std::vector<size_t> filtered_;
  QLineEdit *search_ = nullptr;
  QListWidget *list_ = nullptr;
};

}  // namespace hammer
