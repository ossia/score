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

  //! Its text is shortened in a narrow panel
  QSize minimumSizeHint() const override;

private:
  void paintEvent(QPaintEvent* event) override;

  bool m_waiting{};
};
}
