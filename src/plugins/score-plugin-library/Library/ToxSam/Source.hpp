#pragma once
#include <Library/ContentSource.hpp>

namespace Library
{
class ToxSamSource final : public ContentSource
{
  SCORE_CONCRETE("bb8713d1-538d-4c49-a0a5-ce04d47c55a2")
public:
  QString name() const override;
  QString description() const override;
  QUrl homepage() const override;
  QWidget* makeBrowser(const score::GUIApplicationContext&, QWidget*) const override;
  MediaCredit mediaCreditForFile(const QString&, const QString&, std::stop_token) const override;
};
}
