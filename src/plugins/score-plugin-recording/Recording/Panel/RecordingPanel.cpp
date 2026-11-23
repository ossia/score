#include "RecordingPanel.hpp"

#include <Recording/Panel/RecordingPanelWidget.hpp>

#include <score/widgets/HelpInteraction.hpp>

namespace Recording
{
RecordingPanel::RecordingPanel(const score::GUIApplicationContext& ctx)
    : score::PanelDelegate{ctx}
    , m_widget{new RecordingPanelWidget{ctx}}
{
  m_widget->setObjectName("RecordingPanel");
  score::setHelp(
      m_widget, QObject::tr("The processes armed for recording, what they play and "
                            "where their takes go. Arm a process from the Record menu "
                            "of its output or from its node."));
}

RecordingPanel::~RecordingPanel() = default;

QWidget* RecordingPanel::widget()
{
  return m_widget;
}

const score::PanelStatus& RecordingPanel::defaultPanelStatus() const
{
  static const score::PanelStatus status{
      false,
      false,
      Qt::LeftDockWidgetArea,
      4,
      QObject::tr("Recording"),
      "recording",
      QObject::tr("Ctrl+Shift+R")};
  return status;
}

void RecordingPanel::on_modelChanged(score::MaybeDocument, score::MaybeDocument newm)
{
  m_widget->setDocument(newm);
}

std::unique_ptr<score::PanelDelegate>
RecordingPanelFactory::make(const score::GUIApplicationContext& ctx)
{
  return std::make_unique<RecordingPanel>(ctx);
}
}
