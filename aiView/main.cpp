#include "mainwindow.h"

#include <QApplication>
#include <QLocale>
#include <QTranslator>

int viewerTest();

int main(int argc, char* argv[]) {
  QApplication app(argc, argv);
  if (app.arguments().contains("--self-test")) return viewerTest();

  QTranslator translator;
  const auto languages = QLocale::system().uiLanguages();
  for (const auto& language : languages) {
    if (translator.load(":/i18n/aiView_" + QLocale(language).name())) {
      app.installTranslator(&translator);
      break;
    }
  }
  MainWindow window;
  window.show();
  return app.exec();
}
