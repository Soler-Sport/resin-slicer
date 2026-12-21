// A web page inside a window of the program: Edge WebView2 on Windows (WebPaneWin.cpp, a part of Windows 10 and 11),
// Qt WebEngine elsewhere (WebPaneQt.cpp).
#pragma once

#include <QList>
#include <QNetworkCookie>
#include <QUrl>
#include <QWidget>
#include <functional>
#include <memory>

class WebPane : public QWidget {
 public:
  explicit WebPane(QWidget* parent = nullptr);
  ~WebPane() override;
  void open(const QUrl& url, const QList<QNetworkCookie>& cookies);  // once
  // Runs `script` in the page, now and after each load until the script has fetched kFileUrl: the file, given out once.
  // The script fetches it a second time, in vain, to say that the page is done with the file (`taken`).
  static const char* const kFileUrl;
  void giveFile(const QString& path, const QString& script);
  std::function<void(const QString& reason)> failed;
  std::function<void()> loaded, taken;

#ifdef _WIN32
 protected:
  bool event(QEvent* e) override;
  bool eventFilter(QObject* o, QEvent* e) override;  // moves of the window around it
#endif

 private:
  struct Impl;
  std::unique_ptr<Impl> d_;
};
