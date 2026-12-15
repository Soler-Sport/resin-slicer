// resin_slicer GUI entry point.
//   resin_slicer [model ...]
//   resin_slicer --screenshot out.png [--page slice] [--slice out.goo] [model ...]   (used for smoke tests)
//   resin_slicer --export-chitubox data/printers/chitubox/machines.json [machinecfg ...]  (refreshes the shipped file)
#include <QApplication>
#include <QCommandLineParser>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QLocalServer>
#include <QLocalSocket>
#include <QStandardPaths>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QSettings>
#include <QSurfaceFormat>
#include <QTimer>
#include <QTreeWidget>
#include <QTreeWidgetItemIterator>

#include <cstdio>
#include <memory>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include "AppState.h"
#include "DecimalKeys.h"
#include "Lang.h"
#include "MainWindow.h"
#include "PrinterDialog.h"
#include "SetupWizard.h"
#include "QuickActions.h"
#include "ScaleXSendWindow.h"
#include "SendDialog.h"
#include "Settings.h"
#include "Theme.h"
#include "Updater.h"

constexpr int kUpdateCheckDelayMs = 3000;  // the update check at start waits for the window and the models

// Files for a window that is already open go to it as UTF-8 paths, one a line.
static QString handOverName() { return "resin-slicer-" + QDir::home().dirName(); }

