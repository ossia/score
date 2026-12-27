#pragma once
#include <Process/GenericProcessFactory.hpp>
#include <Process/HeaderDelegate.hpp>

#include <Clips/Track/TrackModel.hpp>
#include <Clips/Track/TrackPresenter.hpp>
#include <Clips/Track/TrackView.hpp>

namespace score
{
class QGraphicsPixmapToggle;
}
namespace Clips::Track
{
//! The name of the track, what it plays, and whether it records.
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
  void showRecording();

  score::QGraphicsPixmapToggle* m_arm{};
  qint64 m_armIcon{};
  QPointer<QGraphicsProxyWidget> m_editor;
};

using LayerFactory = Process::LayerFactory_T<Model, Presenter, View, HeaderDelegate>;
}
