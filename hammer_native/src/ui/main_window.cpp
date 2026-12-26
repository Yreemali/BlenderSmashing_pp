#include "ui/main_window.hpp"

#include "geom/mesh_to_brush.hpp"
#include "ui/dialogs.hpp"

#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QDockWidget>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QMenuBar>
#include <QMessageBox>
#include <QPushButton>
#include <QStatusBar>
#include <QTabWidget>
#include <QToolBar>
#include <QVBoxLayout>

namespace hammer {

MainWindow::MainWindow(const std::string &initial_vmf, QWidget *parent) : QMainWindow(parent) {
  setWindowTitle("Hammer++ Native (Source C++20 Clean-Room Editor)");
  resize(1440, 900);
  apply_dark_hammer_theme();

  // Classic Hammer 2x2 4-Viewport layout: 3D (TL), Top X/Y (TR), Front X/Z (BL), Side Y/Z (BR)
  view_3d_ = new Viewport3D(&doc_, this);
  view_top_ = new Viewport2D(&doc_, OrthoViewType::TopXY, this);
  view_front_ = new Viewport2D(&doc_, OrthoViewType::FrontXZ, this);
  view_side_ = new Viewport2D(&doc_, OrthoViewType::SideYZ, this);

  split_top_ = new QSplitter(Qt::Horizontal, this);
  split_top_->addWidget(view_3d_);
  split_top_->addWidget(view_top_);
  split_top_->setSizes({700, 500});

  split_bot_ = new QSplitter(Qt::Horizontal, this);
  split_bot_->addWidget(view_front_);
  split_bot_->addWidget(view_side_);
  split_bot_->setSizes({700, 500});

  split_main_ = new QSplitter(Qt::Vertical, this);
  split_main_->addWidget(split_top_);
  split_main_->addWidget(split_bot_);
  split_main_->setSizes({520, 360});
  setCentralWidget(split_main_);

  auto wire_vp = [this](auto *vp) {
    connect(vp, &std::remove_pointer_t<decltype(vp)>::documentChanged, this, &MainWindow::refresh_all_views);
    connect(vp, &std::remove_pointer_t<decltype(vp)>::selectionChanged, this, &MainWindow::refresh_all_views);
    connect(vp, &std::remove_pointer_t<decltype(vp)>::statusMessage, this,
            [this](const QString &m) { statusBar()->showMessage(m, 4000); });
  };
  wire_vp(view_3d_);
  wire_vp(view_top_);
  wire_vp(view_front_);
  wire_vp(view_side_);

  setup_menus();
  setup_toolbars();
  setup_docks();

  status_tool_ = new QLabel();
  status_sel_ = new QLabel();
  status_grid_ = new QLabel();
  statusBar()->addPermanentWidget(status_tool_);
  statusBar()->addPermanentWidget(status_sel_);
  statusBar()->addPermanentWidget(status_grid_);

  if (!initial_vmf.empty()) {
    std::string err;
    if (doc_.load_vmf(initial_vmf, &err)) {
      setWindowTitle(QString("Hammer++ Native — %1").arg(QString::fromStdString(initial_vmf)));
    } else {
      statusBar()->showMessage(QString("Failed to load VMF: %1").arg(QString::fromStdString(err)), 6000);
    }
  }

  refresh_visgroups_tree();
  refresh_all_views();
}

void MainWindow::apply_dark_hammer_theme() {
  qApp->setStyleSheet(R"(
    QMainWindow, QDialog, QWidget { background: #1e2128; color: #dde3ec; font-size: 12px; }
    QMenuBar { background: #171a20; color: #dde3ec; border-bottom: 1px solid #2c313c; }
    QMenuBar::item:selected, QMenu::item:selected { background: #2d5a88; }
    QMenu { background: #1c1f26; border: 1px solid #353b48; }
    QToolBar { background: #191c22; border: 1px solid #2c313c; spacing: 4px; padding: 3px; }
    QToolButton { background: #242832; border: 1px solid #343a47; border-radius: 3px; padding: 5px 7px; color: #e2e8f0; }
    QToolButton:checked { background: #2d629c; border-color: #5ca2ef; color: #ffffff; }
    QToolButton:hover { background: #2e3442; }
    QDockWidget::title { background: #171a20; padding: 5px; font-weight: bold; border-bottom: 1px solid #2c313c; }
    QTreeWidget, QListWidget, QTableWidget, QLineEdit, QComboBox, QPlainTextEdit {
      background: #14171c; border: 1px solid #323846; color: #e2e8f0;
    }
    QPushButton { background: #2a3140; border: 1px solid #3d465a; border-radius: 3px; padding: 5px 10px; }
    QPushButton:hover { background: #364055; }
    QStatusBar { background: #15181e; border-top: 1px solid #2c313c; }
  )");
}

void MainWindow::setup_menus() {
  // File menu
  auto *m_file = menuBar()->addMenu("Файл / File");
  m_file->addAction("Новая карта / New", QKeySequence::New, this, [this]() {
    doc_.new_map();
    setWindowTitle("Hammer++ Native — [Untitled]");
    refresh_visgroups_tree();
    refresh_all_views();
  });
  m_file->addAction("Открыть VMF / Open...", QKeySequence::Open, this, &MainWindow::open_vmf_dialog);
  m_file->addAction("Сохранить / Save", QKeySequence::Save, this, [this]() { save_vmf_dialog(false); });
  m_file->addAction("Сохранить как / Save As...", QKeySequence::SaveAs, this, [this]() { save_vmf_dialog(true); });
  m_file->addSeparator();
  m_file->addAction("Импорт 3D-меша (.OBJ) в выпуклые браши...", this, &MainWindow::import_obj_dialog);
  m_file->addSeparator();
  m_file->addAction("Компилировать карту / Run Map (F9)...", QKeySequence(Qt::Key_F9), this, [this]() {
    RunMapDialog dlg(&doc_, this);
    dlg.exec();
  });
  m_file->addSeparator();
  m_file->addAction("Выход / Exit", QKeySequence::Quit, this, &QWidget::close);

  // Edit menu
  auto *m_edit = menuBar()->addMenu("Правка / Edit");
  m_edit->addAction("Отменить / Undo", QKeySequence::Undo, this, [this]() {
    if (doc_.undo()) { refresh_visgroups_tree(); refresh_all_views(); }
  });
  m_edit->addAction("Повторить / Redo", QKeySequence::Redo, this, [this]() {
    if (doc_.redo()) { refresh_visgroups_tree(); refresh_all_views(); }
  });
  m_edit->addSeparator();
  m_edit->addAction("Дублировать / Duplicate", QKeySequence("Ctrl+D"), this, [this]() {
    doc_.duplicate_selection({doc_.grid_size, doc_.grid_size, 0});
    refresh_all_views();
  });
  m_edit->addAction("Удалить / Delete", QKeySequence(Qt::Key_Delete), this, [this]() {
    doc_.delete_selection();
    refresh_all_views();
  });
  m_edit->addSeparator();
  m_edit->addAction("Свойства объекта / Properties", QKeySequence("Alt+Return"), this, [this]() {
    ObjectPropertiesDialog dlg(&doc_, this);
    connect(&dlg, &ObjectPropertiesDialog::documentChanged, this, &MainWindow::refresh_all_views);
    dlg.exec();
  });
  m_edit->addAction("Палитра команд / Command Palette", QKeySequence("Ctrl+K"), this,
                    &MainWindow::open_command_palette);

  // Map / Tools menu
  auto *m_map = menuBar()->addMenu("Карта / Map");
  m_map->addAction("Привязать к Entity / Tie to Entity (Ctrl+T)", QKeySequence("Ctrl+T"), this, [this]() {
    bool ok = false;
    QString cls = QInputDialog::getText(this, "Tie to Entity", "Brush Entity Class:",
                                        QLineEdit::Normal, "func_detail", &ok);
    if (ok && !cls.trimmed().isEmpty()) {
      doc_.tie_selection_to_entity(cls.trimmed().toStdString());
      refresh_visgroups_tree();
      refresh_all_views();
    }
  });
  m_map->addAction("Вернуть в мир / Move to World (Ctrl+Shift+W)", QKeySequence("Ctrl+Shift+W"), this, [this]() {
    doc_.move_selection_to_world();
    refresh_visgroups_tree();
    refresh_all_views();
  });
  m_map->addSeparator();
  m_map->addAction("Скрыть выделенное / Hide Selected (H)", QKeySequence(Qt::Key_H), this, [this]() {
    doc_.hide_selection();
    refresh_all_views();
  });
  m_map->addAction("Показать все / Unhide All (U)", QKeySequence(Qt::Key_U), this, [this]() {
    doc_.unhide_all();
    refresh_all_views();
  });
  m_map->addSeparator();
  m_map->addAction("Уменьшить сетку / Smaller Grid ([)", QKeySequence(Qt::Key_BracketLeft), this, [this]() {
    doc_.grid_size = std::max(1.0, doc_.grid_size * 0.5);
    refresh_all_views();
  });
  m_map->addAction("Увеличить сетку / Larger Grid (])", QKeySequence(Qt::Key_BracketRight), this, [this]() {
    doc_.grid_size = std::min(512.0, doc_.grid_size * 2.0);
    refresh_all_views();
  });
  m_map->addSeparator();
  m_map->addAction("Проверка проблем / Check For Problems (Alt+P)...", QKeySequence("Alt+P"), this, [this]() {
    CheckProblemsDialog dlg(&doc_, this);
    dlg.exec();
  });

  // View menu
  auto *m_view = menuBar()->addMenu("Вид / View");
  m_view->addAction("3D: Textured Shaded", this, [this]() { view_3d_->set_render_mode(RenderMode3D::TexturedShaded); });
  m_view->addAction("3D: Textured + Lights (Live GLSL)", this, [this]() { view_3d_->set_render_mode(RenderMode3D::TexturedLit); });
  m_view->addAction("3D: Flat Shaded", this, [this]() { view_3d_->set_render_mode(RenderMode3D::Flat); });
  m_view->addAction("3D: Wireframe", this, [this]() { view_3d_->set_render_mode(RenderMode3D::Wireframe); });
  m_view->addSeparator();
  m_view->addAction("Развернуть/Свернуть 3D (Shift+Z)", QKeySequence("Shift+Z"), this, [this]() {
    maximized_3d_ = !maximized_3d_;
    view_top_->setVisible(!maximized_3d_);
    split_bot_->setVisible(!maximized_3d_);
  });
  m_view->addAction("Сфокусировать на выделении / Center Views (Ctrl+E)", QKeySequence("Ctrl+E"), this, [this]() {
    source_core::BBox bb = doc_.has_selection() ? doc_.selection_bounds() : source_core::BBox{{-512,-512,-64},{512,512,256}};
    if (bb.valid()) {
      view_3d_->focus_on(bb.center());
      view_top_->frame_bounds(bb);
      view_front_->frame_bounds(bb);
      view_side_->frame_bounds(bb);
    }
  });
}

void MainWindow::setup_toolbars() {
  // Left vertical Hammer MapTools bar
  auto *tb = addToolBar("MapTools");
  addToolBar(Qt::LeftToolBarArea, tb);
  tb->setOrientation(Qt::Vertical);
  tb->setMovable(false);

  auto *grp = new QActionGroup(this);
  grp->setExclusive(true);

  auto add_tool = [&](const QString &label, const QString &tip, const QKeySequence &key, ToolMode m) {
    auto *act = tb->addAction(label);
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

  add_tool("↖ Выделение", "Selection Tool (Shift+S) — выделение, перемещение и ресайз брашей", QKeySequence("Shift+S"), ToolMode::Select);
  add_tool("🎥 Камера", "Camera Tool (Shift+C) — полёт в 3D (зажми СКМ + WASD)", QKeySequence("Shift+C"), ToolMode::Camera);
  add_tool("💡 Entity", "Entity Tool (Shift+E) — размещение точечных энтити", QKeySequence("Shift+E"), ToolMode::Entity);
  add_tool("⬛ Блок", "Block Tool (Shift+B) — создание выпуклых Source-брашей в 2D + Enter", QKeySequence("Shift+B"), ToolMode::Block);
  add_tool("🎨 Текстура", "Texture Application (Shift+A) — покраска граней в 3D (Alt+ЛКМ пипетка)", QKeySequence("Shift+A"), ToolMode::TextureApply);
  add_tool("✂ Разрез", "Clipping Tool (Shift+X) — CSG-разрез браша плоскостью + Enter", QKeySequence("Shift+X"), ToolMode::Clip);
  add_tool("⬡ Вершины", "Vertex Tool (Shift+V) — режим вершин/ресайза", QKeySequence("Shift+V"), ToolMode::Vertex);

  // Top quick toolbar
  auto *top_tb = addToolBar("Main");
  top_tb->addAction("📂 Open", this, &MainWindow::open_vmf_dialog);
  top_tb->addAction("💾 Save", this, [this]() { save_vmf_dialog(false); });
  top_tb->addSeparator();
  top_tb->addAction("↶ Undo", this, [this]() { if (doc_.undo()) { refresh_visgroups_tree(); refresh_all_views(); } });
  top_tb->addAction("↷ Redo", this, [this]() { if (doc_.redo()) { refresh_visgroups_tree(); refresh_all_views(); } });
  top_tb->addSeparator();
  top_tb->addAction("📦 OBJ→Brushes", this, &MainWindow::import_obj_dialog);
  top_tb->addAction("⚙ Check (Alt+P)", this, [this]() { CheckProblemsDialog(&doc_, this).exec(); });
  top_tb->addAction("▶ Run Map (F9)", this, [this]() { RunMapDialog(&doc_, this).exec(); });
}

void MainWindow::setup_docks() {
  // Right Dock 1: Textures / Current Material
  auto *tex_dock = new QDockWidget("Текстуры / Textures", this);
  auto *tex_w = new QWidget();
  auto *tex_l = new QVBoxLayout(tex_w);
  mat_thumb_ = new QLabel();
  mat_thumb_->setFixedSize(96, 96);
  mat_thumb_->setStyleSheet("border: 1px solid #444; background: #111;");
  mat_edit_ = new QLineEdit(QString::fromStdString(doc_.current_material));
  auto *btn_apply_mat = new QPushButton("Применить к выделенному");
  auto *quick_mats = new QComboBox();
  quick_mats->addItems({
      "DEV/DEV_MEASUREGENERIC01B", "BRICK/BRICKWALL003A", "CONCRETE/CONCRETEFLOOR005A",
      "CONCRETE/CONCRETEWALL001A", "METAL/METALWALL001A", "WOOD/WOODFLOOR005A",
      "NATURE/SNOWFLOOR001A", "GLASS/GLASSWINDOW001A",
      "TOOLS/TOOLSNODRAW", "TOOLS/TOOLSSKYBOX", "TOOLS/TOOLSPLAYERCLIP",
      "TOOLS/TOOLSTRIGGER", "TOOLS/TOOLSHINT", "TOOLS/TOOLSSKIP",
  });
  tex_l->addWidget(mat_thumb_, 0, Qt::AlignHCenter);
  tex_l->addWidget(mat_edit_);
  tex_l->addWidget(quick_mats);
  tex_l->addWidget(btn_apply_mat);
  tex_dock->setWidget(tex_w);
  addDockWidget(Qt::RightDockWidgetArea, tex_dock);

  connect(quick_mats, &QComboBox::currentTextChanged, this, [this](const QString &t) {
    mat_edit_->setText(t);
    doc_.current_material = t.toStdString();
    QImage th = view_3d_->get_material_thumbnail(doc_.current_material);
    if (!th.isNull()) mat_thumb_->setPixmap(QPixmap::fromImage(th).scaled(96, 96, Qt::KeepAspectRatio));
  });
  connect(btn_apply_mat, &QPushButton::clicked, this, [this]() {
    doc_.current_material = mat_edit_->text().trimmed().toStdString();
    doc_.apply_material_to_selection(doc_.current_material);
    refresh_all_views();
  });

  // Right Dock 2: VisGroups (Auto + User hierarchical tree!)
  auto *vg_dock = new QDockWidget("VisGroups (Auto / User)", this);
  auto *vg_w = new QWidget();
  auto *vg_l = new QVBoxLayout(vg_w);
  visgroup_tree_ = new QTreeWidget();
  visgroup_tree_->setHeaderHidden(true);
  vg_l->addWidget(visgroup_tree_);
  auto *vg_btns = new QHBoxLayout();
  auto *btn_new_vg = new QPushButton("+ User Group");
  auto *btn_assign_vg = new QPushButton("Назначить");
  vg_btns->addWidget(btn_new_vg);
  vg_btns->addWidget(btn_assign_vg);
  vg_l->addLayout(vg_btns);
  vg_dock->setWidget(vg_w);
  addDockWidget(Qt::RightDockWidgetArea, vg_dock);

  connect(visgroup_tree_, &QTreeWidget::itemChanged, this, [this](QTreeWidgetItem *item, int) {
    if (!item) return;
    QString kind = item->data(0, Qt::UserRole).toString();
    bool vis = (item->checkState(0) == Qt::Checked);
    if (kind == "auto") {
      doc_.set_auto_visgroup_visible(item->data(0, Qt::UserRole + 1).toString().toStdString(), vis);
      refresh_all_views();
    } else if (kind == "user") {
      int id = item->data(0, Qt::UserRole + 1).toInt();
      for (auto &ug : doc_.user_visgroups) {
        if (ug.id == id) ug.visible = vis;
      }
      doc_.mark_geometry_dirty();
      refresh_all_views();
    }
  });
  connect(btn_new_vg, &QPushButton::clicked, this, [this]() {
    bool ok = false;
    QString name = QInputDialog::getText(this, "New User VisGroup", "Имя группы:", QLineEdit::Normal, "", &ok);
    if (ok && !name.trimmed().isEmpty()) {
      doc_.create_user_visgroup(name.trimmed().toStdString(), 120, 200, 240);
      refresh_visgroups_tree();
    }
  });
  connect(btn_assign_vg, &QPushButton::clicked, this, [this]() {
    auto *item = visgroup_tree_->currentItem();
    if (item && item->data(0, Qt::UserRole).toString() == "user") {
      doc_.assign_selection_to_visgroup(item->data(0, Qt::UserRole + 1).toInt());
      refresh_all_views();
    }
  });

  // Right Dock 3: New Objects / Entity Class
  auto *obj_dock = new QDockWidget("Объекты / New Objects", this);
  auto *obj_w = new QWidget();
  auto *obj_l = new QVBoxLayout(obj_w);
  ent_class_combo_ = new QComboBox();
  ent_class_combo_->setEditable(true);
  ent_class_combo_->addItems({
      "info_player_start", "light", "light_spot", "light_environment",
      "prop_static", "prop_physics", "prop_dynamic", "env_cubemap",
      "info_overlay", "ambient_generic", "env_fog_controller",
  });
  obj_l->addWidget(new QLabel("Entity Class (Shift+E):"));
  obj_l->addWidget(ent_class_combo_);
  obj_dock->setWidget(obj_w);
  addDockWidget(Qt::RightDockWidgetArea, obj_dock);

  connect(ent_class_combo_, &QComboBox::currentTextChanged, this, [this](const QString &t) {
    doc_.current_entity_class = t.trimmed().toStdString();
  });
}

void MainWindow::refresh_visgroups_tree() {
  visgroup_tree_->blockSignals(true);
  visgroup_tree_->clear();

  auto *auto_root = new QTreeWidgetItem(visgroup_tree_, {"Auto"});
  auto_root->setExpanded(true);
  std::map<std::string, QTreeWidgetItem *> folder_items;
  for (const auto &[name, vis] : doc_.auto_visgroups) {
    auto slash = name.find('/');
    QTreeWidgetItem *parent_item = auto_root;
    QString leaf_label = QString::fromStdString(name);
    if (slash != std::string::npos) {
      std::string dir = name.substr(0, slash);
      leaf_label = QString::fromStdString(name.substr(slash + 1));
      if (!folder_items.count(dir)) {
        auto *fi = new QTreeWidgetItem(auto_root, {QString::fromStdString(dir)});
        fi->setExpanded(true);
        folder_items[dir] = fi;
      }
      parent_item = folder_items[dir];
    }
    auto *it = new QTreeWidgetItem(parent_item, {leaf_label});
    it->setCheckState(0, vis ? Qt::Checked : Qt::Unchecked);
    it->setData(0, Qt::UserRole, "auto");
    it->setData(0, Qt::UserRole + 1, QString::fromStdString(name));
  }

  auto *user_root = new QTreeWidgetItem(visgroup_tree_, {"User"});
  user_root->setExpanded(true);
  for (const auto &ug : doc_.user_visgroups) {
    auto *it = new QTreeWidgetItem(user_root, {QString::fromStdString(ug.name)});
    it->setCheckState(0, ug.visible ? Qt::Checked : Qt::Unchecked);
    it->setData(0, Qt::UserRole, "user");
    it->setData(0, Qt::UserRole + 1, ug.id);
  }
  visgroup_tree_->blockSignals(false);
}

void MainWindow::set_active_tool(ToolMode mode) {
  doc_.active_tool = mode;
  doc_.has_block_preview = false;
  if (mode != ToolMode::Clip) doc_.has_clip_preview = false;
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
  static const char *kTools[] = {"Select", "Camera", "Entity", "Block", "TextureApply", "Clip", "Vertex"};
  status_tool_->setText(QString(" Tool: %1 ").arg(kTools[static_cast<int>(doc_.active_tool)]));
  status_grid_->setText(QString(" Grid: %1 HU | Solids: %2 | Entities: %3 ")
                            .arg(doc_.grid_size)
                            .arg(doc_.solids.size())
                            .arg(doc_.entities.size()));
  if (doc_.has_selection()) {
    auto sz = doc_.selection_bounds().size();
    status_sel_->setText(QString(" Sel: %1 (%2 x %3 x %4) ")
                             .arg(doc_.selected_count())
                             .arg(std::round(sz.x))
                             .arg(std::round(sz.y))
                             .arg(std::round(sz.z)));
  } else {
    status_sel_->setText(" No Selection ");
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
  refresh_visgroups_tree();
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
  refresh_visgroups_tree();
  refresh_all_views();
  statusBar()->showMessage(QString("Импортировано %1 выпуклых Source-брашей из OBJ!").arg(cnt), 5000);
}

void MainWindow::open_command_palette() {
  std::vector<CommandPaletteDialog::Entry> entries = {
      {"Скомпилировать карту / Run Map", "F9", [this]() { RunMapDialog(&doc_, this).exec(); }},
      {"Проверка проблем / Check For Problems", "Alt+P", [this]() { CheckProblemsDialog(&doc_, this).exec(); }},
      {"Свойства объекта / Object Properties", "Alt+Enter", [this]() {
         ObjectPropertiesDialog dlg(&doc_, this);
         connect(&dlg, &ObjectPropertiesDialog::documentChanged, this, &MainWindow::refresh_all_views);
         dlg.exec();
       }},
      {"Импорт 3D-меша (.OBJ) в выпуклые браши", "", [this]() { import_obj_dialog(); }},
      {"Привязать к Entity (func_detail / trigger_*)", "Ctrl+T", [this]() {
         doc_.tie_selection_to_entity("func_detail");
         refresh_visgroups_tree();
         refresh_all_views();
       }},
      {"Вернуть в мир / Move to World", "Ctrl+Shift+W", [this]() {
         doc_.move_selection_to_world();
         refresh_visgroups_tree();
         refresh_all_views();
       }},
      {"3D Режим: Textured + Live Lights", "", [this]() { view_3d_->set_render_mode(RenderMode3D::TexturedLit); }},
      {"3D Режим: Textured Shaded", "", [this]() { view_3d_->set_render_mode(RenderMode3D::TexturedShaded); }},
      {"3D Режим: Wireframe", "", [this]() { view_3d_->set_render_mode(RenderMode3D::Wireframe); }},
      {"Скрыть выделенное / Hide Selected", "H", [this]() { doc_.hide_selection(); refresh_all_views(); }},
      {"Показать всё / Unhide All", "U", [this]() { doc_.unhide_all(); refresh_all_views(); }},
  };
  CommandPaletteDialog dlg(entries, this);
  dlg.exec();
}

}  // namespace hammer
