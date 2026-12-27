#pragma once
#include <Process/GenericProcessFactory.hpp>
#include <Process/HeaderDelegate.hpp>
#include <Process/TextEditor.hpp>

#include <Clips/Track/TrackModel.hpp>
#include <Clips/Track/TrackPresenter.hpp>
#include <Clips/Track/TrackView.hpp>

#include <QPointer>

namespace Clips::Track
{
//! The name of the track and what it plays.
class SCORE_PLUGIN_CLIPS_TEST_EXPORT HeaderDelegate final : public Process::DefaultHeaderDelegate
{
public:
  HeaderDelegate(const Process::ProcessModel& track, const Process::Context& ctx);
  ~HeaderDelegate() override;

  void updateText() override;

  //! Where the name is
  [[nodiscard]] QRectF nameRect() const;
  void editName();

private:
  void paint(QPainter* painter, const QStyleOptionGraphicsItem* option, QWidget* widget)
      override;
  QPointer<Process::TextEditor> m_editor;
};

using LayerFactory = Process::LayerFactory_T<Model, Presenter, View, HeaderDelegate>;
}
