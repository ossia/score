#pragma once
#include <Library/ContentSource.hpp>

namespace Library
{
class MetSource final : public ContentSource
{
  SCORE_CONCRETE("288e2214-01ca-40aa-86b6-8e88d222cb4e")
public:
  QString name() const override;
  QString description() const override;
  QUrl homepage() const override;
  QWidget* makeBrowser(const score::GUIApplicationContext&, QWidget*) const override;
  MediaCredit mediaCreditForFile(const QString&, const QString&, std::stop_token) const override;
};
}
