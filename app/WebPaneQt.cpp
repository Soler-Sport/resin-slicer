#include "WebPane.h"

#include <QFile>
#include <QVBoxLayout>
#include <QWebEngineCookieStore>
#include <QWebEnginePage>
#include <QWebEngineProfile>
#include <QWebEngineUrlRequestJob>
#include <QWebEngineUrlScheme>
#include <QWebEngineUrlSchemeHandler>
#include <QWebEngineView>
#include <utility>

const char* const WebPane::kFileUrl = "resin-slicer:file";

namespace {

// Qt wants its own schemes known before the application object exists.
[[maybe_unused]] const bool kRegistered = [] {
  QWebEngineUrlScheme scheme("resin-slicer");
  scheme.setSyntax(QWebEngineUrlScheme::Syntax::Path);
  scheme.setFlags(QWebEngineUrlScheme::SecureScheme | QWebEngineUrlScheme::CorsEnabled | QWebEngineUrlScheme::FetchApiAllowed);
  QWebEngineUrlScheme::registerScheme(scheme);
  return true;
}();

class FileOnce : public QWebEngineUrlSchemeHandler {
 public:
  QString file;
  std::function<void()> again;  // asked for once more after the file was given out
  void requestStarted(QWebEngineUrlRequestJob* job) override {
    auto* f = new QFile(std::exchange(file, QString()), job);
    if (f->fileName().isEmpty() && again) again();
    if (f->fileName().isEmpty() || !f->open(QIODevice::ReadOnly)) return job->fail(QWebEngineUrlRequestJob::UrlNotFound);
    job->setAdditionalResponseHeaders({{"Access-Control-Allow-Origin", "*"}});
    job->reply("application/octet-stream", f);
  }
};

}  // namespace

struct WebPane::Impl {
  FileOnce handler;
  QString script;
  QWebEngineProfile profile;             // keeps nothing on disk
  std::unique_ptr<QWebEngineView> view;  // goes before its profile
  void runScript() const {
    if (view && !handler.file.isEmpty()) view->page()->runJavaScript(script);
  }
};

WebPane::WebPane(QWidget* parent) : QWidget(parent), d_(new Impl) {}

WebPane::~WebPane() = default;

void WebPane::giveFile(const QString& path, const QString& script) {
  d_->handler.file = path;
  d_->script = script;
  d_->runScript();
}

void WebPane::open(const QUrl& url, const QList<QNetworkCookie>& cookies) {
  d_->handler.again = [this] {
    if (taken) taken();
  };
  d_->profile.installUrlSchemeHandler("resin-slicer", &d_->handler);
  for (const QNetworkCookie& c : cookies) d_->profile.cookieStore()->setCookie(c, url);
  d_->view = std::make_unique<QWebEngineView>();
  d_->view->setPage(new QWebEnginePage(&d_->profile, d_->view.get()));
  auto* box = new QVBoxLayout(this);
  box->setContentsMargins(0, 0, 0, 0);
  box->addWidget(d_->view.get());
  connect(d_->view.get(), &QWebEngineView::loadFinished, this, [this] {
    if (loaded) loaded();
    d_->runScript();
  });
  d_->view->load(url);
}
