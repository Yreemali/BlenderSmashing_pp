#pragma once

#include "map/map_document.hpp"
#include "ui/viewport_2d.hpp"
#include "ui/viewport_3d.hpp"

#include <QComboBox>
#include <QLabel>
#include <QLineEdit>
#include <QMainWindow>
#include <QSpinBox>
#include <QSplitter>
#include <QStackedWidget>
#include <QTreeWidget>

namespace hammer {

class FaceEditDialog;

// Clean-room mirror of Valve Hammer's CMainFrame (Hammer++ icon toolbars, compact right sidebar, 4-viewport GPU CAD)
class MainWindow : public QMainWindow {
  Q_OBJECT
 public:
  explicit MainWindow(const std::string &initial_vmf = "", QWidget *parent = nullptr);

 private:
  void setup_menus();
  void setup_toolbars();
  QWidget *create_right_sidebar();
  void apply_hammerpp_theme();

  void show_viewport_context_menu(const QPoint &global_pos);
  void refresh_all_views();
  void refresh_visgroups_trees();
  void refresh_status_bar();
  void update_texture_preview();
  void set_active_tool(ToolMode mode);

  void open_vmf_dialog();
  void save_vmf_dialog(bool save_as);
  void import_obj_dialog();
  void open_transform_dialog();
  void open_hollow_dialog();
  void open_paste_special_dialog();
  void open_goto_coords_dialog();
  void open_command_palette();

  MapDocument doc_;
  FaceEditDialog *face_edit_dlg_ = nullptr;
  Viewport3D *view_3d_ = nullptr;
  Viewport2D *view_top_ = nullptr;
  Viewport2D *view_front_ = nullptr;
  Viewport2D *view_side_ = nullptr;
  QSplitter *split_main_ = nullptr;
  QSplitter *split_top_ = nullptr;
  QSplitter *split_bot_ = nullptr;
  bool maximized_3d_ = false;

  // Compact Hammer++ Right Sidebar controls
  QTreeWidget *auto_vg_tree_ = nullptr;
  QTreeWidget *user_vg_tree_ = nullptr;
  QLineEdit *mat_edit_ = nullptr;
  QLabel *mat_thumb_ = nullptr;
  QStackedWidget *obj_bar_stack_ = nullptr;
  QComboBox *prim_combo_ = nullptr;
  QSpinBox *prim_faces_spin_ = nullptr;
  QComboBox *ent_class_combo_ = nullptr;

  // Status bar
  QLabel *status_coords_ = nullptr;
  QLabel *status_sel_ = nullptr;
  QLabel *status_grid_ = nullptr;
  QLabel *status_tool_ = nullptr;
};

}  // namespace hammer
