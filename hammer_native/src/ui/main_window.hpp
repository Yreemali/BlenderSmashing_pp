#pragma once

#include "map/map_document.hpp"
#include "ui/viewport_2d.hpp"
#include "ui/viewport_3d.hpp"

#include <QComboBox>
#include <QLabel>
#include <QLineEdit>
#include <QMainWindow>
#include <QSplitter>
#include <QTreeWidget>

namespace hammer {

// Clean-room mirror of Valve Hammer's CMainFrame (4-viewport 2x2 CAD + MapTools + VisGroups + Texture Bar)
class MainWindow : public QMainWindow {
  Q_OBJECT
 public:
  explicit MainWindow(const std::string &initial_vmf = "", QWidget *parent = nullptr);

 private:
  void setup_menus();
  void setup_toolbars();
  void setup_docks();
  void apply_dark_hammer_theme();

  void refresh_all_views();
  void refresh_visgroups_tree();
  void refresh_status_bar();
  void set_active_tool(ToolMode mode);
  void open_vmf_dialog();
  void save_vmf_dialog(bool save_as);
  void import_obj_dialog();
  void open_command_palette();

  MapDocument doc_;
  Viewport3D *view_3d_ = nullptr;
  Viewport2D *view_top_ = nullptr;
  Viewport2D *view_front_ = nullptr;
  Viewport2D *view_side_ = nullptr;
  QSplitter *split_main_ = nullptr;
  QSplitter *split_top_ = nullptr;
  QSplitter *split_bot_ = nullptr;
  bool maximized_3d_ = false;

  QTreeWidget *visgroup_tree_ = nullptr;
  QLineEdit *mat_edit_ = nullptr;
  QLabel *mat_thumb_ = nullptr;
  QComboBox *ent_class_combo_ = nullptr;
  QLabel *status_sel_ = nullptr;
  QLabel *status_grid_ = nullptr;
  QLabel *status_tool_ = nullptr;
};

}  // namespace hammer
