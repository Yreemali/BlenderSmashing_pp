#pragma once

#include "map/map_document.hpp"

#include <QComboBox>
#include <QCheckBox>
#include <QDialog>
#include <QLineEdit>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QProcess>
#include <QTableWidget>
#include <functional>

namespace hammer {

// Alt+Enter: Object Properties (Class, KeyValues, Outputs I/O, VisGroup)
class ObjectPropertiesDialog : public QDialog {
  Q_OBJECT
 public:
  ObjectPropertiesDialog(MapDocument *doc, QWidget *parent = nullptr);
  void refresh();

 signals:
  void documentChanged();

 private:
  void apply_changes();
  MapDocument *doc_ = nullptr;
  int target_entity_idx_ = -1;
  QLineEdit *cls_edit_ = nullptr;
  QTableWidget *kv_table_ = nullptr;
  QTableWidget *io_table_ = nullptr;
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
