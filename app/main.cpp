// resin_slicer GUI entry point.
//   resin_slicer [model ...]
//   resin_slicer --screenshot out.png [--page slice] [--slice out.goo] [model ...]   (used for smoke tests)
#include <QApplication>
#include <QCommandLineParser>
#include <QImage>
#include <QSettings>
#include <QSurfaceFormat>
#include <QTimer>

#include "MainWindow.h"
#include "SendDialog.h"
#include "Theme.h"

int main(int argc, char** argv) {
  QSurfaceFormat fmt;
  fmt.setVersion(3, 3);
  fmt.setProfile(QSurfaceFormat::CoreProfile);
  fmt.setDepthBufferSize(24);
  fmt.setSamples(4);
  QSurfaceFormat::setDefaultFormat(fmt);

  QApplication app(argc, argv);
  app.setApplicationName("Resin Slicer");
  app.setStyleSheet(kStyleSheet);

  QCommandLineParser parser;
  parser.addPositionalArgument("models", "Models to open", "[model...]");
  QCommandLineOption shot("screenshot", "Save a screenshot of the window and exit", "png");
  QCommandLineOption page("page", "Page for --screenshot: prepare (default) or slice", "name", "prepare");
  QCommandLineOption sliceOut("slice", "Run a slicing job to this .goo file, then exit", "goo");
  QCommandLineOption sendDlg("send-dialog", "Open the send dialog for this .goo (with --screenshot: capture it)", "goo");
  QCommandLineOption printer("printer", "Add a printer host[:port] to the send dialog list", "host");
  parser.addOption(shot);
  parser.addOption(page);
  parser.addOption(sliceOut);
  parser.addOption(sendDlg);
  parser.addOption(printer);
  parser.process(app);

  if (parser.isSet(sendDlg)) {
    QSettings("ResinSlicer", "ResinSlicer").setValue("network/printers", parser.values(printer));
    SendDialog dlg(parser.value(sendDlg));
    if (parser.isSet(shot)) {
      const QString out = parser.value(shot);
      QTimer::singleShot(2500, [&dlg, out] {
        dlg.grab().save(out);
        dlg.accept();
      });
    }
    return dlg.exec();
  }

  MainWindow w;
  w.show();
  for (const QString& p : parser.positionalArguments()) w.loadModel(p);

  if (parser.isSet(page) && parser.value(page) == "slice") w.showSlicePage();

  if (parser.isSet(sliceOut)) {
    w.showSlicePage();
    w.slicePage()->setOutputPath(parser.value(sliceOut));
    QObject::connect(w.slicePage(), &SlicePage::finished, &app, [&app](bool ok, const QString&) { app.exit(ok ? 0 : 1); });
    QTimer::singleShot(0, [&w] { w.slicePage()->startSlice(); });
    return app.exec();
  }
  if (parser.isSet(shot)) {
    const QString out = parser.value(shot);
    QTimer::singleShot(1500, [&w, &app, out] {
      w.grab().save(out);
      app.quit();
    });
  }
  return app.exec();
}
