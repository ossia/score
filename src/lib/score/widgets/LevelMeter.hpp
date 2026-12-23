#pragma once
#include <ossia/audio/meters.hpp>

#include <QElapsedTimer>
#include <QWidget>

#include <score_lib_base_export.h>

#include <span>
#include <vector>

namespace score
{
/**
 * A vertical multichannel level meter, in dBFS, drawn like the Audio meter
 * object.
 *
 * Each call to setLevels() brings what happened since the previous one: the
 * meter keeps a falling level, a peak hold and a clip mark per channel, timed
 * on the wall clock so that it behaves the same at any update rate.
 *
 * It lays out the widest channel count seen over the last seconds, so that a
 * signal whose width changes does not make it jump. Channels that do not have
 * three pixels each share a bar, which shows the loudest of them.
 *
 * A click clears the clip marks.
 */
class SCORE_LIB_BASE_EXPORT LevelMeter : public QWidget
{
public:
  struct Channel
  {
    float peak{}; //!< linear, since the previous update
    float rms{};  //!< linear, over the same span
    bool clipped{};
  };

  explicit LevelMeter(QWidget* parent = nullptr);
  ~LevelMeter() override;

  void setLevels(std::span<const Channel> channels);
  //! Nothing is running: the meter keeps its layout and dims.
  void setInactive();

  //! Channels currently laid out.
  int channelCount() const noexcept { return int(m_channels.size()); }
  bool anyClipped() const noexcept;
  void resetClips();

  void setScaleVisible(bool b);

  QSize sizeHint() const override;
  QSize minimumSizeHint() const override;

protected:
  void paintEvent(QPaintEvent*) override;
  void mousePressEvent(QMouseEvent*) override;

private:
  struct State
  {
    ossia::meters::peak_hold peak;
    ossia::meters::peak_hold rms;
    ossia::meters::peak_hold hold;
    bool clipped{};
  };

  void resizeChannels(std::size_t n);

  std::vector<State> m_channels;
  QElapsedTimer m_clock;
  qint64 m_last{};
  qint64 m_widestSince{};
  bool m_active{};
  bool m_scale{true};
};
}
