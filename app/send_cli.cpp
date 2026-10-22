// rs_send <host[:port]> <file.goo> [--start] [--abort-running]
// Uploads a Goo file to an EL3D-5 printer; prints progress and the final message.
//   exit code 0 = done, 1 = failed / refused, 2 = bad usage
#include <QCoreApplication>
#include <cstdio>

#include "El3d5Client.h"

int main(int argc, char** argv) {
  QCoreApplication app(argc, argv);
  const QStringList a = app.arguments();
  if (a.size() < 3) {
    std::fputs("usage: rs_send <host[:port]> <file.goo> [--start] [--abort-running]\n", stderr);
    return 2;
  }
  QString host = a[1];
  int port = 8080;
  const int colon = host.indexOf(':');
  if (colon > 0) {
    port = host.mid(colon + 1).toInt();
    host = host.left(colon);
  }
  El3d5Client::Options opt;
  opt.startPrint = a.contains("--start");
  opt.abortRunningPrint = a.contains("--abort-running");

  El3d5Client client(host, port);
  QString msg;
  QString lastStage;
  const bool ok = client.send(
      a[2], opt,
      [&](qint64 done, qint64 total, const QString& stage) {
        if (stage != lastStage || (total > 0 && done == total)) {
          std::printf("%s %lld/%lld\n", stage.toUtf8().constData(), static_cast<long long>(done), static_cast<long long>(total));
          lastStage = stage;
        }
      },
      nullptr, msg);
  std::printf("%s: %s\n", ok ? "OK" : "FAILED", msg.toUtf8().constData());
  return ok ? 0 : 1;
}