int main(int argc, char** argv) {
  QSurfaceFormat fmt;
  // no version/profile request: asking for a Core profile fails with EGL 3009 on NVIDIA's proprietary driver;
  // the default context accepts the #version 330 core shaders; desktop GL is requested so EGL does not hand out GLES
  fmt.setRenderableType(QSurfaceFormat::OpenGL);
  fmt.setDepthBufferSize(24);
  fmt.setStencilBufferSize(8);  // the layer slider fills the section through the stencil buffer
  fmt.setSamples(4);
  QSurfaceFormat::setDefaultFormat(fmt);

  QApplication app(argc, argv);
  app.setApplicationName("Resin Slicer");
  app.setApplicationVersion(RS_VERSION);
  app.installEventFilter(new DecimalKeys(&app));  // "." and "," both type the decimal separator in number fields
  // interface language: RS_LANG (scripted runs) or the saved choice; the translations live in <exe folder>/lang
  {
    QString language = qEnvironmentVariable("RS_LANG");
    if (language.isEmpty()) language = appSettings().value("ui/language", "ru").toString();
    if (!lang::load(language, QDir(QCoreApplication::applicationDirPath()).filePath("lang")))
      qWarning("no translation for language %s", qPrintable(language));
  }
  {
    // A style sheet can only show an image from a file: the tick of the checked boxes is written to the cache folder.
    const QString dir = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
    QDir().mkpath(dir);
    const QString tick = dir + "/check.svg";
    QFile f(tick);
    if (f.open(QIODevice::WriteOnly | QIODevice::Truncate))
      f.write("<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 24 24' fill='none' stroke='white' stroke-width='3.4' "
              "stroke-linecap='round' stroke-linejoin='round'><polyline points='5 12.5 10 17.5 19 7'/></svg>");
    f.close();
    const QString url = QString("url(\"%1\")").arg(QDir::fromNativeSeparators(tick));
    app.setStyleSheet(QString(kStyleSheet) + "QCheckBox::indicator:checked, QListView::indicator:checked { image: " + url + "; }");
  }

  QCommandLineParser parser;
  parser.addPositionalArgument("models", "Models to open", "[model...]");
  QCommandLineOption shot("screenshot", "Save a screenshot of the window and exit", "png");
  QCommandLineOption page("page", "Page for --screenshot: prepare (default) or slice", "name", "prepare");
  QCommandLineOption sliceOut("slice", "Run a slicing job to this .goo file, then exit", "goo");
  QCommandLineOption sliceAllOut("slice-all", "Slice every plate to <name>_1.goo, <name>_2.goo…, then exit", "goo");
  parser.addOption(sliceAllOut);
  QCommandLineOption printerId("printer-id", "Catalog printer id to select (see rs_cli printers)", "id");
  parser.addOption(printerId);
  QCommandLineOption sendDlg("send-dialog", "Open the send dialog for this .goo (with --screenshot: capture it)", "goo");
  QCommandLineOption printer("printer", "Add a printer host[:port] to the send dialog list", "host");
  // The ScaleX send window for a slice file (with --screenshot: its picture once the farm list arrived; nothing
  // is ever sent from a scripted run).
  QCommandLineOption scalexOpt("scalex", "Open the ScaleX send window for this slice file", "file");
  QCommandLineOption scalexModels("scalex-models", "Model file names of the plate, comma separated (composition)", "names");
  QCommandLineOption scalexSelect("scalex-select", "Tick the first <n> visible printers in the ScaleX window", "n");
  parser.addOption(scalexOpt);
  parser.addOption(scalexModels);
  parser.addOption(scalexSelect);
  QCommandLineOption scalexUpload("scalex-upload", "Upload (never start) the --scalex file to the printers with these IPs "
                                                   "(comma separated), save the --screenshot when done", "ips");
  parser.addOption(scalexUpload);
  QCommandLineOption sendScalex("send-scalex", "Press \"Отправить в ScaleX\" on the slice page (with --screenshot: picture of the window)");
  parser.addOption(sendScalex);
  // Scripted input for smoke tests: select a model, pick a gizmo tool, drag with the left mouse button
  // between two points given in window coordinates, then take the --screenshot.
  QCommandLineOption selectOpt("select", "Select model <n> (0 based) before the drag", "n");
  QCommandLineOption toolOpt("tool", "Gizmo tool: 0 move, 1 rotate, 2 scale", "n");
  QCommandLineOption dragOpt("drag", "Drag in the 3D view from x1,y1 to x2,y2 (window coordinates); button: r right, m middle, c left with Ctrl", "x1,y1,x2,y2[,button]");
  QCommandLineOption dialogOpt("dialog", "Show a dialog and (with --screenshot) save its picture: printer[:tab], add, quick, setup[:step], general", "name");
  parser.addOption(dialogOpt);
  QCommandLineOption hoverOpt("hover-profile", "Show the operation buttons of print profile <n> (0 based), as under the cursor", "n");
  parser.addOption(hoverOpt);
  QCommandLineOption checkWinOpt("check-window", "Windows: write a report on the frameless window behaviour to this file and exit", "file");
  parser.addOption(checkWinOpt);
  QCommandLineOption layerOpt("layer", "Move the layer slider of the 3D view (or of --view-slice) to layer <n>", "n");
  parser.addOption(layerOpt);
  QCommandLineOption wheelOpt("wheel", "Turn the mouse wheel over the 3D view by <n> notches (positive zooms in)", "n");
  parser.addOption(wheelOpt);
  QCommandLineOption primOpt("primitive", "Add a primitive: kind,x,y,z (kind 0 box, 1 cylinder, 2 cone, 3 pyramid, 4 sphere, 5 torus)", "spec");
  parser.addOption(primOpt);
  QCommandLineOption textOpt("text", "Add a text plate: text,size mm,thickness mm (no commas in the text)", "spec");
  parser.addOption(textOpt);
  QCommandLineOption clickOpt("click", "Click the left mouse button at window coordinates x,y (repeatable, in order; "
                                       "with --cmd measure.mode these are the two ends of a distance)", "x,y");
  parser.addOption(clickOpt);
  QCommandLineOption hoverAtOpt("hover", "Move the mouse (no buttons) to window coordinates x,y over the 3D view (repeatable, in order)", "x,y");
  parser.addOption(hoverAtOpt);
  QCommandLineOption cmdOpt("cmd", "Run commands by id (comma separated, e.g. edit.selectAll,tf.hide)", "ids");
  parser.addOption(cmdOpt);
  QCommandLineOption saveProjectOpt("save-project", "After the --cmd commands, save the project into this file", "rsproj");
  parser.addOption(saveProjectOpt);
  QCommandLineOption exportDirOpt("export-dir", "The STL exports of --cmd (file.export, file.exportSelected, "
                                               "file.exportEach) write into this folder without asking", "dir");
  parser.addOption(exportDirOpt);
  QCommandLineOption menuOpt("menu", "With --screenshot: draw the drop-down menu with this object name (e.g. exportMenu) "
                                     "open under its button", "name");
  parser.addOption(menuOpt);
  QCommandLineOption holeOpt("hole", "Add a drain hole to a model: model,x,y,z,nx,ny,nz,diameter,depth (world coordinates, n: surface normal)", "spec");
  parser.addOption(holeOpt);
  QCommandLineOption viewSliceOpt("view-slice", "Open the viewer for this .ctb / .goo (with --screenshot: save its picture "
                                                "and exit; --layer: the layer shown, from 1)", "file");
  parser.addOption(viewSliceOpt);
  parser.addOption(selectOpt);
  parser.addOption(toolOpt);
  parser.addOption(dragOpt);
  QCommandLineOption newWindowOpt("new-window", "Open the files here without asking about a slicer that is already open");
  parser.addOption(newWindowOpt);
  parser.addOption(shot);
  parser.addOption(page);
  parser.addOption(sliceOut);
  parser.addOption(sendDlg);
  parser.addOption(printer);
  QCommandLineOption exportCtbx("export-chitubox", "Convert CHITUBOX machine files (folders given as arguments, by default "
                                                  "the installed CHITUBOX) into this printer file, then exit", "json");
  parser.addOption(exportCtbx);
  QCommandLineOption checkUpdateOpt("check-update", "Ask GitLab for an update of the saved channel as if this were "
                                                    "the given version, print it and exit (0 found, 1 none, 2 error)",
                                    "version");
  parser.addOption(checkUpdateOpt);
  parser.process(app);

  if (parser.isSet(checkUpdateOpt)) {  // no window: the answer goes to stdout (redirect it, a GUI program has no console)
    upd::fetch(&app, upd::savedChannel(), parser.value(checkUpdateOpt), RS_GIT_REV,
               [](std::optional<upd::Update> u, const QString& error) {
                 const QString line = !error.isEmpty() ? "error " + error : u ? "update " + u->version + ' ' + u->url : "none";
                 std::fputs(qPrintable(line + QChar('\n')), stdout);
                 QCoreApplication::exit(!error.isEmpty() ? 2 : u ? 0 : 1);
               });
    return app.exec();
  }

  if (parser.isSet(exportCtbx)) {
    QStringList dirs = parser.positionalArguments();
    if (dirs.isEmpty()) dirs = {"C:/Program Files/CHITUBOX Pro/machinecfg", "C:/Program Files/CHITUBOX/machinecfg"};
    QString report;
    const bool ok = AppState::exportChituboxMachines(dirs, parser.value(exportCtbx), &report);
    std::fputs(qPrintable(report + QChar('\n')), stdout);  // seen when redirected (a GUI program has no console)
    return ok ? 0 : 1;
  }

  if (parser.isSet(dialogOpt)) {
    AppState st;
    st.load();
    if (parser.isSet(printerId)) st.selectPrinter(parser.value(printerId).toStdString());
    // "printer:0" opens the printer settings on their first tab
    const QString name = parser.value(dialogOpt).section(':', 0, 0);
    const int tab = parser.value(dialogOpt).section(':', 1, 1).isEmpty() ? 2 : parser.value(dialogOpt).section(':', 1, 1).toInt();
    std::unique_ptr<QDialog> d;
    if (name == "printer") d = std::make_unique<PrinterDialog>(st, nullptr, tab);
    else if (name == "add") d = std::make_unique<AddPrinterDialog>(st);
    else if (name == "general") d = std::make_unique<GeneralSettingsDialog>(st);
    else if (name == "setup") {  // "setup:<step>" (0 printer, 1 ScaleX address, 2 access: the default)
      auto wiz = std::make_unique<SetupWizard>(st);
      wiz->setStartId(parser.value(dialogOpt).section(':', 1, 1).isEmpty() ? SetupWizard::AccessPage : tab);
      d = std::move(wiz);
    }
    else if (name == "quick") {
      QuickSettings qs;
      qs.load(nullptr);
      d = std::make_unique<QuickActionsDialog>(qs);
    } else {
      return 2;
    }
    d->setAttribute(Qt::WA_ShowWithoutActivating);
    d->move(-20000, -20000);
    // "add:<printer id>" shows that printer picked in the list, as after a click on it
    if (name == "add" && !parser.value(dialogOpt).section(':', 1).isEmpty())
      if (auto* tree = d->findChild<QTreeWidget*>("bigTree")) {
        const QString id = parser.value(dialogOpt).section(':', 1);
        for (QTreeWidgetItemIterator it(tree); *it; ++it)
          if ((*it)->data(0, Qt::UserRole).toString() == id) {
            tree->setCurrentItem(*it);
            tree->scrollToItem(*it);
          }
      }
    if (parser.isSet(shot)) {
      const QString out = parser.value(shot);
      QTimer::singleShot(800, [&d, out] {
        d->grab().save(out);
        d->done(0);
      });
    }
    return d->exec();
  }

  if (parser.isSet(viewSliceOpt)) {
    auto* v = new SliceFileView(parser.value(viewSliceOpt));
    if (!v->error().isEmpty()) {
      std::fprintf(stderr, "error: %s\n", qPrintable(v->error()));
      return 1;
    }
    if (auto* s = v->findChild<QSlider*>(); s && parser.isSet(layerOpt)) s->setValue(parser.value(layerOpt).toInt());
    if (parser.isSet(shot)) {
      v->setAttribute(Qt::WA_ShowWithoutActivating);
      v->move(-20000, -20000);
      const QString out = parser.value(shot);
      QTimer::singleShot(800, v, [v, out] {
        v->grab().save(out);
        QApplication::quit();
      });
    }
    v->show();
    return app.exec();
  }

  if (parser.isSet(sendDlg)) {
    appSettings().setValue("network/printers", parser.values(printer));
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

  if (parser.isSet(scalexOpt)) {
    const QString file = parser.value(scalexOpt);
    const QStringList models = parser.value(scalexModels).split(',', Qt::SkipEmptyParts);
    auto* win = new ScaleXSendWindow({file, sx::defaultUploadName(models, file), models, QStringLiteral("ELEGOO Saturn 4 Ultra 16K")});
    if (parser.isSet(scalexUpload)) {  // a real upload, used only on request: the picture once it has ended
      win->setAttribute(Qt::WA_ShowWithoutActivating);
      win->move(-20000, -20000);
      const QString ip = parser.value(scalexUpload), out = parser.value(shot);
      QObject::connect(win, &ScaleXSendWindow::allDone, win, [win, out] {
        QTimer::singleShot(2000, win, [win, out] {  // after the refresh that follows the uploads
          if (!out.isEmpty()) win->grab().save(out);
          QApplication::exit(0);
        });
      });
      QTimer::singleShot(5000, win, [win, ip, out] {
        if (win->uploadTo(ip)) return;
        if (!out.isEmpty()) win->grab().save(out);
        QApplication::exit(2);  // no such printer in the list
      });
      win->show();
      return app.exec();
    }
    if (parser.isSet(shot)) {
      win->setAttribute(Qt::WA_ShowWithoutActivating);
      win->move(-20000, -20000);
      const QString out = parser.value(shot);
      const int select = parser.value(scalexSelect).toInt();
      if (select > 0) QTimer::singleShot(4000, win, [win, select] { win->selectFirst(select); });
      QTimer::singleShot(5000, win, [win, out] {
        win->grab().save(out);
        QApplication::quit();
      });
    }
    win->show();
    return app.exec();
  }

  const bool scripted = parser.isSet(shot) || parser.isSet(sliceOut) || parser.isSet(sliceAllOut) ||
                        parser.isSet(cmdOpt) || parser.isSet(checkWinOpt) || parser.isSet(sendScalex);
  QStringList projects;
  for (const QString& f : parser.positionalArguments())
    if (MainWindow::isProject(f)) projects << f;
  if (!scripted && !parser.isSet(newWindowOpt) && !projects.isEmpty()) {
    constexpr int kAnswerMs = 1000;
    QLocalSocket open;
    open.connectToServer(handOverName());
    if (open.waitForConnected(kAnswerMs)) {
      const auto place = MainWindow::askProjectPlace(nullptr, projects);
      if (place == MainWindow::ProjectPlace::Cancel) return 0;
      if (place == MainWindow::ProjectPlace::Import) {
        QStringList full;
        for (const QString& f : parser.positionalArguments()) full << QFileInfo(f).absoluteFilePath();
#ifdef _WIN32
        AllowSetForegroundWindow(ASFW_ANY);  // else the open window could only blink in the task bar
#endif
        open.write(full.join('\n').toUtf8());
        if (open.waitForBytesWritten(kAnswerMs)) {
          open.disconnectFromServer();
          if (open.state() != QLocalSocket::UnconnectedState) open.waitForDisconnected(kAnswerMs);
          return 0;
        }
      }  // not taken (the other window has just closed): the files open here
    }
  }

  const bool firstRun = SetupWizard::firstRun();  // before the window saves anything
  MainWindow w;
  if (scripted) {
    // Smoke runs must not steal the keyboard or mouse: show the window without activating it, off screen.
    w.setAttribute(Qt::WA_ShowWithoutActivating);
    w.move(-20000, -20000);
    w.setScripted();
  }
  w.show();
  if (firstRun && !scripted) QTimer::singleShot(0, &w, [&w] { w.runSetupWizard(); });
  else if (!scripted && upd::checkOnStart())  // after the window is up; says nothing unless there is an update
    QTimer::singleShot(kUpdateCheckDelayMs, &w, [&w] { upd::check(&w, upd::savedChannel(), true); });
  QLocalServer handOver;  // a project started from the file manager while this window is open may be imported here
  if (!scripted) {
    handOver.setSocketOptions(QLocalServer::UserAccessOption);
    QObject::connect(&handOver, &QLocalServer::newConnection, &w, [&handOver, &w] {
      while (QLocalSocket* s = handOver.nextPendingConnection()) {
        const auto take = [s, &w] {
          const QStringList files = QString::fromUtf8(s->readAll()).split('\n', Qt::SkipEmptyParts);
          s->deleteLater();
          if (files.isEmpty()) return;  // the answer was "new window" or "cancel"
          if (w.isMinimized()) w.setWindowState(w.windowState() & ~Qt::WindowMinimized);
          w.raise();
          w.activateWindow();
          w.receiveFiles(files);
        };
        if (s->state() == QLocalSocket::UnconnectedState) take();  // gone before this window got to it
        else QObject::connect(s, &QLocalSocket::disconnected, &w, take);
      }
    });
    if (!handOver.listen(handOverName())) qWarning("no hand-over of files: %s", qPrintable(handOver.errorString()));
  }
  w.exportDir = parser.value(exportDirOpt);
  if (parser.isSet(printerId)) w.selectPrinter(parser.value(printerId).toStdString());
  if (!parser.positionalArguments().isEmpty()) {
    w.loadModels(parser.positionalArguments());
    w.waitForLoading();  // scripted options below act on the loaded models
  }

#ifdef _WIN32
  if (parser.isSet(checkWinOpt)) {
    QFile f(parser.value(checkWinOpt));
    if (f.open(QIODevice::WriteOnly | QIODevice::Text)) f.write(w.windowSelfCheck().toUtf8());
    return 0;
  }
#endif
  if (parser.isSet(page)) {
    const QString pg = parser.value(page);
    if (pg == "slice") w.showSlicePage();
  }

  if (parser.isSet(sliceOut)) {
    w.showSlicePage();
    w.slicePage()->setOutputPath(parser.value(sliceOut));
    const QString picture = parser.value(shot);  // with --screenshot: the page with the result of the job
    QObject::connect(w.slicePage(), &SlicePage::finished, &app, [&app, &w, picture](bool ok, const QString&) {
      if (!picture.isEmpty()) w.grab().save(picture);
      app.exit(ok ? 0 : 1);
    });
    QTimer::singleShot(0, [&w] { w.slicePage()->startSlice(); });
    return app.exec();
  }
  for (const QString& spec : parser.values(primOpt)) {
    const QStringList c = spec.split(',');
    if (c.size() == 4 && c[0].toInt() >= 0 && c[0].toInt() < rs::kPrimitiveKindCount) {
      bool ok1, ok2, ok3;
      const double x = c[1].toDouble(&ok1), y = c[2].toDouble(&ok2), z = c[3].toDouble(&ok3);
      if (!ok1 || !ok2 || !ok3 || x <= 0 || y <= 0 || z <= 0) {
        std::fprintf(stderr, "error: bad value for --primitive: %s (sizes must be numbers > 0)\n", qPrintable(spec));
        return 1;
      }
      w.addPrimitiveSized(static_cast<rs::PrimitiveKind>(c[0].toInt()), x, y, z);
    }
  }
  for (const QString& spec : parser.values(textOpt)) {
    const QStringList c = spec.split(',');
    if (c.size() == 3) w.addTextSized(c[0], QFont().family(), c[1].toDouble(), c[2].toDouble(), false, false);
  }
  for (const QString& spec : parser.values(holeOpt)) {
    const QStringList c = spec.split(',');
    if (c.size() == 9)
      w.scene().addHole(c[0].toInt(), {c[1].toDouble(), c[2].toDouble(), c[3].toDouble()},
                        {-c[4].toDouble(), -c[5].toDouble(), -c[6].toDouble()}, c[7].toDouble() / 2, c[8].toDouble());
  }
  if (parser.isSet(sliceAllOut)) {  // --select and --cmd first, to spread the models over the plates
    if (parser.isSet(selectOpt)) w.scene().select(parser.value(selectOpt).toInt());
    for (const QString& id : parser.value(cmdOpt).split(',', Qt::SkipEmptyParts)) {
      w.runCommand(id);
      w.waitForSupports();  // what a command starts in the background ends before the next one
    }
    w.showSlicePage();
    QObject::connect(w.slicePage(), &SlicePage::finished, &app, [&app, &w](bool ok, const QString&) {
      if (!ok || !w.slicePage()->slicingAll()) app.exit(ok ? 0 : 1);
    });
    const QString out = parser.value(sliceAllOut);
    QTimer::singleShot(0, [&w, out] { w.slicePage()->sliceAllPlatesTo(out); });
    return app.exec();
  }
  if (parser.isSet(sendScalex)) {  // slices into the temporary folder, then the window opens (nothing is sent)
    if (parser.isSet(selectOpt)) w.scene().select(parser.value(selectOpt).toInt());
    for (const QString& id : parser.value(cmdOpt).split(',', Qt::SkipEmptyParts)) w.runCommand(id);
    w.waitForSupports();
    w.showSlicePage();
    QObject::connect(w.slicePage(), &SlicePage::finished, &app, [](bool ok, const QString&) { qInfo("slice job ended: %d", ok); });
    QTimer::singleShot(0, [&w] {  // as a person does it: opening the tab starts the slice, Send is pressed meanwhile
      w.slicePage()->sliceIfStale();
      w.slicePage()->sendNow();
    });
    const QString out = parser.value(shot);
    QTimer::singleShot(15000, [&app, &w, out] {
      if (!out.isEmpty()) w.grab().save(QFileInfo(out).path() + "/" + QFileInfo(out).completeBaseName() + "_page.png");
      for (QWidget* t : QApplication::topLevelWidgets())
        if (auto* sw = qobject_cast<ScaleXSendWindow*>(t); sw && !out.isEmpty()) sw->grab().save(out);
      app.quit();
    });
    return app.exec();
  }
  if (parser.isSet(hoverOpt)) w.hoverProfileRow(parser.value(hoverOpt).toInt());
  if (parser.isSet(layerOpt)) w.setPreviewLayer(parser.value(layerOpt).toInt());
  if (parser.isSet(selectOpt)) w.scene().select(parser.value(selectOpt).toInt());
  if (parser.isSet(toolOpt)) w.setTransformTab(parser.value(toolOpt).toInt());
  if (parser.isSet(cmdOpt))
    for (const QString& id : parser.value(cmdOpt).split(',', Qt::SkipEmptyParts)) {
      if (!w.runCommand(id)) qWarning("unknown or disabled command: %s", qPrintable(id));
      w.waitForSupports();  // "support.auto", repair and hollowing work in the background
    }
  if (parser.isSet(saveProjectOpt) && !w.saveProjectTo(parser.value(saveProjectOpt))) return 1;
  if (parser.isSet(wheelOpt)) {
    Viewport* v = w.viewport();
    const QPointF at(v->width() / 2.0, v->height() / 2.0);
    QWheelEvent e(at, v->mapToGlobal(at), {}, {0, 120 * parser.value(wheelOpt).toInt()}, Qt::NoButton,
                  Qt::NoModifier, Qt::NoScrollPhase, false);
    QApplication::sendEvent(v, &e);
  }
  if (parser.isSet(dragOpt)) {
    const QStringList c = parser.value(dragOpt).split(',');
    if (c.size() == 4 || c.size() == 5) {
      // an optional fifth field picks the button: r (right, turns the camera), m (middle, pans), c (left with Ctrl)
      const Qt::MouseButton btn = c.size() < 5 ? Qt::LeftButton : c[4] == "r" ? Qt::RightButton
                                  : c[4] == "m"  ? Qt::MiddleButton : Qt::LeftButton;
      const Qt::KeyboardModifiers mods = c.size() == 5 && c[4] == "c" ? Qt::ControlModifier : Qt::NoModifier;
      QTimer::singleShot(600, [&w, c, btn, mods] {
        Viewport* v = w.viewport();
        const QPoint a = v->mapFrom(&w, QPoint(c[0].toInt(), c[1].toInt()));
        const QPoint b = v->mapFrom(&w, QPoint(c[2].toInt(), c[3].toInt()));
        auto send = [v, mods](QEvent::Type t, const QPoint& p, Qt::MouseButton btn, Qt::MouseButtons down) {
          QMouseEvent e(t, QPointF(p), QPointF(v->mapToGlobal(p)), btn, down, mods);
          QApplication::sendEvent(v, &e);
        };
        send(QEvent::MouseMove, a, Qt::NoButton, Qt::NoButton);  // hover first, as a real mouse would
        send(QEvent::MouseButtonPress, a, btn, btn);
        for (int i = 1; i <= 12; ++i) {
          const QPoint p = a + (b - a) * i / 12;
          send(QEvent::MouseMove, p, Qt::NoButton, btn);
          QApplication::processEvents();
        }
        send(QEvent::MouseButtonRelease, b, btn, Qt::NoButton);
      });
    }
  }
  {
    int n = 0;
    for (const QString& spec : parser.values(hoverAtOpt)) {
      const QStringList c = spec.split(',');
      bool okx = false, oky = false;
      const int x = c.size() == 2 ? c[0].toInt(&okx) : 0, y = c.size() == 2 ? c[1].toInt(&oky) : 0;
      if (!okx || !oky) {
        std::fprintf(stderr, "error: bad value for --hover: %s (expected x,y, whole numbers)\n", qPrintable(spec));
        return 1;
      }
      QTimer::singleShot(200 + 100 * n++, [&w, x, y] {
        Viewport* v = w.viewport();
        const QPoint at = v->mapFrom(&w, QPoint(x, y));
        QMouseEvent ev(QEvent::MouseMove, QPointF(at), QPointF(v->mapToGlobal(at)), Qt::NoButton, Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(v, &ev);
      });
    }
  }
  {
    int n = 0;
    for (const QString& spec : parser.values(clickOpt)) {
      const QStringList c = spec.split(',');
      if (c.size() != 2) continue;
      QTimer::singleShot(300 + 250 * n++, [&w, c] {
        Viewport* v = w.viewport();
        const QPoint at = v->mapFrom(&w, QPoint(c[0].toInt(), c[1].toInt()));
        auto send = [v, at](QEvent::Type t, Qt::MouseButton btn, Qt::MouseButtons down) {
          QMouseEvent ev(t, QPointF(at), QPointF(v->mapToGlobal(at)), btn, down, Qt::NoModifier);
          QApplication::sendEvent(v, &ev);
        };
        send(QEvent::MouseMove, Qt::NoButton, Qt::NoButton);
        send(QEvent::MouseButtonPress, Qt::LeftButton, Qt::LeftButton);
        send(QEvent::MouseButtonRelease, Qt::LeftButton, Qt::NoButton);
      });
    }
  }
  if (parser.isSet(shot)) {
    const QString out = parser.value(shot), menuName = parser.value(menuOpt);
    QTimer::singleShot(1500, [&w, &app, out, menuName] {
      w.grab();  // the first frame starts preparing big models on other threads: wait for them
      QElapsedTimer t;
      t.start();
      while (w.viewport()->preparing() && t.elapsed() < 60000) QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
      QPixmap pic = w.grab();
      // painted into the picture rather than popped up: a real popup would show on screen and take the mouse
      if (auto* m = menuName.isEmpty() ? nullptr : w.findChild<QMenu*>(menuName))
        if (auto* btn = qobject_cast<QWidget*>(m->parent())) {
          m->ensurePolished();
          m->adjustSize();
          QPainter(&pic).drawPixmap(btn->mapTo(&w, QPoint(0, btn->height())), m->grab());
        }
      pic.save(out);
      app.quit();
    });
  }
  return app.exec();
}
