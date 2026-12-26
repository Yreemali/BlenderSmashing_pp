#include "ui/dialogs.hpp"
#include "ui/browsers.hpp"

#include <QApplication>
#include <QCloseEvent>
#include <QColorDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QCloseEvent>
#include <QGridLayout>
#include <QGroupBox>
#include <QInputDialog>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QTabWidget>
#include <QVBoxLayout>
#include <cstdlib>
#include <filesystem>

namespace hammer {

// ---- ObjectPropertiesDialog (Alt+Enter with FGD SmartEdit, Flags, Color & Model Pickers!) ----
ObjectPropertiesDialog::ObjectPropertiesDialog(MapDocument *doc, QWidget *parent)
    : QDialog(parent), doc_(doc) {
  setWindowTitle("Свойства объекта / Object Properties (Alt+Enter)");
  resize(580, 480);

  auto *root = new QVBoxLayout(this);
  auto *top = new QHBoxLayout();
  top->addWidget(new QLabel("Class:"));
  cls_combo_ = new QComboBox();
  cls_combo_->setEditable(true);
  if (doc_) {
    QStringList all_cls;
    for (const auto &[name, fc] : doc_->fgd.classes) {
      if (fc.kind != "BaseClass") all_cls.append(QString::fromStdString(name));
    }
    all_cls.sort();
    cls_combo_->addItems(all_cls);
  }
  top->addWidget(cls_combo_, 1);
  root->addLayout(top);

  cls_help_ = new QLabel();
  cls_help_->setWordWrap(true);
  cls_help_->setStyleSheet("color: #9aa5b4; font-size: 10px;");
  root->addWidget(cls_help_);

  auto *tabs = new QTabWidget();

  // Tab 1: Class Info / KeyValues (with Color Picker & Model Browser buttons!)
  auto *kv_page = new QWidget();
  auto *kv_lay = new QVBoxLayout(kv_page);
  kv_table_ = new QTableWidget(0, 2);
  kv_table_->setHorizontalHeaderLabels({"Key", "Value"});
  kv_table_->horizontalHeader()->setStretchLastSection(true);
  kv_lay->addWidget(kv_table_);

  auto *kv_btns = new QHBoxLayout();
  auto *btn_add_kv = new QPushButton("+ Add Key");
  auto *btn_del_kv = new QPushButton("- Delete Key");
  auto *btn_pick_col = new QPushButton("🎨 Color...");
  auto *btn_pick_mdl = new QPushButton("📦 Model (.mdl)...");
  kv_btns->addWidget(btn_add_kv);
  kv_btns->addWidget(btn_del_kv);
  kv_btns->addWidget(btn_pick_col);
  kv_btns->addWidget(btn_pick_mdl);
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
  connect(btn_pick_col, &QPushButton::clicked, this, [this]() {
    int r = kv_table_->currentRow();
    if (r < 0) return;
    QColor col = QColorDialog::getColor(Qt::white, this, "Выбор цвета (Source RGB)");
    if (!col.isValid()) return;
    auto *ki = kv_table_->item(r, 0);
    auto *vi = kv_table_->item(r, 1);
    QString k = ki ? ki->text().toLower() : "";
    QString cur = vi ? vi->text() : "";
    if (k == "_light" || k == "_ambient") {
      QStringList parts = cur.split(' ', Qt::SkipEmptyParts);
      QString inten = (parts.size() >= 4) ? parts[3] : "250";
      kv_table_->setItem(r, 1, new QTableWidgetItem(QString("%1 %2 %3 %4").arg(col.red()).arg(col.green()).arg(col.blue()).arg(inten)));
    } else {
      kv_table_->setItem(r, 1, new QTableWidgetItem(QString("%1 %2 %3").arg(col.red()).arg(col.green()).arg(col.blue())));
    }
  });
  connect(btn_pick_mdl, &QPushButton::clicked, this, [this]() {
    if (!doc_) return;
    ModelBrowserDialog mb(doc_, "", this);
    if (mb.exec() == QDialog::Accepted && !mb.selected_model().empty()) {
      QString m = QString::fromStdString(mb.selected_model());
      for (int r = 0; r < kv_table_->rowCount(); ++r) {
        if (kv_table_->item(r, 0) && kv_table_->item(r, 0)->text().toLower() == "model") {
          kv_table_->setItem(r, 1, new QTableWidgetItem(m));
          return;
        }
      }
      int r = kv_table_->rowCount();
      kv_table_->insertRow(r);
      kv_table_->setItem(r, 0, new QTableWidgetItem("model"));
      kv_table_->setItem(r, 1, new QTableWidgetItem(m));
    }
  });
  tabs->addTab(kv_page, "Class Info");

  // Tab 2: FGD Flags (spawnflags checkboxes!)
  auto *flags_page = new QWidget();
  auto *fl_lay = new QVBoxLayout(flags_page);
  flags_list_ = new QListWidget();
  fl_lay->addWidget(flags_list_);
  tabs->addTab(flags_page, "Flags");

  // Tab 3: Outputs (I/O)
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

  connect(cls_combo_, &QComboBox::currentTextChanged, this, &ObjectPropertiesDialog::rebuild_fgd_flags_and_help);

  auto *btns = new QDialogButtonBox(QDialogButtonBox::Apply | QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
  connect(btns->button(QDialogButtonBox::Apply), &QPushButton::clicked, this, &ObjectPropertiesDialog::apply_changes);
  connect(btns, &QDialogButtonBox::accepted, this, [this]() { apply_changes(); accept(); });
  connect(btns, &QDialogButtonBox::rejected, this, &QDialog::reject);
  root->addWidget(btns);

  refresh();
}

void ObjectPropertiesDialog::rebuild_fgd_flags_and_help() {
  flags_list_->clear();
  cls_help_->clear();
  if (!doc_) return;
  const auto *fc = doc_->fgd.find_class(cls_combo_->currentText().trimmed().toStdString());
  if (!fc) return;
  if (!fc->description.empty()) cls_help_->setText(QString::fromStdString(fc->description));
  int cur_flags = 0;
  if (target_entity_idx_ >= 0) {
    cur_flags = std::atoi(doc_->entities[static_cast<size_t>(target_entity_idx_)].get_prop("spawnflags", "0").c_str());
  }
  for (const auto &prop : fc->properties) {
    if (prop.name == "spawnflags") {
      for (const auto &fl : prop.flags) {
        auto *it = new QListWidgetItem(QString("[%1] %2").arg(fl.bit).arg(QString::fromStdString(fl.display_name)));
        it->setData(Qt::UserRole, fl.bit);
        it->setCheckState((cur_flags & fl.bit) ? Qt::Checked : Qt::Unchecked);
        flags_list_->addItem(it);
      }
    }
  }
}

void ObjectPropertiesDialog::refresh() {
  target_entity_idx_ = -1;
  kv_table_->setRowCount(0);
  io_table_->setRowCount(0);
  if (!doc_) return;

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
          if (doc_->entities[i].id == s.owner_entity_id) { target_entity_idx_ = static_cast<int>(i); break; }
        }
        break;
      }
    }
  }

  if (target_entity_idx_ < 0) {
    cls_combo_->setCurrentText("worldspawn (World Brush)");
    cls_combo_->setEnabled(false);
    return;
  }
  cls_combo_->setEnabled(true);
  const auto &e = doc_->entities[static_cast<size_t>(target_entity_idx_)];
  cls_combo_->setCurrentText(QString::fromStdString(e.classname));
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
  rebuild_fgd_flags_and_help();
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
  e.set_prop("classname", cls_combo_->currentText().trimmed().toStdString());
  if (flags_list_->count() > 0) {
    int sf = 0;
    for (int r = 0; r < flags_list_->count(); ++r) {
      auto *it = flags_list_->item(r);
      if (it && it->checkState() == Qt::Checked) sf |= it->data(Qt::UserRole).toInt();
    }
    e.set_prop("spawnflags", std::to_string(sf));
  }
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

