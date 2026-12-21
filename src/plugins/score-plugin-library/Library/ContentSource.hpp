#pragma once
#include <Library/MediaCredit.hpp>
#include <score/plugins/InterfaceList.hpp>

#include <QString>
#include <QUrl>

#include <score_plugin_library_export.h>

#include <stop_token>

class QWidget;
namespace score
{
struct GUIApplicationContext;
}
namespace Library
{
//! A Discover provider. Constructing one must not touch the network or credentials.
class SCORE_PLUGIN_LIBRARY_EXPORT ContentSource : public score::InterfaceBase
{
  SCORE_INTERFACE(ContentSource, "f96f6f43-ea4c-46af-9bc2-72cfd44142cc")
public:
  ~ContentSource() override;
  virtual QString name() const = 0;
  virtual QString description() const = 0;
  virtual QUrl homepage() const = 0;
  virtual QWidget*
  makeBrowser(const score::GUIApplicationContext&, QWidget* parent) const = 0;
  //! Called on a worker thread; empty for files the provider did not verify.
  virtual MediaCredit mediaCreditForFile(const QString&, const QString&, std::stop_token) const
  {
    return {};
  }
};

class SCORE_PLUGIN_LIBRARY_EXPORT ContentSourceList final
    : public score::InterfaceList<ContentSource>
{
public:
  ~ContentSourceList() override;
};
}
