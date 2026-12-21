#pragma once
#include <QDesktopServices>
#include <QObject>
#include <QUrl>
#include <wobjectimpl.h>

namespace
{
// Observe the system-browser request without launching a browser on CI.
class DesktopHandoff final : public QObject
{
  W_OBJECT(DesktopHandoff)
public:
  DesktopHandoff() { QDesktopServices::setUrlHandler("https", this, "open"); }
  ~DesktopHandoff() override { QDesktopServices::unsetUrlHandler("https"); }
  void open(const QUrl& value) { url = value; }
  W_SLOT(open)
  QUrl url;
};
W_OBJECT_IMPL(DesktopHandoff)
}
