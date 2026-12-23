#include "WebPane.h"

#include <windows.h>
#include <shlwapi.h>
#include <wrl.h>

#include <QCoreApplication>
#include <QDir>
#include <QEvent>
#include <QFileInfo>
#include <QPointer>
#include <QStandardPaths>
#include <QtMath>

#include "Lang.h"
#include "webview2/WebView2.h"

using Microsoft::WRL::Callback;
using Microsoft::WRL::ComPtr;

namespace {

const wchar_t* wide(const QString& s) { return reinterpret_cast<const wchar_t*>(s.utf16()); }

}  // namespace

const char* const WebPane::kFileUrl = "/resin-slicer-file";  // on the server of the page, which never hears of it

struct WebPane::Impl {
  WebPane* pane;
  QUrl url;
  QList<QNetworkCookie> cookies;
  QString file, script;  // what the page has not taken yet
  ComPtr<ICoreWebView2Environment> environment;
  ComPtr<ICoreWebView2> view;
  ComPtr<ICoreWebView2Controller> controller;

  static void fail(const QPointer<WebPane>& pane, HRESULT code) {
    if (pane && pane->failed)
      pane->failed(lang::tr("manager.page.noEngine").arg(static_cast<quint32>(code), 8, 16, QLatin1Char('0')));
  }
  // From the size Qt gives the pane, not from its native window: a pane laid out while hidden gets its Resize event
  // before Qt resizes the native window, which then still has the 640x480 the pane was made with.
  void fit() const {
    if (!controller) return;
    const qreal r = pane->devicePixelRatioF();
    controller->put_Bounds(
        RECT{0, 0, static_cast<LONG>(qCeil(pane->width() * r)), static_cast<LONG>(qCeil(pane->height() * r))});
  }
  HRESULT show();
  HRESULT answerFile(ICoreWebView2WebResourceRequestedEventArgs* args);
  void runScript() const {
    if (view && !file.isEmpty()) view->ExecuteScript(wide(script), nullptr);
  }
};

WebPane::WebPane(QWidget* parent) : QWidget(parent), d_(new Impl{this}) {
  setAttribute(Qt::WA_DontCreateNativeAncestors);
  setAttribute(Qt::WA_NativeWindow);
}

WebPane::~WebPane() {
  if (d_->controller) d_->controller->Close();
}

bool WebPane::event(QEvent* e) {
  if (e->type() == QEvent::Resize) d_->fit();
  if (e->type() == QEvent::Show && d_->controller) {
    d_->fit();
    d_->controller->put_IsVisible(TRUE);
  }
  if (e->type() == QEvent::Hide) {
    if (d_->controller) d_->controller->put_IsVisible(FALSE);  // a page nobody sees draws nothing
    // the keyboard was in the page: without this the shortcuts of the program stay dead
    const HWND top = reinterpret_cast<HWND>(window()->winId());
    if (top == GetForegroundWindow()) SetFocus(top);
  }
  return QWidget::event(e);
}

bool WebPane::eventFilter(QObject* o, QEvent* e) {
  if (e->type() == QEvent::Move && d_->controller) d_->controller->NotifyParentWindowPositionChanged();  // its drop-downs
  return QWidget::eventFilter(o, e);
}

void WebPane::giveFile(const QString& path, const QString& script) {
  d_->file = path;
  d_->script = script;
  d_->runScript();
}

void WebPane::open(const QUrl& url, const QList<QNetworkCookie>& cookies) {
  d_->url = url;
  d_->cookies = cookies;
  window()->installEventFilter(this);
  const QPointer<WebPane> self(this);
  using Create = HRESULT(STDAPICALLTYPE*)(PCWSTR, PCWSTR, ICoreWebView2EnvironmentOptions*,
                                          ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler*);
  const QString loader = QDir::toNativeSeparators(QCoreApplication::applicationDirPath() + "/WebView2Loader.dll");
  const HMODULE dll = LoadLibraryW(wide(loader));
  const auto create =
      dll ? reinterpret_cast<Create>(GetProcAddress(dll, "CreateCoreWebView2EnvironmentWithOptions")) : nullptr;
  if (!create) return Impl::fail(self, HRESULT_FROM_WIN32(GetLastError()));
  CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);  // Qt does it itself, but not on every platform plugin

  const QString profile = QDir::toNativeSeparators(
      QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + "/ResinSlicer/webview");
  HWND window = reinterpret_cast<HWND>(winId());
  if (!IsWindow(window)) window = HWND_MESSAGE;  // the offscreen platform of scripted runs has no real windows

  const auto controllerReady = [self](HRESULT result, ICoreWebView2Controller* controller) -> HRESULT {
    if (!self) {  // closed meanwhile
      if (controller) controller->Close();
      return S_OK;
    }
    if (SUCCEEDED(result)) {
      self->d_->controller = controller;
      self->d_->fit();
      controller->put_IsVisible(self->isVisible());
      result = self->d_->show();
    }
    if (FAILED(result)) Impl::fail(self, result);
    return S_OK;
  };
  const auto environmentReady = [self, window, controllerReady](HRESULT result, ICoreWebView2Environment* env) -> HRESULT {
    if (!self) return S_OK;
    if (SUCCEEDED(result)) {
      self->d_->environment = env;
      result = env->CreateCoreWebView2Controller(
          window, Callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>(controllerReady).Get());
    }
    if (FAILED(result)) Impl::fail(self, result);
    return S_OK;
  };
  const HRESULT hr =
      create(nullptr, wide(profile), nullptr,
             Callback<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler>(environmentReady).Get());
  if (FAILED(hr)) Impl::fail(self, hr);
}

