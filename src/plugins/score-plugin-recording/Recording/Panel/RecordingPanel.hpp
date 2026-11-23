#pragma once
#include <score/plugins/panel/PanelDelegate.hpp>
#include <score/plugins/panel/PanelDelegateFactory.hpp>

#include <score_plugin_recording_export.h>

namespace Recording
{
class RecordingPanelWidget;

/**
 * The processes armed for recording in the document, on the left next to the
 * device explorer: for each, its arm toggle, what it plays (a level for sound,
 * a light for notes and values) and where its take goes. The Record and
 * Capture buttons of the transport are at its top.
 */
class SCORE_PLUGIN_RECORDING_EXPORT RecordingPanel final : public score::PanelDelegate
{
public:
  explicit RecordingPanel(const score::GUIApplicationContext& ctx);
  ~RecordingPanel() override;

  RecordingPanelWidget& panel() const noexcept { return *m_widget; }

private:
  QWidget* widget() override;
  const score::PanelStatus& defaultPanelStatus() const override;
  void on_modelChanged(score::MaybeDocument oldm, score::MaybeDocument newm) override;

  RecordingPanelWidget* m_widget{};
};

class RecordingPanelFactory final : public score::PanelDelegateFactory
{
  SCORE_CONCRETE("7d3e8c42-1b5f-4a6e-9c07-2f81d6a4b953")

  std::unique_ptr<score::PanelDelegate>
  make(const score::GUIApplicationContext& ctx) override;
};
}
