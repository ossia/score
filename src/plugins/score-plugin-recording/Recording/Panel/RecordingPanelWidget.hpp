#pragma once
#include <score/document/DocumentContext.hpp>

#include <QElapsedTimer>
#include <QPointer>
#include <QTimer>
#include <QWidget>

#include <score_plugin_recording_export.h>

#include <memory>
#include <optional>
#include <vector>

class QVBoxLayout;
class QLabel;
class QToolButton;
namespace Process
{
class ProcessModel;
class Port;
}
namespace Execution
{
class PortTap;
}
namespace Recording
{
class ApplicationPlugin;

class SCORE_PLUGIN_RECORDING_EXPORT RecordingPanelWidget final : public QWidget
{
public:
  explicit RecordingPanelWidget(const score::GUIApplicationContext& ctx);
  ~RecordingPanelWidget() override;

  void setDocument(const score::DocumentContext* doc);

  //! One armed process, or one that asked for the takes: it has no port
  struct Row
  {
    QPointer<const Process::ProcessModel> process;
    QPointer<const Process::Port> port;
    QWidget* widget{};
    QToolButton* arm{};
    QWidget* meter{};
    QLabel* where{};
    std::unique_ptr<Execution::PortTap> tap;
    QElapsedTimer tapAsked;
    //! 0 to 1: the level of a sound, or how lit the light of notes and values
    float level{};
  };
  const std::vector<std::unique_ptr<Row>>& rows() const noexcept { return m_rows; }
  //! Reads what the armed processes played since the last call
  void refreshLevels();

private:
  void rebuild();
  Row& addRow(const Process::ProcessModel& p, const Process::Port* port);
  void select(const Process::ProcessModel& p);

  const score::GUIApplicationContext& m_ctx;
  const score::DocumentContext* m_doc{};
  QPointer<QObject> m_document;
  QVBoxLayout* m_list{};
  QLabel* m_empty{};
  std::vector<std::unique_ptr<Row>> m_rows;
  QTimer m_timer;
};
}
