#pragma once
#include <QLabel>

namespace Scenario
{
//! Off, armed, or waiting for its expression to be true during playback
class TriggerStateLabel final : public QLabel
{
public:
  explicit TriggerStateLabel(QWidget* parent = nullptr);

  void setWaiting(bool b);

private:
  void paintEvent(QPaintEvent* event) override;

  bool m_waiting{};
};
}
