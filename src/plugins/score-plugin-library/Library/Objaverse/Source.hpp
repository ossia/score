#pragma once
#include <Library/ContentSource.hpp>

namespace Library
{
class ObjaverseSource final : public ContentSource
{
  SCORE_CONCRETE("8b71ef73-8486-4e32-944b-a51fa2338ca9")
public:
  QString name() const override;
  QString description() const override;
  QUrl homepage() const override;
  QWidget* makeBrowser(const score::GUIApplicationContext&, QWidget*) const override;
  MediaCredit mediaCreditForFile(const QString&, const QString&, std::stop_token) const override;
};
}
