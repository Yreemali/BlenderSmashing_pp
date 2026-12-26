#include "ui/main_window.hpp"

#include <QApplication>
#include <QSurfaceFormat>

int main(int argc, char **argv) {
  QSurfaceFormat fmt;
  fmt.setVersion(3, 3);
  fmt.setProfile(QSurfaceFormat::CoreProfile);
  fmt.setDepthBufferSize(24);
  fmt.setSamples(4);
  QSurfaceFormat::setDefaultFormat(fmt);

  QApplication app(argc, argv);
  app.setApplicationName("Hammer++ Native");

  std::string initial_vmf;
  if (argc > 1 && argv[1][0] != '-') {
    initial_vmf = argv[1];
  }

  hammer::MainWindow win(initial_vmf);
  win.show();
  return app.exec();
}
