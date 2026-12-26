#include "ui/main_window.hpp"

#include "geom/mesh_to_brush.hpp"
#include "ui/browsers.hpp"
#include "ui/dialogs.hpp"
#include "ui/icons.hpp"

#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QFileDialog>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QPushButton>
#include <QStatusBar>
#include <QTabWidget>
#include <QTimer>
#include <QToolBar>
#include <QVBoxLayout>
#include <algorithm>
#include <filesystem>

namespace hammer {

MainWindow::MainWindow(const std::string &initial_vmf, QWidget *parent) : QMainWindow(parent) {
  setWindowTitle("Hammer++ Native (Source C++20)");
  resize(1520, 920);
  apply_hammerpp_theme();

  // Classic Hammer 2x2 GPU 4-Viewport layout
  view_3d_ = new Viewport3D(&doc_, this);
  view_top_ = new Viewport2D(&doc_, OrthoViewType::TopXY, this);
  view_front_ = new Viewport2D(&doc_, OrthoViewType::FrontXZ, this);
  view_side_ = new Viewport2D(&doc_, OrthoViewType::SideYZ, this);

  split_top_ = new QSplitter(Qt::Horizontal, this);
  split_top_->setHandleWidth(3);
  split_top_->addWidget(view_3d_);
  split_top_->addWidget(view_top_);
  split_top_->setSizes({760, 520});

  split_bot_ = new QSplitter(Qt::Horizontal, this);
  split_bot_->setHandleWidth(3);
  split_bot_->addWidget(view_front_);
  split_bot_->addWidget(view_side_);
  split_bot_->setSizes({760, 520});

  split_main_ = new QSplitter(Qt::Vertical, this);
  split_main_->setHandleWidth(3);
  split_main_->addWidget(split_top_);
  split_main_->addWidget(split_bot_);
  split_main_->setSizes({540, 360});

  // Main horizontal layout: 4-viewport quad + fixed compact Hammer++ right sidebar (235px)
  auto *central = new QWidget(this);
  auto *root_lay = new QHBoxLayout(central);
  root_lay->setContentsMargins(0, 0, 0, 0);
  root_lay->setSpacing(2);
  root_lay->addWidget(split_main_, 1);
  root_lay->addWidget(create_right_sidebar(), 0);
  setCentralWidget(central);

  auto wire_vp = [this](auto *vp) {
    connect(vp, &std::remove_pointer_t<decltype(vp)>::documentChanged, this, &MainWindow::refresh_all_views);
    connect(vp, &std::remove_pointer_t<decltype(vp)>::selectionChanged, this, &MainWindow::refresh_all_views);
    connect(vp, &std::remove_pointer_t<decltype(vp)>::cameraMoved, this, &MainWindow::refresh_all_views);
    connect(vp, &std::remove_pointer_t<decltype(vp)>::contextMenuRequested, this,
            &MainWindow::show_viewport_context_menu);
    connect(vp, &std::remove_pointer_t<decltype(vp)>::statusMessage, this,
            [this](const QString &m) { statusBar()->showMessage(m, 4000); });
  };
  wire_vp(view_3d_);
  wire_vp(view_top_);
  wire_vp(view_front_);
  wire_vp(view_side_);
  connect(view_3d_, &Viewport3D::faceSelectionChanged, this, [this]() {
    mat_edit_->setText(QString::fromStdString(doc_.current_material));
    update_texture_preview();
    if (face_edit_dlg_) face_edit_dlg_->refresh_from_selection();
    refresh_all_views();
  });

  auto wire_coords = [this](Viewport2D *vp) {
    connect(vp, &Viewport2D::cursorWorldMoved, this, [this](double u, double v) {
      status_coords_->setText(QString(" @ %1, %2 ").arg(std::round(u)).arg(std::round(v)));
    });
  };
  wire_coords(view_top_);
  wire_coords(view_front_);
  wire_coords(view_side_);

  setup_menus();
  setup_toolbars();

  status_coords_ = new QLabel(" @ 0, 0 ");
  status_sel_ = new QLabel(" No Selection ");
  status_grid_ = new QLabel(" Snap: On  Grid: 16 ");
  status_tool_ = new QLabel(" Select ");
  statusBar()->addPermanentWidget(status_coords_);
  statusBar()->addPermanentWidget(status_sel_);
  statusBar()->addPermanentWidget(status_grid_);
  statusBar()->addPermanentWidget(status_tool_);

  if (!initial_vmf.empty()) {
    std::string err;
    if (doc_.load_vmf(initial_vmf, &err)) {
      setWindowTitle(QString("Hammer++ Native — %1").arg(QString::fromStdString(initial_vmf)));
      // Frame map in 2D views on load
      source_core::BBox wb;
      for (const auto &s : doc_.solids) {
        auto sb = s.bounds();
        if (sb.valid()) { wb.expand(sb.mins); wb.expand(sb.maxs); }
      }
      if (wb.valid()) {
        doc_.cam_pos = wb.center() + source_core::Vec3{-420, -420, 280};
        QTimer::singleShot(50, this, [this, wb]() {
          view_top_->frame_bounds(wb);
          view_front_->frame_bounds(wb);
          view_side_->frame_bounds(wb);
        });
      }
    } else {
      statusBar()->showMessage(QString("Failed to load VMF: %1").arg(QString::fromStdString(err)), 6000);
    }
  }

  refresh_visgroups_trees();
  refresh_all_views();
  QTimer::singleShot(120, this, &MainWindow::update_texture_preview);

  // Automatic 5-minute Hammer++ AutoSave timer
  auto *autosave_timer = new QTimer(this);
  autosave_timer->setInterval(5 * 60 * 1000);
  connect(autosave_timer, &QTimer::timeout, this, [this]() {
    if (doc_.modified && !doc_.file_path.empty()) {
      std::filesystem::path p(doc_.file_path);
      std::filesystem::path ap = p.parent_path() / (p.stem().string() + "_autosave.vmf");
      bool was_mod = doc_.modified;
      std::string orig_p = doc_.file_path;
      doc_.save_vmf(ap.string());
      doc_.file_path = orig_p;
      doc_.modified = was_mod;
      statusBar()->showMessage("AutoSave: " + QString::fromStdString(ap.filename().string()), 3000);
    }
  });
  autosave_timer->start();
}

void MainWindow::apply_hammerpp_theme() {
  qApp->setStyleSheet(R"(
    QMainWindow, QDialog, QWidget { background: #1e2126; color: #d8dee9; font-size: 11px; }
    QMenuBar { background: #181a1f; color: #d8dee9; border-bottom: 1px solid #2c313b; padding: 1px; }
    QMenuBar::item { padding: 3px 8px; }
    QMenuBar::item:selected, QMenu::item:selected { background: #2b5b90; color: #ffffff; }
    QMenu { background: #1b1e24; border: 1px solid #353b47; }
    QToolBar { background: #191b20; border: 1px solid #2b303a; spacing: 2px; padding: 2px; }
    QToolButton { background: transparent; border: 1px solid transparent; border-radius: 2px; padding: 3px; }
    QToolButton:hover { background: #2a2f3a; border-color: #404858; }
    QToolButton:checked { background: #264f78; border-color: #569cd6; }
    QGroupBox { border: 1px solid #303642; border-radius: 2px; margin-top: 10px; padding: 4px; font-weight: bold; color: #aab4c4; }
    QGroupBox::title { subcontrol-origin: margin; left: 6px; padding: 0 3px; }
    QTabWidget::pane { border: 1px solid #2f3542; background: #16181d; }
    QTabBar::tab { background: #1f232b; border: 1px solid #2f3542; padding: 3px 8px; }
    QTabBar::tab:selected { background: #2a303c; color: #ffffff; }
    QTreeWidget, QListWidget, QTableWidget, QLineEdit, QComboBox, QSpinBox, QPlainTextEdit {
      background: #13151a; border: 1px solid #303644; color: #e2e8f0; padding: 2px;
    }
    QPushButton { background: #272c36; border: 1px solid #3a4252; border-radius: 2px; padding: 3px 7px; }
    QPushButton:hover { background: #343b49; }
    QSplitter::handle { background: #2c313c; }
    QStatusBar { background: #15171c; border-top: 1px solid #2c313b; }
    QStatusBar QLabel { border-left: 1px solid #2c313b; padding: 0 6px; }
  )");
}

QWidget *MainWindow::create_right_sidebar() {
  auto *panel = new QWidget(this);
  panel->setFixedWidth(238);
  auto *lay = new QVBoxLayout(panel);
  lay->setContentsMargins(3, 3, 4, 3);
  lay->setSpacing(4);

  // 1. Texture Group (Hammer++ style)
  auto *gb_tex = new QGroupBox("Texture Group", panel);
  auto *tl = new QVBoxLayout(gb_tex);
  tl->setContentsMargins(4, 6, 4, 4);
  tl->setSpacing(4);
  auto *tex_top = new QHBoxLayout();
  mat_thumb_ = new QLabel();
  mat_thumb_->setFixedSize(88, 88);
  mat_thumb_->setStyleSheet("border: 1px solid #444b5a; background: #0e1014;");
  auto *tex_btns = new QVBoxLayout();
  auto *btn_browse = new QPushButton("Browse...");
  auto *btn_apply = new QPushButton("Apply");
  auto *btn_replace = new QPushButton("Replace...");
  tex_btns->addWidget(btn_browse);
  tex_btns->addWidget(btn_apply);
  tex_btns->addWidget(btn_replace);
  tex_btns->addStretch();
  tex_top->addWidget(mat_thumb_);
  tex_top->addLayout(tex_btns);
  tl->addLayout(tex_top);

  connect(btn_browse, &QPushButton::clicked, this, [this]() {
    TextureBrowserDialog dlg(&doc_, doc_.current_material, this);
    if (dlg.exec() == QDialog::Accepted && !dlg.selected_material().empty()) {
      doc_.current_material = dlg.selected_material();
      mat_edit_->setText(QString::fromStdString(doc_.current_material));
      update_texture_preview();
    }
  });

  mat_edit_ = new QLineEdit(QString::fromStdString(doc_.current_material));
  auto *quick_mats = new QComboBox();
  quick_mats->addItems({
      "DEV/DEV_MEASUREGENERIC01B", "BRICK/BRICKWALL003A", "CONCRETE/CONCRETEFLOOR005A",
      "CONCRETE/CONCRETEWALL001A", "METAL/METALWALL001A", "WOOD/WOODFLOOR005A",
      "NATURE/SNOWFLOOR001A", "GLASS/GLASSWINDOW001A",
      "TOOLS/TOOLSNODRAW", "TOOLS/TOOLSSKYBOX", "TOOLS/TOOLSPLAYERCLIP",
      "TOOLS/TOOLSTRIGGER", "TOOLS/TOOLSHINT", "TOOLS/TOOLSSKIP",
  });
  tl->addWidget(mat_edit_);
  tl->addWidget(quick_mats);
  lay->addWidget(gb_tex);

  connect(quick_mats, &QComboBox::currentTextChanged, this, [this](const QString &t) {
    mat_edit_->setText(t);
    doc_.current_material = t.toStdString();
    update_texture_preview();
  });
  connect(mat_edit_, &QLineEdit::editingFinished, this, [this]() {
    doc_.current_material = mat_edit_->text().trimmed().toStdString();
    update_texture_preview();
  });
  connect(btn_apply, &QPushButton::clicked, this, [this]() {
    doc_.current_material = mat_edit_->text().trimmed().toStdString();
    doc_.apply_material_to_selection(doc_.current_material);
    refresh_all_views();
  });
  connect(btn_replace, &QPushButton::clicked, this, [this]() {
    bool ok1 = false, ok2 = false;
    QString find_m = QInputDialog::getText(this, "Replace Textures", "Найти материал:",
                                           QLineEdit::Normal, mat_edit_->text(), &ok1);
    if (!ok1 || find_m.trimmed().isEmpty()) return;
    QString rep_m = QInputDialog::getText(this, "Replace Textures", "Заменить на:",
                                          QLineEdit::Normal, mat_edit_->text(), &ok2);
    if (!ok2 || rep_m.trimmed().isEmpty()) return;
    std::string f = find_m.trimmed().toLower().toStdString();
    std::string r = rep_m.trimmed().toStdString();
    doc_.push_undo("Replace Textures");
    int cnt = 0;
    for (auto &s : doc_.solids) {
      for (auto &sd : s.brush.sides) {
        std::string cur = sd.material;
        std::transform(cur.begin(), cur.end(), cur.begin(), ::tolower);
        if (cur == f) { sd.material = r; ++cnt; }
      }
    }
    doc_.mark_geometry_dirty();
    refresh_all_views();
    statusBar()->showMessage(QString("Заменено граней: %1").arg(cnt), 4000);
  });

  // 2. VisGroups (Filter Control with User & Auto tabs + counts + Mark!)
  auto *gb_vg = new QGroupBox("VisGroups", panel);
  auto *vl = new QVBoxLayout(gb_vg);
  vl->setContentsMargins(4, 6, 4, 4);
  vl->setSpacing(3);
  auto *vg_tabs = new QTabWidget();
  user_vg_tree_ = new QTreeWidget();
  user_vg_tree_->setHeaderHidden(true);
  auto_vg_tree_ = new QTreeWidget();
  auto_vg_tree_->setHeaderHidden(true);
  vg_tabs->addTab(user_vg_tree_, "User");
  vg_tabs->addTab(auto_vg_tree_, "Auto");
  vg_tabs->setCurrentIndex(1);
  vl->addWidget(vg_tabs, 1);

  auto *vg_btns = new QHBoxLayout();
  auto *btn_mark = new QPushButton("Mark");
  auto *btn_new_vg = new QPushButton("+ New");
  auto *btn_assign_vg = new QPushButton("Assign");
  vg_btns->addWidget(btn_mark);
  vg_btns->addWidget(btn_new_vg);
  vg_btns->addWidget(btn_assign_vg);
  vl->addLayout(vg_btns);
  lay->addWidget(gb_vg, 1);

  connect(auto_vg_tree_, &QTreeWidget::itemChanged, this, [this](QTreeWidgetItem *item, int) {
    if (!item) return;
    QString key = item->data(0, Qt::UserRole).toString();
    if (key.isEmpty()) return;
    doc_.set_auto_visgroup_visible(key.toStdString(), item->checkState(0) == Qt::Checked);
    refresh_all_views();
  });
  connect(user_vg_tree_, &QTreeWidget::itemChanged, this, [this](QTreeWidgetItem *item, int) {
    if (!item) return;
    int id = item->data(0, Qt::UserRole).toInt();
    bool vis = (item->checkState(0) == Qt::Checked);
    for (auto &ug : doc_.user_visgroups) if (ug.id == id) ug.visible = vis;
    doc_.mark_geometry_dirty();
    refresh_all_views();
  });
  connect(btn_mark, &QPushButton::clicked, this, [this, vg_tabs]() {
    if (vg_tabs->currentIndex() == 1) {
      auto *it = auto_vg_tree_->currentItem();
      if (it && !it->data(0, Qt::UserRole).toString().isEmpty()) {
        doc_.select_visgroup(it->data(0, Qt::UserRole).toString().toStdString(), -1);
        refresh_all_views();
      }
    } else {
      auto *it = user_vg_tree_->currentItem();
      if (it) {
        doc_.select_visgroup("", it->data(0, Qt::UserRole).toInt());
        refresh_all_views();
      }
    }
  });
  connect(btn_new_vg, &QPushButton::clicked, this, [this]() {
    bool ok = false;
    QString name = QInputDialog::getText(this, "New User VisGroup", "Имя группы:", QLineEdit::Normal, "", &ok);
    if (ok && !name.trimmed().isEmpty()) {
      doc_.create_user_visgroup(name.trimmed().toStdString(), 120, 200, 240);
      refresh_visgroups_trees();
    }
  });
  connect(btn_assign_vg, &QPushButton::clicked, this, [this]() {
    auto *it = user_vg_tree_->currentItem();
    if (it) {
      doc_.assign_selection_to_visgroup(it->data(0, Qt::UserRole).toInt());
      refresh_visgroups_trees();
      refresh_all_views();
    }
  });

  // 3. New Objects (Contextual Hammer Object Bar: Primitives for Block Tool / FGD Classes for Entity Tool)
  auto *gb_obj = new QGroupBox("New Objects", panel);
  auto *ol = new QVBoxLayout(gb_obj);
  ol->setContentsMargins(4, 6, 4, 4);
  obj_bar_stack_ = new QStackedWidget();

  // Page 0: Primitives (Block Tool)
  auto *p_prim = new QWidget();
  auto *pl = new QVBoxLayout(p_prim);
  pl->setContentsMargins(0, 0, 0, 0);
  prim_combo_ = new QComboBox();
  prim_combo_->addItems({"block", "wedge", "cylinder", "spike", "sphere", "arch"});
  auto *frow = new QHBoxLayout();
  frow->addWidget(new QLabel("Faces:"));
  prim_faces_spin_ = new QSpinBox();
  prim_faces_spin_->setRange(3, 32);
  prim_faces_spin_->setValue(8);
  frow->addWidget(prim_faces_spin_);
  pl->addWidget(new QLabel("Categories: Primitives"));
  pl->addWidget(prim_combo_);
  pl->addLayout(frow);
  obj_bar_stack_->addWidget(p_prim);

  // Page 1: Point Entities (populated from loaded FGD + standard classes)
  auto *p_ent = new QWidget();
  auto *el = new QVBoxLayout(p_ent);
  el->setContentsMargins(0, 0, 0, 0);
  ent_class_combo_ = new QComboBox();
  ent_class_combo_->setEditable(true);
  QStringList classes = {
      "info_player_start", "light", "light_spot", "light_environment",
      "prop_static", "prop_physics", "prop_dynamic", "env_cubemap",
      "info_overlay", "ambient_generic", "env_fog_controller", "logic_relay",
  };
  for (const auto &[cname, fcls] : doc_.fgd.classes) {
    if (fcls.kind == "PointClass" || fcls.kind == "NPCClass") {
      QString qn = QString::fromStdString(cname);
      if (!classes.contains(qn)) classes.append(qn);
    }
  }
  ent_class_combo_->addItems(classes);
  el->addWidget(new QLabel("Objects (Entity Class):"));
  el->addWidget(ent_class_combo_);
  obj_bar_stack_->addWidget(p_ent);

  ol->addWidget(obj_bar_stack_);
  lay->addWidget(gb_obj);

  connect(prim_combo_, &QComboBox::currentIndexChanged, this, [this](int idx) {
    doc_.active_primitive = static_cast<PrimitiveType>(idx);
  });
  connect(prim_faces_spin_, QOverload<int>::of(&QSpinBox::valueChanged), this, [this](int v) {
    doc_.primitive_faces = v;
  });
  connect(ent_class_combo_, &QComboBox::currentTextChanged, this, [this](const QString &t) {
    doc_.current_entity_class = t.trimmed().toStdString();
  });

  return panel;
}

void MainWindow::setup_menus() {
  auto *m_file = menuBar()->addMenu("Файл / File");
  m_file->addAction("Новая карта / New", QKeySequence::New, this, [this]() {
    doc_.new_map();
    setWindowTitle("Hammer++ Native — [Untitled]");
    refresh_visgroups_trees();
    refresh_all_views();
  });
  m_file->addAction("Открыть VMF / Open...", QKeySequence::Open, this, &MainWindow::open_vmf_dialog);
  m_file->addAction("Сохранить / Save", QKeySequence::Save, this, [this]() { save_vmf_dialog(false); });
  m_file->addAction("Сохранить как / Save As...", QKeySequence::SaveAs, this, [this]() { save_vmf_dialog(true); });
  m_file->addSeparator();
  m_file->addAction("Импорт 3D-меша (.OBJ) в выпуклые браши...", this, &MainWindow::import_obj_dialog);
  m_file->addSeparator();
  m_file->addAction("Компилировать карту / Run Map (F9)...", QKeySequence(Qt::Key_F9), this, [this]() {
    RunMapDialog(&doc_, this).exec();
  });
  m_file->addSeparator();
  m_file->addAction("Выход / Exit", QKeySequence::Quit, this, &QWidget::close);

  auto *m_edit = menuBar()->addMenu("Правка / Edit");
  m_edit->addAction("Отменить / Undo", QKeySequence::Undo, this, [this]() {
    if (doc_.undo()) { refresh_visgroups_trees(); refresh_all_views(); }
  });
  m_edit->addAction("Повторить / Redo", QKeySequence::Redo, this, [this]() {
    if (doc_.redo()) { refresh_visgroups_trees(); refresh_all_views(); }
  });
  m_edit->addSeparator();
  m_edit->addAction("Вырезать / Cut", QKeySequence::Cut, this, [this]() { doc_.cut_selection(); refresh_all_views(); });
  m_edit->addAction("Копировать / Copy", QKeySequence::Copy, this, [this]() { doc_.copy_selection(); });
  m_edit->addAction("Вставить / Paste", QKeySequence::Paste, this, [this]() { doc_.paste_clipboard(); refresh_all_views(); });
  m_edit->addAction("Специальная вставка / Paste Special...", QKeySequence("Ctrl+Shift+V"), this,
                    &MainWindow::open_paste_special_dialog);
  m_edit->addAction("Дублировать / Duplicate", QKeySequence("Ctrl+D"), this, [this]() {
    doc_.duplicate_selection({doc_.grid_size, doc_.grid_size, 0});
    refresh_all_views();
  });
  m_edit->addAction("Удалить / Delete", QKeySequence(Qt::Key_Delete), this, [this]() {
    doc_.delete_selection();
    refresh_visgroups_trees();
    refresh_all_views();
  });
  m_edit->addSeparator();
  m_edit->addAction("Свойства объекта / Properties (Alt+Enter)", QKeySequence("Alt+Return"), this, [this]() {
    ObjectPropertiesDialog dlg(&doc_, this);
    connect(&dlg, &ObjectPropertiesDialog::documentChanged, this, &MainWindow::refresh_all_views);
    dlg.exec();
  });
  m_edit->addAction("Палитра команд / Command Palette (Ctrl+K)", QKeySequence("Ctrl+K"), this,
                    &MainWindow::open_command_palette);

  auto *m_map = menuBar()->addMenu("Карта / Map");
  m_map->addAction("Уменьшить сетку / Smaller Grid ([)", QKeySequence(Qt::Key_BracketLeft), this, [this]() {
    doc_.grid_size = std::max(1.0, doc_.grid_size * 0.5);
    refresh_all_views();
  });
  m_map->addAction("Увеличить сетку / Larger Grid (])", QKeySequence(Qt::Key_BracketRight), this, [this]() {
    doc_.grid_size = std::min(512.0, doc_.grid_size * 2.0);
    refresh_all_views();
  });
  m_map->addSeparator();
  m_map->addAction("Загрузить Portal File (.prt)...", this, [this]() {
    QString p = QFileDialog::getOpenFileName(this, "Load Portal File", "", "Portal Files (*.prt)");
    if (!p.isEmpty() && doc_.load_portal_file(p.toStdString())) refresh_all_views();
  });
  m_map->addAction("Загрузить Pointfile (.lin)...", this, [this]() {
    QString p = QFileDialog::getOpenFileName(this, "Load Pointfile", "", "Pointfiles (*.lin *.pts)");
    if (!p.isEmpty() && doc_.load_pointfile_file(p.toStdString())) refresh_all_views();
  });
  m_map->addAction("Свойства карты / Map Properties (worldspawn)...", this, [this]() {
    MapPropertiesDialog dlg(&doc_, this);
    connect(&dlg, &MapPropertiesDialog::documentChanged, this, &MainWindow::refresh_all_views);
    dlg.exec();
  });
  m_map->addAction("Список энтити / Entity Report...", this, [this]() {
    EntityReportDialog dlg(&doc_, this);
    connect(&dlg, &EntityReportDialog::focusEntityRequested, this, [this](const source_core::Vec3 &pt) {
      view_3d_->focus_on(pt);
      view_top_->center_on(pt);
      view_front_->center_on(pt);
      view_side_->center_on(pt);
      refresh_all_views();
    });
    connect(&dlg, &EntityReportDialog::documentChanged, this, [this]() {
      refresh_visgroups_trees();
      refresh_all_views();
    });
    dlg.exec();
  });
  auto *act_cordon = m_map->addAction("Режим Cordon / Toggle Cordon Bounds");
  act_cordon->setCheckable(true);
  connect(act_cordon, &QAction::toggled, this, [this](bool on) {
    if (on && doc_.has_selection()) {
      auto sb = doc_.selection_bounds();
      if (sb.valid()) {
        doc_.cordon_box = {{sb.mins.x - 256, sb.mins.y - 256, sb.mins.z - 256},
                           {sb.maxs.x + 256, sb.maxs.y + 256, sb.maxs.z + 256}};
      }
    }
    doc_.cordon_active = on;
    doc_.mark_geometry_dirty();
    refresh_all_views();
  });
  m_map->addSeparator();
  m_map->addAction("Проверка проблем / Check For Problems (Alt+P)...", QKeySequence("Alt+P"), this, [this]() {
    CheckProblemsDialog(&doc_, this).exec();
  });

  auto *m_tools = menuBar()->addMenu("Инструменты / Tools");
  m_tools->addAction("Браузер текстур / Texture Browser...", this, [this]() {
    TextureBrowserDialog dlg(&doc_, doc_.current_material, this);
    if (dlg.exec() == QDialog::Accepted && !dlg.selected_material().empty()) {
      doc_.current_material = dlg.selected_material();
      mat_edit_->setText(QString::fromStdString(doc_.current_material));
      update_texture_preview();
    }
  });
  m_tools->addAction("3D Браузер моделей / Model Browser (.MDL)...", this, [this]() {
    ModelBrowserDialog dlg(&doc_, "", this);
    if (dlg.exec() == QDialog::Accepted && !dlg.selected_model().empty()) {
      // If a prop entity is selected, update its model; otherwise place prop_static in front of camera!
      bool updated = false;
      for (auto &e : doc_.entities) {
        if (!e.is_brush_entity && e.selected) {
          doc_.push_undo("Assign Model");
          e.set_prop("model", dlg.selected_model());
          updated = true;
        }
      }
      if (!updated) {
        doc_.push_undo("Place prop_static");
        doc_.clear_selection();
        int ei = doc_.create_point_entity("prop_static", doc_.snap_vec(doc_.cam_pos + source_core::Vec3{128, 0, -32}));
        if (ei >= 0) {
          doc_.entities[static_cast<size_t>(ei)].set_prop("model", dlg.selected_model());
          doc_.entities[static_cast<size_t>(ei)].selected = true;
        }
      }
      doc_.mark_geometry_dirty();
      refresh_visgroups_trees();
      refresh_all_views();
    }
  });
  m_tools->addSeparator();
  m_tools->addAction("Трансформация / Transform (Ctrl+M)...", QKeySequence("Ctrl+M"), this,
                     &MainWindow::open_transform_dialog);
  m_tools->addAction("Отразить по X / Flip Horizontal (Ctrl+L)", QKeySequence("Ctrl+L"), this, [this]() {
    doc_.flip_selection(0); refresh_all_views();
  });
  m_tools->addAction("Отразить по Y / Flip Vertical (Ctrl+I)", QKeySequence("Ctrl+I"), this, [this]() {
    doc_.flip_selection(1); refresh_all_views();
  });
  m_tools->addSeparator();
  m_tools->addAction("Полый браш / Make Hollow...", this, &MainWindow::open_hollow_dialog);
  m_tools->addAction("Вырезать / CSG Carve (Ctrl+Shift+C)", QKeySequence("Ctrl+Shift+C"), this, [this]() {
    int n = doc_.carve_selection();
    statusBar()->showMessage(QString("CSG Carve: %1 разрезов").arg(n), 3500);
    refresh_all_views();
  });
  m_tools->addSeparator();
  m_tools->addAction("Привязать к Entity / Tie to Entity (Ctrl+T)", QKeySequence("Ctrl+T"), this, [this]() {
    bool ok = false;
    QString cls = QInputDialog::getText(this, "Tie to Entity", "Brush Entity Class:",
                                        QLineEdit::Normal, "func_detail", &ok);
    if (ok && !cls.trimmed().isEmpty()) {
      doc_.tie_selection_to_entity(cls.trimmed().toStdString());
      refresh_visgroups_trees();
      refresh_all_views();
    }
  });
  m_tools->addAction("Вернуть в мир / Move to World (Ctrl+Shift+W)", QKeySequence("Ctrl+Shift+W"), this, [this]() {
    doc_.move_selection_to_world();
    refresh_visgroups_trees();
    refresh_all_views();
  });

  auto *m_view = menuBar()->addMenu("Вид / View");
  m_view->addAction("3D Shaded Textured", this, [this]() { view_3d_->set_render_mode(RenderMode3D::TexturedShaded); });
  m_view->addAction("3D Lighting Preview (GLSL Lights)", this, [this]() { view_3d_->set_render_mode(RenderMode3D::TexturedLit); });
  m_view->addAction("3D Lightmap Grid", this, [this]() { view_3d_->set_render_mode(RenderMode3D::LightmapGrid); });
  m_view->addAction("3D Flat", this, [this]() { view_3d_->set_render_mode(RenderMode3D::Flat); });
  m_view->addAction("3D Wireframe", this, [this]() { view_3d_->set_render_mode(RenderMode3D::Wireframe); });
  m_view->addSeparator();
  m_view->addAction("Развернуть/Свернуть 3D (Shift+Z)", QKeySequence("Shift+Z"), this, [this]() {
    maximized_3d_ = !maximized_3d_;
    view_top_->setVisible(!maximized_3d_);
    split_bot_->setVisible(!maximized_3d_);
  });
  m_view->addAction("Сфокусировать на выделении (Ctrl+E)", QKeySequence("Ctrl+E"), this, [this]() {
    source_core::BBox bb = doc_.has_selection() ? doc_.selection_bounds() : source_core::BBox{{-512,-512,-64},{512,512,256}};
    if (bb.valid()) {
      view_3d_->focus_on(bb.center());
      view_top_->frame_bounds(bb);
      view_front_->frame_bounds(bb);
      view_side_->frame_bounds(bb);
    }
  });
  m_view->addAction("Перейти к координатам / Go to Coordinates...", QKeySequence("Ctrl+Shift+G"), this,
                    &MainWindow::open_goto_coords_dialog);
  m_view->addSeparator();
  m_view->addAction("Скрыть выделенное / QuickHide (H)", QKeySequence(Qt::Key_H), this, [this]() {
    doc_.hide_selection(); refresh_all_views();
  });
  m_view->addAction("Скрыть невыделенное (Ctrl+H)", QKeySequence("Ctrl+H"), this, [this]() {
    doc_.hide_unselected(); refresh_all_views();
  });
  m_view->addAction("Показать всё / Unhide All (U)", QKeySequence(Qt::Key_U), this, [this]() {
    doc_.unhide_all(); refresh_all_views();
  });
}

void MainWindow::setup_toolbars() {
  // 1. Classic Left Compact Icon-Only MapTools Bar (34px wide — authentic Hammer++!)
  auto *tb = addToolBar("MapTools");
  addToolBar(Qt::LeftToolBarArea, tb);
  tb->setOrientation(Qt::Vertical);
  tb->setMovable(false);
  tb->setIconSize(QSize(22, 22));
  tb->setToolButtonStyle(Qt::ToolButtonIconOnly);

  auto *grp = new QActionGroup(this);
  grp->setExclusive(true);

  auto add_tool = [&](const char *icon_id, const QString &tip, const QKeySequence &key, ToolMode m) {
    auto *act = tb->addAction(make_hammer_icon(icon_id), "");
    act->setToolTip(tip);
    act->setShortcut(key);
    act->setCheckable(true);
    grp->addAction(act);
    connect(act, &QAction::triggered, this, [this, m]() {
      if (m == ToolMode::Clip && doc_.active_tool == ToolMode::Clip) {
        doc_.clip_keep_mode = static_cast<ClipKeepMode>((static_cast<int>(doc_.clip_keep_mode) + 1) % 3);
      }
      set_active_tool(m);
    });
    if (m == ToolMode::Select) act->setChecked(true);
  };

  add_tool("select", "Selection Tool (Shift+S) — выделение, рамка, Resize/Rotate/Skew, 3D-гизмо", QKeySequence("Shift+S"), ToolMode::Select);
  add_tool("magnify", "Magnify Tool (Shift+G) — зум в 2D (ЛКМ приблизить / ПКМ отдалить)", QKeySequence("Shift+G"), ToolMode::Magnify);
  add_tool("camera", "Camera Tool (Shift+C) — перемещение 3D-камеры в 2D и полёт в 3D", QKeySequence("Shift+C"), ToolMode::Camera);
  add_tool("entity", "Entity Tool (Shift+E) — размещение энтити", QKeySequence("Shift+E"), ToolMode::Entity);
  add_tool("block", "Block Tool (Shift+B) — создание брашей/примитивов (block/cylinder/arch/wedge/sphere) + Enter", QKeySequence("Shift+B"), ToolMode::Block);
  add_tool("texture", "Toggle Texture Application (Shift+A) — покраска граней (Alt+ЛКМ пипетка)", QKeySequence("Shift+A"), ToolMode::TextureApply);
  add_tool("decal", "Apply Decals (Shift+D)", QKeySequence("Shift+D"), ToolMode::Decal);
  add_tool("overlay", "Apply Overlays (Shift+O)", QKeySequence("Shift+O"), ToolMode::Overlay);
  add_tool("clip", "Clipping Tool (Shift+X) — CSG-разрез плоскостью (Shift+X цикл сторон, Enter применить)", QKeySequence("Shift+X"), ToolMode::Clip);
  add_tool("vertex", "Vertex Tool (Shift+V)", QKeySequence("Shift+V"), ToolMode::Vertex);

  // 2. Top MapView + MapOperations Compact Icon Bar
  auto *top_tb = addToolBar("MapOperations");
  top_tb->setIconSize(QSize(20, 20));
  top_tb->setToolButtonStyle(Qt::ToolButtonIconOnly);

  top_tb->addAction(make_hammer_icon("open"), "Open VMF (Ctrl+O)", this, &MainWindow::open_vmf_dialog);
  top_tb->addAction(make_hammer_icon("save"), "Save VMF (Ctrl+S)", this, [this]() { save_vmf_dialog(false); });
  top_tb->addSeparator();
  top_tb->addAction(make_hammer_icon("undo"), "Undo (Ctrl+Z)", this, [this]() {
    if (doc_.undo()) { refresh_visgroups_trees(); refresh_all_views(); }
  });
  top_tb->addAction(make_hammer_icon("redo"), "Redo (Ctrl+Y)", this, [this]() {
    if (doc_.redo()) { refresh_visgroups_trees(); refresh_all_views(); }
  });
  top_tb->addSeparator();

  auto *act_grid = top_tb->addAction(make_hammer_icon("grid"), "Toggle 2D Grid");
  act_grid->setCheckable(true); act_grid->setChecked(true);
  connect(act_grid, &QAction::toggled, this, [this](bool on) { doc_.show_2d_grid = on; refresh_all_views(); });

  top_tb->addAction(make_hammer_icon("grid_down"), "Smaller Grid ([)", this, [this]() {
    doc_.grid_size = std::max(1.0, doc_.grid_size * 0.5); refresh_all_views();
  });
  top_tb->addAction(make_hammer_icon("grid_up"), "Larger Grid (])", this, [this]() {
    doc_.grid_size = std::min(512.0, doc_.grid_size * 2.0); refresh_all_views();
  });

  auto *act_tlock = top_tb->addAction(make_hammer_icon("texlock"), "Toggle Texture Lock");
  act_tlock->setCheckable(true); act_tlock->setChecked(true);
  connect(act_tlock, &QAction::toggled, this, [this](bool on) { doc_.texture_lock = on; });

  top_tb->addSeparator();
  top_tb->addAction(make_hammer_icon("carve"), "CSG Carve (Ctrl+Shift+C)", this, [this]() {
    int n = doc_.carve_selection();
    statusBar()->showMessage(QString("Carved %1 cut(s)").arg(n), 3000);
    refresh_all_views();
  });
  top_tb->addAction(make_hammer_icon("hollow"), "Make Hollow...", this, &MainWindow::open_hollow_dialog);
  top_tb->addAction(make_hammer_icon("hide"), "QuickHide Selected (H)", this, [this]() {
    doc_.hide_selection(); refresh_all_views();
  });
  top_tb->addAction(make_hammer_icon("unhide"), "Unhide All (U)", this, [this]() {
    doc_.unhide_all(); refresh_all_views();
  });
  top_tb->addSeparator();

  auto *act_models = top_tb->addAction(make_hammer_icon("models"), "Toggle 3D .MDL Models");
  act_models->setCheckable(true); act_models->setChecked(true);
  connect(act_models, &QAction::toggled, this, [this](bool on) { doc_.show_models = on; refresh_all_views(); });

  auto *act_helpers = top_tb->addAction(make_hammer_icon("helpers"), "Toggle Entity Helpers & I/O Links");
  act_helpers->setCheckable(true); act_helpers->setChecked(true);
  connect(act_helpers, &QAction::toggled, this, [this](bool on) {
    doc_.show_helpers = on; doc_.show_io_links = on; refresh_all_views();
  });

  top_tb->addSeparator();
  top_tb->addAction(make_hammer_icon("obj"), "Import Blender Mesh (.OBJ) as Convex Brushes", this,
                    &MainWindow::import_obj_dialog);
  top_tb->addAction(make_hammer_icon("check"), "Check For Problems (Alt+P)", this, [this]() {
    CheckProblemsDialog(&doc_, this).exec();
  });
  top_tb->addAction(make_hammer_icon("run"), "Run Map / Compile (F9)", this, [this]() {
    RunMapDialog(&doc_, this).exec();
  });

  top_tb->addSeparator();
  auto *mode_combo = new QComboBox();
  mode_combo->addItems({"3D Shaded Textured", "3D Lighting Preview", "3D Flat", "3D Wireframe", "3D Lightmap Grid"});
  mode_combo->setFixedWidth(145);
  connect(mode_combo, &QComboBox::currentIndexChanged, this, [this](int idx) {
    view_3d_->set_render_mode(static_cast<RenderMode3D>(idx));
  });
  top_tb->addWidget(mode_combo);
}

void MainWindow::show_viewport_context_menu(const QPoint &global_pos) {
  QMenu menu(this);
  bool has_sel = doc_.has_selection();
  menu.addAction("Cut (Ctrl+X)", this, [this]() { doc_.cut_selection(); refresh_all_views(); })->setEnabled(has_sel);
  menu.addAction("Copy (Ctrl+C)", this, [this]() { doc_.copy_selection(); })->setEnabled(has_sel);
  menu.addAction("Paste (Ctrl+V)", this, [this]() { doc_.paste_clipboard(); refresh_all_views(); })->setEnabled(doc_.has_clipboard());
  menu.addAction("Delete (Del)", this, [this]() { doc_.delete_selection(); refresh_visgroups_trees(); refresh_all_views(); })->setEnabled(has_sel);
  menu.addSeparator();
  menu.addAction("Transform... (Ctrl+M)", this, &MainWindow::open_transform_dialog)->setEnabled(has_sel);
  menu.addAction("Flip Horizontal (Ctrl+L)", this, [this]() { doc_.flip_selection(0); refresh_all_views(); })->setEnabled(has_sel);
  menu.addAction("Flip Vertical (Ctrl+I)", this, [this]() { doc_.flip_selection(1); refresh_all_views(); })->setEnabled(has_sel);
  menu.addSeparator();
  menu.addAction("Tie to Entity... (Ctrl+T)", this, [this]() {
    bool ok = false;
    QString cls = QInputDialog::getText(this, "Tie to Entity", "Brush Entity Class:", QLineEdit::Normal, "func_detail", &ok);
    if (ok && !cls.trimmed().isEmpty()) {
      doc_.tie_selection_to_entity(cls.trimmed().toStdString());
      refresh_visgroups_trees(); refresh_all_views();
    }
  })->setEnabled(has_sel);
  menu.addAction("Move to World (Ctrl+Shift+W)", this, [this]() {
    doc_.move_selection_to_world(); refresh_visgroups_trees(); refresh_all_views();
  })->setEnabled(has_sel);
  menu.addAction("Make Hollow...", this, &MainWindow::open_hollow_dialog)->setEnabled(has_sel);
  menu.addAction("CSG Carve (Ctrl+Shift+C)", this, [this]() { doc_.carve_selection(); refresh_all_views(); })->setEnabled(has_sel);
  menu.addSeparator();
  menu.addAction("Center 3D View on Selection (Ctrl+E)", this, [this]() {
    if (doc_.has_selection()) view_3d_->focus_on(doc_.selection_bounds().center());
  })->setEnabled(has_sel);
  menu.addAction("Hide Selected (H)", this, [this]() { doc_.hide_selection(); refresh_all_views(); })->setEnabled(has_sel);
  menu.addAction("Unhide All (U)", this, [this]() { doc_.unhide_all(); refresh_all_views(); });
  menu.addSeparator();
  menu.addAction("Properties (Alt+Enter)", this, [this]() {
    ObjectPropertiesDialog dlg(&doc_, this);
    connect(&dlg, &ObjectPropertiesDialog::documentChanged, this, &MainWindow::refresh_all_views);
    dlg.exec();
  })->setEnabled(has_sel);
  menu.exec(global_pos);
}

void MainWindow::refresh_visgroups_trees() {
  auto_vg_tree_->blockSignals(true);
  auto_vg_tree_->clear();
  std::map<std::string, QTreeWidgetItem *> folders;
  for (const auto &[name, vis] : doc_.auto_visgroups) {
    size_t cnt = doc_.count_auto_visgroup(name);
    auto slash = name.find('/');
    QTreeWidgetItem *parent_item = nullptr;
    QString leaf_label = QString("%1 (%2)").arg(QString::fromStdString(name)).arg(cnt);
    if (slash != std::string::npos) {
      std::string dir = name.substr(0, slash);
      leaf_label = QString("%1 (%2)").arg(QString::fromStdString(name.substr(slash + 1))).arg(cnt);
      if (!folders.count(dir)) {
        auto *fi = new QTreeWidgetItem(auto_vg_tree_, {QString::fromStdString(dir)});
        fi->setExpanded(true);
        folders[dir] = fi;
      }
      parent_item = folders[dir];
    }
    auto *it = parent_item ? new QTreeWidgetItem(parent_item, {leaf_label})
                           : new QTreeWidgetItem(auto_vg_tree_, {leaf_label});
    it->setCheckState(0, vis ? Qt::Checked : Qt::Unchecked);
    it->setData(0, Qt::UserRole, QString::fromStdString(name));
  }
  auto_vg_tree_->blockSignals(false);

  user_vg_tree_->blockSignals(true);
  user_vg_tree_->clear();
  for (const auto &ug : doc_.user_visgroups) {
    size_t cnt = doc_.count_user_visgroup(ug.id);
    auto *it = new QTreeWidgetItem(user_vg_tree_,
                                   {QString("%1 (%2)").arg(QString::fromStdString(ug.name)).arg(cnt)});
    it->setCheckState(0, ug.visible ? Qt::Checked : Qt::Unchecked);
    it->setData(0, Qt::UserRole, ug.id);
  }
  user_vg_tree_->blockSignals(false);
}

void MainWindow::update_texture_preview() {
  QImage th = view_3d_->get_material_thumbnail(doc_.current_material);
  if (!th.isNull()) {
    mat_thumb_->setPixmap(QPixmap::fromImage(th).scaled(88, 88, Qt::KeepAspectRatio, Qt::SmoothTransformation));
  }
}

void MainWindow::set_active_tool(ToolMode mode) {
  doc_.active_tool = mode;
  doc_.has_block_preview = false;
  if (mode != ToolMode::Clip) doc_.has_clip_preview = false;
  if (mode != ToolMode::TextureApply) {
    doc_.disp_brush_mode = DispBrushMode::None;
    doc_.has_disp_cursor = false;
    if (face_edit_dlg_ && face_edit_dlg_->isVisible()) face_edit_dlg_->hide();
  } else {
    if (!face_edit_dlg_) {
      face_edit_dlg_ = new FaceEditDialog(&doc_, this);
      connect(face_edit_dlg_, &FaceEditDialog::documentChanged, this, [this]() {
        refresh_visgroups_trees();
        refresh_all_views();
      });
      connect(face_edit_dlg_, &FaceEditDialog::dialogClosed, this, [this]() {
        doc_.active_tool = ToolMode::Select;
        doc_.mark_selection_dirty();
        refresh_all_views();
      });
    }
    face_edit_dlg_->refresh_from_selection();
    face_edit_dlg_->show();
    face_edit_dlg_->raise();
  }
  if (mode == ToolMode::Vertex) {
    doc_.rebuild_vertex_handles();
  }
  if (obj_bar_stack_) {
    obj_bar_stack_->setCurrentIndex(mode == ToolMode::Entity ? 1 : 0);
  }
  doc_.mark_selection_dirty();
  refresh_all_views();
}

void MainWindow::refresh_all_views() {
  view_3d_->update();
  view_top_->update();
  view_front_->update();
  view_side_->update();
  refresh_status_bar();
}

void MainWindow::refresh_status_bar() {
  static const char *kTools[] = {
      "Select", "Magnify", "Camera", "Entity", "Block",
      "Face Edit", "Decal", "Overlay", "Clip", "Vertex",
  };
  status_tool_->setText(QString(" %1 ").arg(kTools[static_cast<int>(doc_.active_tool)]));
  status_grid_->setText(QString(" Snap: %1  Grid: %2 ")
                            .arg(doc_.snap_to_grid ? "On" : "Off")
                            .arg(doc_.grid_size));
  if (doc_.has_selection()) {
    auto sz = doc_.selection_bounds().size();
    status_sel_->setText(QString(" %1 sel: %2w x %3l x %4h ")
                             .arg(doc_.selected_count())
                             .arg(std::round(sz.x))
                             .arg(std::round(sz.y))
                             .arg(std::round(sz.z)));
  } else {
    status_sel_->setText(QString(" Solids: %1 | Ents: %2 ").arg(doc_.solids.size()).arg(doc_.entities.size()));
  }
}

void MainWindow::open_vmf_dialog() {
  QString path = QFileDialog::getOpenFileName(this, "Открыть VMF", "", "Valve Map Files (*.vmf)");
  if (path.isEmpty()) return;
  std::string err;
  if (!doc_.load_vmf(path.toStdString(), &err)) {
    QMessageBox::critical(this, "Ошибка загрузки VMF", QString::fromStdString(err));
    return;
  }
  setWindowTitle(QString("Hammer++ Native — %1").arg(path));
  source_core::BBox wb;
  for (const auto &s : doc_.solids) {
    auto sb = s.bounds();
    if (sb.valid()) { wb.expand(sb.mins); wb.expand(sb.maxs); }
  }
  if (wb.valid()) {
    doc_.cam_pos = wb.center() + source_core::Vec3{-420, -420, 280};
    view_top_->frame_bounds(wb);
    view_front_->frame_bounds(wb);
    view_side_->frame_bounds(wb);
  }
  refresh_visgroups_trees();
  refresh_all_views();
}

void MainWindow::save_vmf_dialog(bool save_as) {
  QString path = QString::fromStdString(doc_.file_path);
  if (save_as || path.isEmpty()) {
    path = QFileDialog::getSaveFileName(this, "Сохранить VMF", path, "Valve Map Files (*.vmf)");
    if (path.isEmpty()) return;
    if (!path.endsWith(".vmf", Qt::CaseInsensitive)) path += ".vmf";
  }
  std::string err;
  if (!doc_.save_vmf(path.toStdString(), &err)) {
    QMessageBox::critical(this, "Ошибка сохранения VMF", QString::fromStdString(err));
    return;
  }
  setWindowTitle(QString("Hammer++ Native — %1").arg(path));
  statusBar()->showMessage("Сохранено: " + path, 3000);
}

void MainWindow::import_obj_dialog() {
  QString path = QFileDialog::getOpenFileName(this, "Импорт OBJ-меша в выпуклые Source-браши", "",
                                              "Wavefront OBJ (*.obj)");
  if (path.isEmpty()) return;
  MeshToBrushOptions opts{};
  opts.material = doc_.current_material;
  opts.grid_snap = std::min(1.0, doc_.grid_size);
  std::vector<source_core::BrushSolid> brushes;
  std::string err;
  if (!import_obj_as_brushes(path.toStdString(), opts, brushes, &err)) {
    QMessageBox::warning(this, "Ошибка импорта OBJ", QString::fromStdString(err));
    return;
  }
  size_t cnt = brushes.size();
  doc_.add_imported_brushes(std::move(brushes), "OBJ Import");
  refresh_visgroups_trees();
  refresh_all_views();
  statusBar()->showMessage(QString("Импортировано %1 выпуклых Source-брашей из OBJ!").arg(cnt), 5000);
}

void MainWindow::open_transform_dialog() {
  if (!doc_.has_selection()) return;
  TransformDialog dlg(&doc_, this);
  connect(&dlg, &TransformDialog::documentChanged, this, &MainWindow::refresh_all_views);
  dlg.exec();
}

void MainWindow::open_hollow_dialog() {
  if (!doc_.has_selection()) return;
  bool ok = false;
  double t = QInputDialog::getDouble(this, "Make Hollow",
                                     "Толщина стен (отрицательное = наружу):", -16.0, -512.0, 512.0, 1, &ok);
  if (ok) {
    int n = doc_.make_hollow(t);
    statusBar()->showMessage(QString("Make Hollow: создано %1 стен").arg(n), 3500);
    refresh_visgroups_trees();
    refresh_all_views();
  }
}

void MainWindow::open_paste_special_dialog() {
  if (!doc_.has_clipboard()) doc_.copy_selection();
  if (!doc_.has_clipboard()) return;
  PasteSpecialDialog dlg(&doc_, this);
  connect(&dlg, &PasteSpecialDialog::documentChanged, this, [this]() {
    refresh_visgroups_trees();
    refresh_all_views();
  });
  dlg.exec();
}

void MainWindow::open_goto_coords_dialog() {
  bool ok = false;
  QString txt = QInputDialog::getText(this, "Go to Coordinates (Ctrl+Shift+G)",
                                      "Координаты (X Y Z):", QLineEdit::Normal, "0 0 64", &ok);
  if (!ok || txt.trimmed().isEmpty()) return;
  QStringList parts = txt.trimmed().split(' ', Qt::SkipEmptyParts);
  if (parts.size() >= 3) {
    source_core::Vec3 pt{parts[0].toDouble(), parts[1].toDouble(), parts[2].toDouble()};
    view_3d_->focus_on(pt);
    view_top_->center_on(pt);
    view_front_->center_on(pt);
    view_side_->center_on(pt);
  }
}

void MainWindow::open_command_palette() {
  std::vector<CommandPaletteDialog::Entry> entries = {
      {"Браузер текстур / Texture Browser", "", [this]() {
         TextureBrowserDialog dlg(&doc_, doc_.current_material, this);
         if (dlg.exec() == QDialog::Accepted && !dlg.selected_material().empty()) {
           doc_.current_material = dlg.selected_material();
           mat_edit_->setText(QString::fromStdString(doc_.current_material));
           update_texture_preview();
         }
       }},
      {"3D Браузер моделей / Model Browser (.MDL)", "", [this]() {
         ModelBrowserDialog dlg(&doc_, "", this);
         if (dlg.exec() == QDialog::Accepted && !dlg.selected_model().empty()) {
           doc_.push_undo("Place prop_static");
           int ei = doc_.create_point_entity("prop_static", doc_.snap_vec(doc_.cam_pos + source_core::Vec3{128, 0, -32}));
           if (ei >= 0) doc_.entities[static_cast<size_t>(ei)].set_prop("model", dlg.selected_model());
           doc_.mark_geometry_dirty();
           refresh_visgroups_trees(); refresh_all_views();
         }
       }},
      {"Entity Report (Список энтити)", "", [this]() {
         EntityReportDialog dlg(&doc_, this);
         connect(&dlg, &EntityReportDialog::focusEntityRequested, this, [this](const source_core::Vec3 &pt) {
           view_3d_->focus_on(pt); view_top_->center_on(pt);
           view_front_->center_on(pt); view_side_->center_on(pt);
           refresh_all_views();
         });
         dlg.exec();
       }},
      {"Map Properties (worldspawn / skybox)", "", [this]() {
         MapPropertiesDialog dlg(&doc_, this);
         connect(&dlg, &MapPropertiesDialog::documentChanged, this, &MainWindow::refresh_all_views);
         dlg.exec();
       }},
      {"Paste Special (Массив копий)", "Ctrl+Shift+V", [this]() { open_paste_special_dialog(); }},
      {"Go to Coordinates", "Ctrl+Shift+G", [this]() { open_goto_coords_dialog(); }},
      {"Run Map / Compile", "F9", [this]() { RunMapDialog(&doc_, this).exec(); }},
      {"Check For Problems", "Alt+P", [this]() { CheckProblemsDialog(&doc_, this).exec(); }},
      {"Object Properties", "Alt+Enter", [this]() {
         ObjectPropertiesDialog dlg(&doc_, this);
         connect(&dlg, &ObjectPropertiesDialog::documentChanged, this, &MainWindow::refresh_all_views);
         dlg.exec();
       }},
      {"Transform (Move / Rotate / Scale)", "Ctrl+M", [this]() { open_transform_dialog(); }},
      {"Make Hollow", "", [this]() { open_hollow_dialog(); }},
      {"CSG Carve", "Ctrl+Shift+C", [this]() { doc_.carve_selection(); refresh_all_views(); }},
      {"Import 3D Mesh (.OBJ) as Convex Brushes", "", [this]() { import_obj_dialog(); }},
      {"Tie to Entity (func_detail)", "Ctrl+T", [this]() {
         doc_.tie_selection_to_entity("func_detail"); refresh_visgroups_trees(); refresh_all_views();
       }},
      {"Move to World", "Ctrl+Shift+W", [this]() {
         doc_.move_selection_to_world(); refresh_visgroups_trees(); refresh_all_views();
       }},
      {"3D Mode: Lighting Preview", "", [this]() { view_3d_->set_render_mode(RenderMode3D::TexturedLit); }},
      {"3D Mode: Lightmap Grid", "", [this]() { view_3d_->set_render_mode(RenderMode3D::LightmapGrid); }},
      {"3D Mode: Shaded Textured", "", [this]() { view_3d_->set_render_mode(RenderMode3D::TexturedShaded); }},
      {"3D Mode: Wireframe", "", [this]() { view_3d_->set_render_mode(RenderMode3D::Wireframe); }},
      {"QuickHide Selected", "H", [this]() { doc_.hide_selection(); refresh_all_views(); }},
      {"Unhide All", "U", [this]() { doc_.unhide_all(); refresh_all_views(); }},
  };
  CommandPaletteDialog dlg(entries, this);
  dlg.exec();
}

}  // namespace hammer