// ---- EntityReportDialog (Map -> Entity Report) ----
EntityReportDialog::EntityReportDialog(MapDocument *doc, QWidget *parent)
    : QDialog(parent), doc_(doc) {
  setWindowTitle("Entity Report (Все энтити на карте)");
  resize(540, 440);
  auto *lay = new QVBoxLayout(this);
  filter_edit_ = new QLineEdit();
  filter_edit_->setPlaceholderText("Фильтр по классу, targetname или модели...");
  list_ = new QListWidget();
  lay->addWidget(filter_edit_);
  lay->addWidget(list_, 1);

  auto *row = new QHBoxLayout();
  auto *btn_goto = new QPushButton("Go To (Показать)");
  auto *btn_del = new QPushButton("Delete");
  auto *btn_close = new QPushButton("Закрыть");
  row->addWidget(btn_goto);
  row->addWidget(btn_del);
  row->addStretch();
  row->addWidget(btn_close);
  lay->addLayout(row);

  connect(filter_edit_, &QLineEdit::textChanged, this, &EntityReportDialog::populate);
  connect(btn_goto, &QPushButton::clicked, this, [this]() {
    int r = list_->currentRow();
    if (!doc_ || r < 0 || static_cast<size_t>(r) >= row_to_ent_.size()) return;
    int ei = row_to_ent_[static_cast<size_t>(r)];
    doc_->clear_selection();
    auto &e = doc_->entities[static_cast<size_t>(ei)];
    e.selected = true;
    source_core::Vec3 target = e.origin;
    if (e.is_brush_entity) {
      for (auto &s : doc_->solids) {
        if (s.owner_entity_id == e.id) { s.selected = true; target = s.bounds().center(); }
      }
    }
    doc_->mark_selection_dirty();
    emit focusEntityRequested(target);
  });
  connect(list_, &QListWidget::itemDoubleClicked, this, [btn_goto](QListWidgetItem *) { btn_goto->click(); });
  connect(btn_del, &QPushButton::clicked, this, [this]() {
    int r = list_->currentRow();
    if (!doc_ || r < 0 || static_cast<size_t>(r) >= row_to_ent_.size()) return;
    int ei = row_to_ent_[static_cast<size_t>(r)];
    doc_->push_undo("Delete Entity");
    doc_->entities.erase(doc_->entities.begin() + ei);
    doc_->mark_geometry_dirty();
    populate();
    emit documentChanged();
  });
  connect(btn_close, &QPushButton::clicked, this, &QDialog::reject);
  populate();
}