HRESULT WebPane::Impl::show() {
  ComPtr<ICoreWebView2_2> view2;
  ComPtr<ICoreWebView2CookieManager> jar;
  HRESULT hr = controller->get_CoreWebView2(&view);
  if (SUCCEEDED(hr)) hr = view.As(&view2);
  if (SUCCEEDED(hr)) hr = view2->get_CookieManager(&jar);
  if (FAILED(hr)) return hr;

  for (const QNetworkCookie& c : cookies) {
    ComPtr<ICoreWebView2Cookie> cookie;
    const QString name = QString::fromUtf8(c.name()), value = QString::fromUtf8(c.value());
    const QString domain = c.domain().isEmpty() ? url.host() : c.domain();
    const QString path = c.path().isEmpty() ? QStringLiteral("/") : c.path();
    hr = jar->CreateCookie(wide(name), wide(value), wide(domain), wide(path), &cookie);
    if (FAILED(hr)) return hr;
    cookie->put_IsHttpOnly(c.isHttpOnly());
    cookie->put_IsSecure(c.isSecure());
    hr = jar->AddOrUpdateCookie(cookie.Get());
    if (FAILED(hr)) return hr;
  }

  // the pane closes the view before it goes, so the callbacks may use it
  EventRegistrationToken token{};
  const auto requested = [this](ICoreWebView2*, ICoreWebView2WebResourceRequestedEventArgs* args) -> HRESULT {
    return answerFile(args);
  };
  const auto loaded = [this](ICoreWebView2*, ICoreWebView2NavigationCompletedEventArgs*) -> HRESULT {
    if (pane->loaded) pane->loaded();
    runScript();
    return S_OK;
  };
  const QString address = url.toString(QUrl::FullyEncoded);
  hr = view->AddWebResourceRequestedFilter(wide(address + kFileUrl), COREWEBVIEW2_WEB_RESOURCE_CONTEXT_ALL);
  if (SUCCEEDED(hr))
    hr = view->add_WebResourceRequested(Callback<ICoreWebView2WebResourceRequestedEventHandler>(requested).Get(), &token);
  if (SUCCEEDED(hr))
    hr = view->add_NavigationCompleted(Callback<ICoreWebView2NavigationCompletedEventHandler>(loaded).Get(), &token);
  return SUCCEEDED(hr) ? view->Navigate(wide(address)) : hr;
}

HRESULT WebPane::Impl::answerFile(ICoreWebView2WebResourceRequestedEventArgs* args) {
  ComPtr<IStream> stream;
  const QString path = QDir::toNativeSeparators(std::exchange(file, QString()));
  if (path.isEmpty() && pane->taken) pane->taken();
  const bool ok = !path.isEmpty() &&
                  SUCCEEDED(SHCreateStreamOnFileEx(wide(path), STGM_READ | STGM_SHARE_DENY_WRITE, 0, FALSE, nullptr, &stream));
  const QString headers = QStringLiteral("Content-Type: application/octet-stream\r\nContent-Length: %1")
                              .arg(ok ? QFileInfo(path).size() : 0);
  ComPtr<ICoreWebView2WebResourceResponse> answer;
  const HRESULT hr = environment->CreateWebResourceResponse(stream.Get(), ok ? 200 : 404, ok ? L"OK" : L"Not Found",
                                                            wide(headers), &answer);
  return SUCCEEDED(hr) ? args->put_Response(answer.Get()) : hr;
}
