// rs_handoff <file> [--pipe <name>] [--dir <slm_chitu_send folder>] [--host <ip> --port <n>] [--no-launch]
// Opens slm_chitu_send's picker for a slice file (same path the GUI uses).
//   exit code 0 = picker opened, 1 = failed, 2 = bad usage
#include <QCoreApplication>
#include <QFileInfo>
#include <QTimer>
#include <cstdio>

#include "ScaleXBridge.h"

int main(int argc, char** argv) {
  QCoreApplication app(argc, argv);
  const QStringList a = app.arguments();
  if (a.size() < 2) {
    std::fputs("usage: rs_handoff <file> [--pipe <name>] [--dir <folder>] [--no-launch]\n", stderr);
    return 2;
  }
  ScaleXBridge::Options opt;
  for (int i = 2; i < a.size(); ++i) {
    if (a[i] == "--pipe" && i + 1 < a.size()) opt.pipeName = a[++i];
    else if (a[i] == "--dir" && i + 1 < a.size()) opt.installDir = a[++i];
    else if (a[i] == "--host" && i + 1 < a.size()) opt.host = a[++i];
    else if (a[i] == "--port" && i + 1 < a.size()) opt.port = a[++i].toInt();
    else if (a[i] == "--no-launch") opt.launchIfDown = false;
  }
  ScaleXBridge bridge(opt);
  int code = 1;
  QObject::connect(&bridge, &ScaleXBridge::progress, [](const QString& t) { std::printf("%s\n", t.toUtf8().constData()); });
  QObject::connect(&bridge, &ScaleXBridge::finished, [&](bool ok, const QString& m) {
    std::printf("%s: %s\n", ok ? "OK" : "FAILED", m.toUtf8().constData());
    code = ok ? 0 : 1;
    app.quit();
  });
  QTimer::singleShot(0, [&] { bridge.sendFile(QFileInfo(a[1]).absoluteFilePath()); });
  app.exec();
  return code;
}
