#pragma once
#include <State/Address.hpp>

#include <Audio/PortGain.hpp>
#include <Execution/Telemetry.hpp>

#include <score/widgets/DoubleSlider.hpp>
#include <score/widgets/LevelMeter.hpp>

#include <QAbstractButton>
#include <QElapsedTimer>
#include <QPoint>
#include <QPointer>
#include <QToolButton>
#include <QWidget>

#include <nano_signal_slot.hpp>

#include <functional>
#include <utility>
#include <vector>

class QLabel;
class QMenu;
class QMimeData;
class QVBoxLayout;
namespace ossia
{
class audio_parameter;
namespace net
{
class node_base;
}
}
namespace score
{
struct DocumentContext;
}
namespace Scenario
{
class IntervalModel;
}

namespace Mixer
{
enum class StripWidth
{
  Narrow,
  Normal,
  Wide
};

//! A strip's name, over a bar of the colour of what it stands for. Painted:
//! the deployment builds of Qt have no style sheets.
class StripTitle final : public QAbstractButton
{
public:
  using QAbstractButton::QAbstractButton;
  void setColor(const QColor& c);

  std::function<void()> doubleClicked;
  //! What dragging the name carries: without it, the name is not dragged.
  std::function<QMimeData*()> dragData;

protected:
  void paintEvent(QPaintEvent*) override;
  void mousePressEvent(QMouseEvent*) override;
  void mouseMoveEvent(QMouseEvent*) override;
  void mouseReleaseEvent(QMouseEvent*) override;
  void mouseDoubleClickEvent(QMouseEvent*) override;
  void keyPressEvent(QKeyEvent*) override;

private:
  QPoint m_pressedAt;
  QColor m_color{Qt::transparent};
  bool m_pressed{};
};

//! A toggle whose checked state stands out in its own colour.
class ColorToggle final : public QToolButton
{
public:
  ColorToggle(const QColor& on, QWidget* parent);

protected:
  void paintEvent(QPaintEvent*) override;

private:
  QColor m_on;
};

//! A slider dragged from where it is: a press alone changes nothing, so that
//! a double click is one change, from the value to the default.
class DragSlider : public score::DoubleSlider
{
public:
  DragSlider(Qt::Orientation ort, QWidget* parent);

  //! Escape during a drag, or a drag that is back where it started: what it
  //! changed goes back, with nothing to undo.
  std::function<void()> cancelled;

protected:
  //! Pixels between the two ends of what is painted.
  virtual double travel() const = 0;
  //! The value some keyboard steps away, or tenths of steps.
  virtual double stepped(int steps, bool fine) const = 0;

  bool event(QEvent*) override;
  void focusOutEvent(QFocusEvent*) override;
  void keyReleaseEvent(QKeyEvent*) override;

  void mousePressEvent(QMouseEvent*) override;
  void mouseMoveEvent(QMouseEvent*) override;
  void mouseReleaseEvent(QMouseEvent*) override;
  void keyPressEvent(QKeyEvent*) override;
  //! A right click types a value: the strip's menu stays closed.
  void contextMenuEvent(QContextMenuEvent*) override;

private:
  double along(const QMouseEvent& e) const;
  bool handles(const QKeyEvent& e) const;
  void endKeys();

  double m_grabbedAt{};
  double m_grabbedValue{};
  bool m_held{};
  bool m_moved{};
  bool m_keys{};
};

//! A vertical fader on the scale of the meters: 0 dB at the top, silence just
//! under -60 dB at the bottom.
class GainFader final : public DragSlider
{
public:
  explicit GainFader(QWidget* parent);

  //! The gain that the fader is for, which can be under its scale.
  std::function<double()> gain;

  //! Height of the cap: its centre travels from half of it to the height less
  //! half of it.
  static int capHeight() noexcept;

  static double positionToGain(double p) noexcept;
  static double gainToPosition(double g) noexcept;

  double map(double position) const override;
  double unmap(double db) const override;

  void createPopup(QPoint pos) override;

protected:
  double travel() const override;
  double stepped(int steps, bool fine) const override;
  void paintEvent(QPaintEvent*) override;
};

//! Balance between the first two channels: centre is unity on both.
class PanSlider final : public DragSlider
{
public:
  explicit PanSlider(QWidget* parent);

  static std::pair<double, double> weights(double position) noexcept;
  static double position(double left, double right) noexcept;

protected:
  double travel() const override;
  double stepped(int steps, bool fine) const override;
  void paintEvent(QPaintEvent*) override;
};

//! What every strip has: a name, a meter next to a fader, and a value readout.
class Strip : public QWidget
{
public:
  Strip(const score::DocumentContext& ctx, QWidget* parent);
  ~Strip() override;

