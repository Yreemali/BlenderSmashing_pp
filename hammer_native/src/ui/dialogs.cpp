#include "ui/dialogs.hpp"

#include <QApplication>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QTabWidget>
#include <QVBoxLayout>
#include <cstdlib>
#include <filesystem>

namespace hammer {

// ---- ObjectPropertiesDialog (Alt+Enter) ----
ObjectPropertiesDialog::ObjectPropertiesDialog(MapDocument *doc, QWidget *parent)
    : QDialog(parent), doc_(doc) {
  setWindowTitle("Свойства объекта / Object Properties (Alt+Enter)");
  resize(520, 440);

  auto *root = new QVBoxLayout(this);
  auto *top = new QHBoxLayout();
  top->addWidget(new QLabel("Class:"));
  cls_edit_ = new QLineEdit();
  top->addWidget(cls_edit_);
  root->addLayout(top);

  auto *tabs = new QTabWidget();
  // KeyValues tab
  auto *kv_page = new QWidget();
  auto *kv_lay = new QVBoxLayout(kv_page);
  kv_table_ = new QTableWidget(0, 2);
  kv_table_->setHorizontalHeaderLabels({"Key", "Value"});
  kv_table_->horizontalHeader()->setStretchLastSection(true);
  kv_lay->addWidget(kv_table_);
  auto *kv_btns = new QHBoxLayout();
  auto *btn_add_kv = new QPushButton("+ Add Key");
  auto *btn_del_kv = new QPushButton("- Delete Key");
  kv_btns->addWidget(btn_add_kv);
  kv_btns->addWidget(btn_del_kv);
  kv_btns->addStretch();
  kv_lay->addLayout(kv_btns);
  connect(btn_add_kv, &QPushButton::clicked, this, [this]() {
    int r = kv_table_->rowCount();
    kv_table_->insertRow(r);
    kv_table_->setItem(r, 0, new QTableWidgetItem("key"));
    kv_table_->setItem(r, 1, new QTableWidgetItem("value"));
  });
  connect(btn_del_kv, &QPushButton::clicked, this, [this]() {
    int r = kv_table_->currentRow();
    if (r >= 0) kv_table_->removeRow(r);
  });
  tabs->addTab(kv_page, "Class Info / KeyValues");

  // Outputs I/O tab
  auto *io_page = new QWidget();
  auto *io_lay = new QVBoxLayout(io_page);
  io_table_ = new QTableWidget(0, 2);
  io_table_->setHorizontalHeaderLabels({"Output", "Target,Input,Param,Delay,Once"});
  io_table_->horizontalHeader()->setStretchLastSection(true);
  io_lay->addWidget(io_table_);
  auto *btn_add_io = new QPushButton("+ Add Output");
  io_lay->addWidget(btn_add_io);
  connect(btn_add_io, &QPushButton::clicked, this, [this]() {
    int r = io_table_->rowCount();
    io_table_->insertRow(r);
    io_table_->setItem(r, 0, new QTableWidgetItem("OnPressed"));
    io_table_->setItem(r, 1, new QTableWidgetItem("target,Trigger,,0,-1"));
  });
  tabs->addTab(io_page, "Outputs (I/O)");
  root->addWidget(tabs);

  auto *btns = new QDialogButtonBox(QDialogButtonBox::Apply | QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
  connect(btns->button(QDialogButtonBox::Apply), &QPushButton::clicked, this, &ObjectPropertiesDialog::apply_changes);
  connect(btns, &QDialogButtonBox::accepted, this, [this]() { apply_changes(); accept(); });
  connect(btns, &QDialogButtonBox::rejected, this, &QDialog::reject);
  root->addWidget(btns);

  refresh();
}

void ObjectPropertiesDialog::refresh() {
  target_entity_idx_ = -1;
  kv_table_->setRowCount(0);
  io_table_->setRowCount(0);
  if (!doc_) return;

  // Find selected point entity or owner entity of selected brush
  for (size_t i = 0; i < doc_->entities.size(); ++i) {
    if (!doc_->entities[i].is_brush_entity && doc_->entities[i].selected) {
      target_entity_idx_ = static_cast<int>(i);
      break;
    }
  }
  if (target_entity_idx_ < 0) {
    for (const auto &s : doc_->solids) {
      if (s.selected && s.owner_entity_id > 0) {
        for (size_t i = 0; i < doc_->entities.size(); ++i) {
          if (doc_->entities[i].id == s.owner_entity_id) {
            target_entity_idx_ = static_cast<int>(i);
            break;
          }
        }
        break;
      }
    }
  }

  if (target_entity_idx_ < 0) {
    cls_edit_->setText("worldspawn (World Brush)");
    cls_edit_->setEnabled(false);
    return;
  }
  cls_edit_->setEnabled(true);
  const auto &e = doc_->entities[static_cast<size_t>(target_entity_idx_)];
  cls_edit_->setText(QString::fromStdString(e.classname));
  for (const auto &[k, v] : e.properties) {
    int r = kv_table_->rowCount();
    kv_table_->insertRow(r);
    kv_table_->setItem(r, 0, new QTableWidgetItem(QString::fromStdString(k)));
    kv_table_->setItem(r, 1, new QTableWidgetItem(QString::fromStdString(v)));
  }
  for (const auto &[k, v] : e.connections) {
    int r = io_table_->rowCount();
    io_table_->insertRow(r);
    io_table_->setItem(r, 0, new QTableWidgetItem(QString::fromStdString(k)));
    io_table_->setItem(r, 1, new QTableWidgetItem(QString::fromStdString(v)));
  }
}

void ObjectPropertiesDialog::apply_changes() {
  if (!doc_ || target_entity_idx_ < 0) return;
  doc_->push_undo("Edit Entity Properties");
  auto &e = doc_->entities[static_cast<size_t>(target_entity_idx_)];
  e.properties.clear();
  for (int r = 0; r < kv_table_->rowCount(); ++r) {
    auto *ki = kv_table_->item(r, 0);
    auto *vi = kv_table_->item(r, 1);
    if (!ki || !vi) continue;
    std::string k = ki->text().toStdString();
    std::string v = vi->text().toStdString();
    if (!k.empty()) e.set_prop(k, v);
  }
  e.set_prop("classname", cls_edit_->text().toStdString());
  e.connections.clear();
  for (int r = 0; r < io_table_->rowCount(); ++r) {
    auto *ki = io_table_->item(r, 0);
    auto *vi = io_table_->item(r, 1);
    if (ki && vi && !ki->text().isEmpty()) {
      e.connections.emplace_back(ki->text().toStdString(), vi->text().toStdString());
    }
  }
  doc_->mark_geometry_dirty();
  emit documentChanged();
}

// ---- CheckProblemsDialog (Alt+P) ----
CheckProblemsDialog::CheckProblemsDialog(MapDocument *doc, QWidget *parent)
    : QDialog(parent), doc_(doc) {
  setWindowTitle("Проверка карты / Check For Problems (Alt+P)");
  resize(540, 380);
  auto *lay = new QVBoxLayout(this);
  list_ = new QListWidget();
  desc_ = new QPlainTextEdit();
  desc_->setReadOnly(true);
  desc_->setMaximumHeight(110);
  lay->addWidget(new QLabel("Найденные проблемы (Valve Check For Problems):"));
  lay->addWidget(list_);
  lay->addWidget(desc_);

  if (doc_) {
    problems_ = doc_->check_problems();
    if (problems_.empty()) {
      list_->addItem("✓ Ошибок не найдено (0 problems)");
    } else {
      for (const auto &pr : problems_) {
        list_->addItem(QString("[%1] %2 (id=%3)")
                           .arg(pr.can_fix ? "FIXABLE" : "ISSUE")
                           .arg(QString::fromStdString(pr.description))
                           .arg(pr.object_id));
      }
    }
  }
  connect(list_, &QListWidget::currentRowChanged, this, [this](int row) {
    if (row >= 0 && static_cast<size_t>(row) < problems_.size()) {
      desc_->setPlainText(QString::fromStdString(problems_[static_cast<size_t>(row)].description));
    }
  });
  auto *btns = new QDialogButtonBox(QDialogButtonBox::Close);
  connect(btns, &QDialogButtonBox::rejected, this, &QDialog::reject);
  lay->addWidget(btns);
}

// ---- RunMapDialog (F9) ----
RunMapDialog::RunMapDialog(MapDocument *doc, QWidget *parent)
    : QDialog(parent), doc_(doc) {
  setWindowTitle("Компиляция карты / Run Map (F9) — Native C++20 BSP v20");
  resize(680, 520);

  auto *lay = new QVBoxLayout(this);
  auto *form = new QFormLayout();
  bsp_mode_ = new QComboBox();
  bsp_mode_->addItems({"Normal", "Only entities (-onlyents)", "No"});
  vis_mode_ = new QComboBox();
  vis_mode_->addItems({"Normal (3D PortalFlow)", "Fast (-fast)", "No"});
  rad_mode_ = new QComboBox();
  rad_mode_->addItems({"Normal (4-basis RNM)", "Final (-final)", "Fast (-fast)", "No"});
  form->addRow("Run BSP (vbsp):", bsp_mode_);
  form->addRow("Run VIS (vvis):", vis_mode_);
  form->addRow("Run RAD (vrad):", rad_mode_);
  lay->addLayout(form);

  auto *flags_row = new QHBoxLayout();
  chk_hdr_ = new QCheckBox("HDR (-both)");
  chk_staticprop_ = new QCheckBox("-staticproplighting");
  chk_staticprop_->setChecked(true);
  chk_texshadows_ = new QCheckBox("-textureshadows");
  chk_texshadows_->setChecked(true);
  flags_row->addWidget(chk_hdr_);
  flags_row->addWidget(chk_staticprop_);
  flags_row->addWidget(chk_texshadows_);
  lay->addLayout(flags_row);

  auto *post_row = new QHBoxLayout();
  chk_copy_gmod_ = new QCheckBox("Копировать .bsp в garrysmod/maps");
  chk_copy_gmod_->setChecked(true);
  chk_launch_gmod_ = new QCheckBox("Запустить Garry's Mod после компиляции");
  post_row->addWidget(chk_copy_gmod_);
  post_row->addWidget(chk_launch_gmod_);
  lay->addLayout(post_row);

  log_view_ = new QPlainTextEdit();
  log_view_->setReadOnly(true);
  log_view_->setStyleSheet("QPlainTextEdit { background: #101216; color: #d8dee9; font-family: monospace; }");
  lay->addWidget(log_view_);

  auto *btn_row = new QHBoxLayout();
  auto *btn_run = new QPushButton("▶ Скомпилировать (Run)");
  auto *btn_close = new QPushButton("Закрыть");
  btn_row->addStretch();
  btn_row->addWidget(btn_run);
  btn_row->addWidget(btn_close);
  lay->addLayout(btn_row);

  connect(btn_run, &QPushButton::clicked, this, &RunMapDialog::start_compile);
  connect(btn_close, &QPushButton::clicked, this, &QDialog::reject);
}

std::string RunMapDialog::find_compiler_bin(const char *name) const {
  namespace fs = std::filesystem;
  fs::path app_dir = fs::path(QApplication::applicationDirPath().toStdString());
  std::vector<fs::path> cands = {
      app_dir / name,
      app_dir / "../source_core" / name,
      fs::current_path() / "build/hammer_native" / name,
      fs::current_path() / "build/source_core" / name,
  };
  for (const auto &c : cands) {
    if (fs::exists(c)) return c.string();
  }
  return name;
}

void RunMapDialog::start_compile() {
  if (!doc_) return;
  if (doc_->file_path.empty()) {
    QMessageBox::warning(this, "Сохраните карту", "Сначала сохраните .vmf файл (Ctrl+S).");
    return;
  }
  std::string serr;
  if (!doc_->save_vmf(doc_->file_path, &serr)) {
    QMessageBox::critical(this, "Ошибка сохранения", QString::fromStdString(serr));
    return;
  }

  log_view_->clear();
  steps_.clear();
  step_idx_ = 0;

  QString vmf = QString::fromStdString(doc_->file_path);
  QFileInfo fi(vmf);
  QString bsp = fi.absolutePath() + "/" + fi.completeBaseName() + ".bsp";

  if (bsp_mode_->currentIndex() != 2) {
    QStringList args;
    if (bsp_mode_->currentIndex() == 1) args << "-onlyents";
    args << vmf;
    steps_.push_back({QString::fromStdString(find_compiler_bin("vbsp")), args});
  }
  if (vis_mode_->currentIndex() != 2 && bsp_mode_->currentIndex() != 1) {
    QStringList args;
    if (vis_mode_->currentIndex() == 1) args << "-fast";
    args << bsp;
    steps_.push_back({QString::fromStdString(find_compiler_bin("vvis")), args});
  }
  if (rad_mode_->currentIndex() != 3 && bsp_mode_->currentIndex() != 1) {
    QStringList args;
    if (chk_hdr_->isChecked()) args << "-both";
    else args << "-ldr";
    if (rad_mode_->currentIndex() == 1) args << "-final";
    else if (rad_mode_->currentIndex() == 2) args << "-fast";
    if (chk_staticprop_->isChecked()) args << "-staticproplighting";
    if (chk_texshadows_->isChecked()) args << "-textureshadows";
    args << bsp;
    steps_.push_back({QString::fromStdString(find_compiler_bin("vrad")), args});
  }
  run_next_step();
}

void RunMapDialog::run_next_step() {
  if (step_idx_ >= steps_.size()) {
    log_view_->appendPlainText("\n=== Компиляция успешно завершена! ===");
    if (chk_copy_gmod_->isChecked() && doc_ && !doc_->file_path.empty()) {
      const char *home = std::getenv("HOME");
      if (home) {
        std::filesystem::path src(doc_->file_path);
        src.replace_extension(".bsp");
        std::filesystem::path dst =
            std::filesystem::path(home) / ".local/share/Steam/steamapps/common/GarrysMod/garrysmod/maps" /
            src.filename();
        std::error_code ec;
        if (std::filesystem::exists(dst.parent_path())) {
          std::filesystem::copy_file(src, dst, std::filesystem::copy_options::overwrite_existing, ec);
          if (!ec) {
            log_view_->appendPlainText(QString("Скопировано в: %1").arg(QString::fromStdString(dst.string())));
          }
        }
        if (chk_launch_gmod_->isChecked()) {
          std::filesystem::path gmod =
              std::filesystem::path(home) / ".local/share/Steam/steamapps/common/GarrysMod/hl2.sh";
          if (std::filesystem::exists(gmod)) {
            QProcess::startDetached(QString::fromStdString(gmod.string()),
                                    {"-game", "garrysmod", "+map",
                                     QString::fromStdString(src.stem().string())});
          }
        }
      }
    }
    return;
  }

  const auto &st = steps_[step_idx_];
  log_view_->appendPlainText(QString("\n** Executing: %1 %2").arg(st.program, st.args.join(' ')));
  proc_ = new QProcess(this);
  proc_->setProcessChannelMode(QProcess::MergedChannels);
  connect(proc_, &QProcess::readyReadStandardOutput, this, [this]() {
    log_view_->appendPlainText(QString::fromUtf8(proc_->readAllStandardOutput()).trimmed());
  });
  connect(proc_, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
          [this](int code, QProcess::ExitStatus) {
            if (code != 0) {
              log_view_->appendPlainText(QString("\n[ERROR] Process exited with code %1").arg(code));
              return;
            }
            ++step_idx_;
            run_next_step();
          });
  proc_->start(st.program, st.args);
}

// ---- TransformDialog (Ctrl+M) ----
TransformDialog::TransformDialog(MapDocument *doc, QWidget *parent)
    : QDialog(parent), doc_(doc) {
  setWindowTitle("Трансформация / Transform (Ctrl+M)");
  resize(320, 200);
  auto *lay = new QVBoxLayout(this);
  auto *form = new QFormLayout();
  mode_combo_ = new QComboBox();
  mode_combo_->addItems({"Move (HU)", "Rotate (Degrees)", "Scale (Factor)"});
  x_edit_ = new QLineEdit("0");
  y_edit_ = new QLineEdit("0");
  z_edit_ = new QLineEdit("0");
  form->addRow("Mode:", mode_combo_);
  form->addRow("X:", x_edit_);
  form->addRow("Y:", y_edit_);
  form->addRow("Z:", z_edit_);
  lay->addLayout(form);

  connect(mode_combo_, &QComboBox::currentIndexChanged, this, [this](int idx) {
    QString def = (idx == 2) ? "1.0" : "0";
    x_edit_->setText(def); y_edit_->setText(def); z_edit_->setText(def);
  });

  auto *btns = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
  connect(btns, &QDialogButtonBox::accepted, this, [this]() {
    if (!doc_ || !doc_->has_selection()) { accept(); return; }
    double x = x_edit_->text().toDouble();
    double y = y_edit_->text().toDouble();
    double z = z_edit_->text().toDouble();
    int m = mode_combo_->currentIndex();
    doc_->push_undo("Transform");
    if (m == 0) {
      doc_->translate_selection({x, y, z}, doc_->texture_lock);
    } else if (m == 1) {
      auto piv = doc_->selection_bounds().center();
      if (std::abs(x) > 1e-4) doc_->rotate_selection(0, x, piv);
      if (std::abs(y) > 1e-4) doc_->rotate_selection(1, y, piv);
      if (std::abs(z) > 1e-4) doc_->rotate_selection(2, z, piv);
    } else {
      auto old_b = doc_->selection_bounds();
      auto c = old_b.center();
      auto hs = old_b.size() * 0.5;
      source_core::BBox nb{
          {c.x - hs.x * std::max(0.05, x), c.y - hs.y * std::max(0.05, y), c.z - hs.z * std::max(0.05, z)},
          {c.x + hs.x * std::max(0.05, x), c.y + hs.y * std::max(0.05, y), c.z + hs.z * std::max(0.05, z)},
      };
      doc_->scale_selection(old_b, nb);
    }
    emit documentChanged();
    accept();
  });
  connect(btns, &QDialogButtonBox::rejected, this, &QDialog::reject);
  lay->addWidget(btns);
}

// ---- CommandPaletteDialog (Ctrl+K) ----
CommandPaletteDialog::CommandPaletteDialog(const std::vector<Entry> &entries, QWidget *parent)
    : QDialog(parent), entries_(entries) {
  setWindowTitle("Палитра команд / Command Palette (Ctrl+K)");
  resize(460, 340);
  auto *lay = new QVBoxLayout(this);
  search_ = new QLineEdit();
  search_->setPlaceholderText("Поиск команды (например: clip, compile, import obj, visgroup)...");
  list_ = new QListWidget();
  lay->addWidget(search_);
  lay->addWidget(list_);
  connect(search_, &QLineEdit::textChanged, this, &CommandPaletteDialog::filter_list);
  connect(list_, &QListWidget::itemActivated, this, [this](QListWidgetItem *) {
    int r = list_->currentRow();
    if (r >= 0 && static_cast<size_t>(r) < filtered_.size()) {
      auto fn = entries_[filtered_[static_cast<size_t>(r)]].action;
      accept();
      if (fn) fn();
    }
  });
  connect(search_, &QLineEdit::returnPressed, this, [this]() {
    if (list_->count() > 0) {
      if (list_->currentRow() < 0) list_->setCurrentRow(0);
      emit list_->itemActivated(list_->currentItem());
    }
  });
  filter_list("");
}

void CommandPaletteDialog::filter_list(const QString &q) {
  list_->clear();
  filtered_.clear();
  QString lq = q.trimmed().toLower();
  for (size_t i = 0; i < entries_.size(); ++i) {
    if (lq.isEmpty() || entries_[i].label.toLower().contains(lq) ||
        entries_[i].shortcut.toLower().contains(lq)) {
      filtered_.push_back(i);
      QString text = entries_[i].shortcut.isEmpty()
                         ? entries_[i].label
                         : QString("%1   [%2]").arg(entries_[i].label, entries_[i].shortcut);
      list_->addItem(text);
    }
  }
  if (list_->count() > 0) list_->setCurrentRow(0);
}

}  // namespace hammer
