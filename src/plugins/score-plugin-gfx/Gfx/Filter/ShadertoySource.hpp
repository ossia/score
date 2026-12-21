#pragma once

#include <Library/ContentSource.hpp>
#include <Scenario/Application/Drops/ScenarioDropHandler.hpp>
#include <score_plugin_gfx_export.h>

class QNetworkAccessManager;

namespace Gfx::Shadertoy
{
SCORE_PLUGIN_GFX_TEST_EXPORT QWidget* makeReviewBrowser(
    const score::GUIApplicationContext&, QWidget* parent, QNetworkAccessManager* transport);

class Source final : public Library::ContentSource
{
  SCORE_CONCRETE("67a8446d-d290-41ff-bf75-ccf31e37ef36")
public:
  QString name() const override;
  QString description() const override;
  QUrl homepage() const override;
  QWidget* makeBrowser(const score::GUIApplicationContext&, QWidget*) const override;
  Library::MediaCredit mediaCreditForFile(const QString&, const QString&, std::stop_token) const override;
};

//! A dropped source page opens review, not a process-creation command.
class LinkDrop final : public Scenario::DropHandler
{
  SCORE_CONCRETE("7aedab03-23bd-4fcc-b4c5-b9c2526342c8")
public:
  bool canDrop(const QMimeData&) const noexcept override;
  bool dragEnter(const Scenario::ScenarioPresenter&, QPointF, const QMimeData&) override;
  bool dragMove(const Scenario::ScenarioPresenter&, QPointF, const QMimeData&) override;
  bool drop(const Scenario::ScenarioPresenter&, QPointF, const QMimeData&) override;
};
class IntervalLinkDrop final : public Scenario::IntervalDropHandler
{
  SCORE_CONCRETE("f41c8465-a51a-4788-b316-74374625ee30")
public:
  bool drop(const score::DocumentContext&, const Scenario::IntervalModel&, QPointF,
            const QMimeData&) override;
};
}