  void setStripWidth(StripWidth w);
  StripWidth stripWidth() const noexcept { return m_width; }

  //! Reads the strip's meter from the latest telemetry update.
  virtual void updateMeter(const Execution::Telemetry& t);
  //! Picks up values that do not notify, e.g. a device gain set by automation.
  virtual void poll() { }

  void setHighlighted(bool b);

  //! Adds what the menu of every strip has.
  std::function<void(QMenu&)> fillPanelMenu;

protected:
  //! Shows the meter's channels, or only the listed ones. Subscribed to only
  //! while the strip is visible.
  void setMeter(
      std::function<Execution::Telemetry::Meter()> subscribe,
      std::vector<int> channels = {});
  void setGainReadout(double gain);
  //! What the metered signal goes through before it is used: the meter shows
  //! it scaled by this.
  virtual double meterGain(int channel) const noexcept { return 1.; }
  void setTitle(const QString& t);
  void setTitleColor(const QColor& c);
  void resizeEvent(QResizeEvent*) override;
  void showEvent(QShowEvent*) override;
  void hideEvent(QHideEvent*) override;
  void contextMenuEvent(QContextMenuEvent*) override;
  void paintEvent(QPaintEvent*) override;
  virtual void fillContextMenu(QMenu&) { }
  //! What it takes to compute the signal, when it is measured.
  virtual QString loadText(const Execution::Telemetry& t) { return {}; }

  const score::DocumentContext& m_context;
  QVBoxLayout* m_layout{};
  QVBoxLayout* m_meterColumn{};
  StripTitle* m_title{};
  QLabel* m_badge{};
  score::LevelMeter* m_meter{};
  GainFader* m_fader{};
  QLabel* m_readout{};
  QWidget* m_controls{};
  QWidget* m_buttons{};
  QPointer<Execution::Telemetry> m_telemetry;

private:
  void elideTitle();
  void updateMetrics();
  void subscribe();
  void unsubscribe();

  QString m_titleText;
  std::function<Execution::Telemetry::Meter()> m_subscribe;
  Execution::Telemetry::Meter m_meterHandle;
  std::vector<int> m_channels;
  std::vector<score::LevelMeter::Channel> m_levels;
  StripWidth m_width{StripWidth::Normal};
  bool m_highlighted{};
};

//! An interval marked as a group.
class BusStrip final : public Strip
{
public:
  BusStrip(
      const Scenario::IntervalModel& itv, const score::DocumentContext& ctx,
      QWidget* parent);
  ~BusStrip() override;

  const Scenario::IntervalModel& interval() const noexcept { return m_model; }

private:
  //! The CPU share of every process in the group.
  QString loadText(const Execution::Telemetry& t) override;
  void fillContextMenu(QMenu&) override;
  void syncFromModel();
  void syncGain();
  void syncPan();
  void syncButtons();
  void syncTitle();

  const Scenario::IntervalModel& m_model;
  QToolButton* m_mute{};
  QToolButton* m_solo{};
  QToolButton* m_propagate{};
  PanSlider* m_pan{};
  QObject* m_cableWatch{};
  QPointer<QWidget> m_channelGains;

  std::vector<QPointer<const Process::ProcessModel>> m_processes;
  QElapsedTimer m_processesAge;
};

//! A parameter of the audio device: a hardware channel, the main input or
//! output, or a bus.
class PortStrip final
    : public Strip
    , public Nano::Observer
{
public:
  enum class Meter
  {
    HardwareInputs,
    HardwareOutputs,
    //! What a bus carries.
    Virtual,
  };
  //! `channels`: which channels of the hardware meter are this port's, all
  //! of them when empty.
  PortStrip(
      ossia::audio_parameter& param, Meter meter, std::vector<int> channels,
      const score::DocumentContext& ctx, QWidget* parent);
  ~PortStrip() override;

  //! None once its node is removed.
  const ossia::audio_parameter* param() const noexcept { return m_param; }
  //! Whether a strip made for that would be the same as this one.
  bool shows(
      const ossia::audio_parameter& param, Meter meter,
      const std::vector<int>& channels) const;

  void poll() override;

private:
  void fillContextMenu(QMenu&) override;
  void onNodeRemoved(const ossia::net::node_base&);

  double meterGain(int channel) const noexcept override;

  ossia::audio_parameter* m_param{};
  State::Address m_address;
  std::vector<int> m_portChannels;
  double m_shownGain{-1.};
  Audio::PortGainGesture m_gesture;
  Meter m_meterKind{};
};
}