void EntityReportDialog::populate() {
  list_->clear();
  row_to_ent_.clear();
  if (!doc_) return;
  QString q = filter_edit_->text().trimmed().toLower();
  for (size_t i = 0; i < doc_->entities.size(); ++i) {
    const auto &e = doc_->entities[i];
    QString tn = QString::fromStdString(e.get_prop("targetname"));
    QString mdl = QString::fromStdString(e.get_prop("model"));
    QString lbl = QString("[%1] %2%3%4")
                      .arg(e.id)
                      .arg(QString::fromStdString(e.classname))
                      .arg(tn.isEmpty() ? "" : ("  \"" + tn + "\""))
                      .arg(mdl.isEmpty() ? "" : ("  (" + mdl + ")"));
    if (!q.isEmpty() && !lbl.toLower().contains(q)) continue;
    list_->addItem(lbl);
    row_to_ent_.push_back(static_cast<int>(i));
  }
}

// ---- MapPropertiesDialog (worldspawn) ----
MapPropertiesDialog::MapPropertiesDialog(MapDocument *doc, QWidget *parent)
    : QDialog(parent), doc_(doc) {
  setWindowTitle("Свойства карты / Map Properties (worldspawn)");
  resize(480, 340);
  auto *lay = new QVBoxLayout(this);
  kv_table_ = new QTableWidget(0, 2);
  kv_table_->setHorizontalHeaderLabels({"Key", "Value"});
  kv_table_->horizontalHeader()->setStretchLastSection(true);
  if (doc_) {
    for (const auto &[k, v] : doc_->world_properties) {
      int r = kv_table_->rowCount();
      kv_table_->insertRow(r);
      kv_table_->setItem(r, 0, new QTableWidgetItem(QString::fromStdString(k)));
      kv_table_->setItem(r, 1, new QTableWidgetItem(QString::fromStdString(v)));
    }
  }
  lay->addWidget(kv_table_);
  auto *btns = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
  connect(btns, &QDialogButtonBox::accepted, this, [this]() {
    if (doc_) {
      doc_->world_properties.clear();
      for (int r = 0; r < kv_table_->rowCount(); ++r) {
        auto *ki = kv_table_->item(r, 0);
        auto *vi = kv_table_->item(r, 1);
        if (!ki || !vi || ki->text().isEmpty()) continue;
        std::string k = ki->text().toStdString(), v = vi->text().toStdString();
        doc_->world_properties.emplace_back(k, v);
        if (k == "skyname") doc_->skyname = v;
      }
      doc_->mark_geometry_dirty();
      emit documentChanged();
    }
    accept();
  });
  connect(btns, &QDialogButtonBox::rejected, this, &QDialog::reject);
  lay->addWidget(btns);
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

// ---- FaceEditDialog (Shift+A Non-Modal Face Edit Sheet) ----
FaceEditDialog::FaceEditDialog(MapDocument *doc, QWidget *parent)
    : QDialog(parent), doc_(doc) {
  setWindowTitle("Face Edit Sheet (Shift+A)");
  setWindowFlags(windowFlags() | Qt::Tool);
  resize(370, 410);

  auto *root = new QVBoxLayout(this);
  auto *tabs = new QTabWidget();

  // ---- Tab 1: Material & Valve220 UV ----
  auto *mat_tab = new QWidget();
  auto *ml = new QVBoxLayout(mat_tab);

  auto *uv_grid = new QGridLayout();
  scale_x_ = new QDoubleSpinBox(); scale_x_->setRange(-16.0, 16.0); scale_x_->setSingleStep(0.05); scale_x_->setValue(0.25);
  scale_y_ = new QDoubleSpinBox(); scale_y_->setRange(-16.0, 16.0); scale_y_->setSingleStep(0.05); scale_y_->setValue(0.25);
  shift_x_ = new QDoubleSpinBox(); shift_x_->setRange(-4096.0, 4096.0); shift_x_->setSingleStep(8.0);
  shift_y_ = new QDoubleSpinBox(); shift_y_->setRange(-4096.0, 4096.0); shift_y_->setSingleStep(8.0);
  rot_spin_ = new QDoubleSpinBox(); rot_spin_->setRange(-360.0, 360.0); rot_spin_->setSingleStep(15.0);
  lm_scale_ = new QSpinBox(); lm_scale_->setRange(2, 128); lm_scale_->setValue(16);
  smooth_grp_ = new QSpinBox(); smooth_grp_->setRange(0, 32);

  uv_grid->addWidget(new QLabel("Texture Scale X:"), 0, 0); uv_grid->addWidget(scale_x_, 0, 1);
  uv_grid->addWidget(new QLabel("Y:"), 0, 2); uv_grid->addWidget(scale_y_, 0, 3);
  uv_grid->addWidget(new QLabel("Texture Shift X:"), 1, 0); uv_grid->addWidget(shift_x_, 1, 1);
  uv_grid->addWidget(new QLabel("Y:"), 1, 2); uv_grid->addWidget(shift_y_, 1, 3);
  uv_grid->addWidget(new QLabel("Rotation:"), 2, 0); uv_grid->addWidget(rot_spin_, 2, 1);
  uv_grid->addWidget(new QLabel("Lightmap:"), 2, 2); uv_grid->addWidget(lm_scale_, 2, 3);
  uv_grid->addWidget(new QLabel("Smoothing:"), 3, 0); uv_grid->addWidget(smooth_grp_, 3, 1);
  ml->addLayout(uv_grid);

  // Justify buttons (L, R, Fit, T, B, C)
  auto *gb_just = new QGroupBox("Justify");
  auto *jl = new QHBoxLayout(gb_just);
  auto add_j = [&](const char *lbl, source_core::TextureJustify mode) {
    auto *b = new QPushButton(lbl);
    b->setMaximumWidth(44);
    connect(b, &QPushButton::clicked, this, [this, mode]() {
      if (!doc_) return;
      doc_->justify_selected_faces(mode);
      refresh_from_selection();
      emit documentChanged();
    });
    jl->addWidget(b);
  };
  add_j("L", source_core::TextureJustify::Left);
  add_j("R", source_core::TextureJustify::Right);
  add_j("Fit", source_core::TextureJustify::Fit);
  add_j("T", source_core::TextureJustify::Top);
  add_j("B", source_core::TextureJustify::Bottom);
  add_j("C", source_core::TextureJustify::Center);
  ml->addWidget(gb_just);

  // Align buttons (World / Face)
  auto *align_row = new QHBoxLayout();
  auto *btn_aw = new QPushButton("Align: World");
  auto *btn_af = new QPushButton("Align: Face");
  connect(btn_aw, &QPushButton::clicked, this, [this]() {
    if (!doc_) return;
    doc_->align_selected_faces(true);
    refresh_from_selection();
    emit documentChanged();
  });
  connect(btn_af, &QPushButton::clicked, this, [this]() {
    if (!doc_) return;
    doc_->align_selected_faces(false);
    refresh_from_selection();
    emit documentChanged();
  });
  align_row->addWidget(btn_aw);
  align_row->addWidget(btn_af);
  ml->addLayout(align_row);

  // Material field, Browse... & Apply
  mat_edit_ = new QLineEdit(doc_ ? QString::fromStdString(doc_->current_material) : "");
  auto *mat_row = new QHBoxLayout();
  mat_row->addWidget(new QLabel("Texture:"));
  mat_row->addWidget(mat_edit_, 1);
  auto *btn_browse_tex = new QPushButton("Browse...");
  auto *btn_apply = new QPushButton("Apply");
  mat_row->addWidget(btn_browse_tex);
  mat_row->addWidget(btn_apply);
  ml->addLayout(mat_row);
  connect(btn_browse_tex, &QPushButton::clicked, this, [this]() {
    if (!doc_) return;
    TextureBrowserDialog tb(doc_, mat_edit_->text().toStdString(), this);
    if (tb.exec() == QDialog::Accepted && !tb.selected_material().empty()) {
      mat_edit_->setText(QString::fromStdString(tb.selected_material()));
      doc_->current_material = tb.selected_material();
    }
  });

  auto *hint = new QLabel("ЛКМ в 3D = выбрать грань (Ctrl = несколько)\nПКМ в 3D = покрасить грань текущей текстурой");
  hint->setStyleSheet("color: #9aa5b4; font-size: 10px;");
  ml->addWidget(hint);
  ml->addStretch();

  auto wire_uv = [this]() { apply_uv_fields(); };
  connect(scale_x_, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, wire_uv);
  connect(scale_y_, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, wire_uv);
  connect(shift_x_, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, wire_uv);
  connect(shift_y_, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, wire_uv);
  connect(rot_spin_, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, wire_uv);
  connect(lm_scale_, QOverload<int>::of(&QSpinBox::valueChanged), this, wire_uv);
  connect(smooth_grp_, QOverload<int>::of(&QSpinBox::valueChanged), this, wire_uv);
  connect(btn_apply, &QPushButton::clicked, this, [this]() {
    if (!doc_) return;
    doc_->current_material = mat_edit_->text().trimmed().toStdString();
    for (const auto &fr : doc_->selected_faces) {
      doc_->apply_material_to_face(fr.solid_index, fr.side_index, doc_->current_material);
    }
    emit documentChanged();
  });

  // ---- Tab 2: Displacement & 3D Sculpt Brush ----
  auto *disp_tab = new QWidget();
  auto *dl = new QVBoxLayout(disp_tab);

  auto *create_row = new QHBoxLayout();
  disp_power_ = new QComboBox();
  disp_power_->addItems({"Power 2 (5x5)", "Power 3 (9x9)", "Power 4 (17x17)"});
  disp_power_->setCurrentIndex(1);
  auto *btn_create = new QPushButton("Create");
  auto *btn_destroy = new QPushButton("Destroy");
  create_row->addWidget(disp_power_);
  create_row->addWidget(btn_create);
  create_row->addWidget(btn_destroy);
  dl->addLayout(create_row);

  connect(btn_create, &QPushButton::clicked, this, [this]() {
    if (!doc_) return;
    int pw = disp_power_->currentIndex() + 2;
    int n = doc_->create_displacement_on_selected_faces(pw);
    if (n == 0) QMessageBox::information(this, "Displacement", "Сначала выберите 4-угольную грань ЛКМ в 3D.");
    emit documentChanged();
  });
  connect(btn_destroy, &QPushButton::clicked, this, [this]() {
    if (!doc_) return;
    doc_->destroy_displacement_on_selected_faces();
    emit documentChanged();
  });

  auto *gb_sculpt = new QGroupBox("3D Sculpt Brush");
  auto *sl = new QVBoxLayout(gb_sculpt);
  auto *mode_row = new QHBoxLayout();
  btn_paint_geo_ = new QPushButton("Paint Geometry");
  btn_paint_geo_->setCheckable(true);
  btn_paint_alpha_ = new QPushButton("Paint Alpha");
  btn_paint_alpha_->setCheckable(true);
  mode_row->addWidget(btn_paint_geo_);
  mode_row->addWidget(btn_paint_alpha_);
  sl->addLayout(mode_row);

  auto *bform = new QFormLayout();
  brush_rad_ = new QDoubleSpinBox();
  brush_rad_->setRange(16.0, 512.0); brush_rad_->setSingleStep(16.0); brush_rad_->setValue(96.0);
  brush_str_ = new QDoubleSpinBox();
  brush_str_->setRange(1.0, 64.0); brush_str_->setSingleStep(2.0); brush_str_->setValue(12.0);
  bform->addRow("Radius (HU):", brush_rad_);
  bform->addRow("Distance (HU):", brush_str_);
  sl->addLayout(bform);
  auto *sh = new QLabel("В 3D: ЛКМ = Поднять | ПКМ = Опустить | Shift+ЛКМ = Сгладить");
  sh->setStyleSheet("color: #9aa5b4; font-size: 10px;");
  sl->addWidget(sh);
  dl->addWidget(gb_sculpt);

  connect(btn_paint_geo_, &QPushButton::toggled, this, [this](bool on) {
    if (!doc_) return;
    if (on) { btn_paint_alpha_->setChecked(false); doc_->disp_brush_mode = DispBrushMode::PaintGeo; }
    else if (!btn_paint_alpha_->isChecked()) doc_->disp_brush_mode = DispBrushMode::None;
    emit documentChanged();
  });
  connect(btn_paint_alpha_, &QPushButton::toggled, this, [this](bool on) {
    if (!doc_) return;
    if (on) { btn_paint_geo_->setChecked(false); doc_->disp_brush_mode = DispBrushMode::PaintAlpha; }
    else if (!btn_paint_geo_->isChecked()) doc_->disp_brush_mode = DispBrushMode::None;
    emit documentChanged();
  });
  connect(brush_rad_, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, [this](double v) {
    if (doc_) doc_->disp_brush_radius = v;
  });
  connect(brush_str_, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, [this](double v) {
    if (doc_) doc_->disp_brush_strength = v;
  });

  auto *ops_row = new QHBoxLayout();
  auto *btn_noise = new QPushButton("Noise");
  auto *btn_subdiv = new QPushButton("Subdivide");
  auto *btn_sew = new QPushButton("Sew");
  ops_row->addWidget(btn_noise);
  ops_row->addWidget(btn_subdiv);
  ops_row->addWidget(btn_sew);
  dl->addLayout(ops_row);
  dl->addStretch();

  connect(btn_noise, &QPushButton::clicked, this, [this]() {
    if (!doc_) return;
    bool ok = false;
    double amp = QInputDialog::getDouble(this, "Displacement Noise", "Амплитуда шума (+/- HU):", 16.0, 1.0, 256.0, 1, &ok);
    if (ok) { doc_->noise_selected_displacements(-amp, amp); emit documentChanged(); }
  });
  connect(btn_subdiv, &QPushButton::clicked, this, [this]() {
    if (!doc_) return;
    doc_->subdivide_selected_displacements();
    emit documentChanged();
  });
  connect(btn_sew, &QPushButton::clicked, this, [this]() {
    if (!doc_) return;
    int n = doc_->sew_selected_displacements();
    QMessageBox::information(this, "Sew Displacements", QString("Сшито стыков: %1").arg(n));
    emit documentChanged();
  });

  tabs->addTab(mat_tab, "Material");
  tabs->addTab(disp_tab, "Displacement");
  root->addWidget(tabs);

  refresh_from_selection();
}

void FaceEditDialog::refresh_from_selection() {
  if (!doc_) return;
  auto *sd = doc_->primary_selected_face();
  scale_x_->blockSignals(true); scale_y_->blockSignals(true);
  shift_x_->blockSignals(true); shift_y_->blockSignals(true);
  rot_spin_->blockSignals(true); lm_scale_->blockSignals(true); smooth_grp_->blockSignals(true);
  if (sd) {
    mat_edit_->setText(QString::fromStdString(sd->material));
    scale_x_->setValue(sd->uv.uaxis.scale);
    scale_y_->setValue(sd->uv.vaxis.scale);
    shift_x_->setValue(sd->uv.uaxis.offset);
    shift_y_->setValue(sd->uv.vaxis.offset);
    rot_spin_->setValue(sd->uv.rotation);
    lm_scale_->setValue(sd->uv.lightmap_scale);
    smooth_grp_->setValue(sd->uv.smoothing_groups);
  }
  scale_x_->blockSignals(false); scale_y_->blockSignals(false);
  shift_x_->blockSignals(false); shift_y_->blockSignals(false);
  rot_spin_->blockSignals(false); lm_scale_->blockSignals(false); smooth_grp_->blockSignals(false);
}

void FaceEditDialog::apply_uv_fields() {
  if (!doc_ || doc_->selected_faces.empty()) return;
  doc_->apply_face_uv(scale_x_->value(), scale_y_->value(),
                      shift_x_->value(), shift_y_->value(),
                      rot_spin_->value(), lm_scale_->value(), smooth_grp_->value());
  emit documentChanged();
}

void FaceEditDialog::closeEvent(QCloseEvent *ev) {
  if (doc_) {
    doc_->disp_brush_mode = DispBrushMode::None;
    doc_->has_disp_cursor = false;
  }
  btn_paint_geo_->setChecked(false);
  btn_paint_alpha_->setChecked(false);
  emit dialogClosed();
  QDialog::closeEvent(ev);
}

// ---- PasteSpecialDialog (Ctrl+Shift+V) ----
PasteSpecialDialog::PasteSpecialDialog(MapDocument *doc, QWidget *parent)
    : QDialog(parent), doc_(doc) {
  setWindowTitle("Специальная вставка / Paste Special (Ctrl+Shift+V)");
  resize(340, 240);
  auto *lay = new QVBoxLayout(this);
  auto *form = new QFormLayout();
  copies_spin_ = new QSpinBox();
  copies_spin_->setRange(1, 128);
  copies_spin_->setValue(4);
  mx_ = new QLineEdit("64"); my_ = new QLineEdit("0"); mz_ = new QLineEdit("0");
  rx_ = new QLineEdit("0"); ry_ = new QLineEdit("0"); rz_ = new QLineEdit("0");
  auto *mrow = new QHBoxLayout(); mrow->addWidget(mx_); mrow->addWidget(my_); mrow->addWidget(mz_);
  auto *rrow = new QHBoxLayout(); rrow->addWidget(rx_); rrow->addWidget(ry_); rrow->addWidget(rz_);
  form->addRow("Number of copies:", copies_spin_);
  form->addRow("Offset (X Y Z):", mrow);
  form->addRow("Rotation (X Y Z°):", rrow);
  lay->addLayout(form);

  auto *btns = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
  connect(btns, &QDialogButtonBox::accepted, this, [this]() {
    if (doc_) {
      doc_->paste_special(copies_spin_->value(),
                          {mx_->text().toDouble(), my_->text().toDouble(), mz_->text().toDouble()},
                          {rx_->text().toDouble(), ry_->text().toDouble(), rz_->text().toDouble()});
      emit documentChanged();
    }
    accept();
  });
  connect(btns, &QDialogButtonBox::rejected, this, &QDialog::reject);
  lay->addWidget(btns);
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
