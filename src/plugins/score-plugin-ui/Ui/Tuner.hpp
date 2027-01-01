#pragma once
#include <Process/Dataflow/Port.hpp>
#include <Process/Monitoring/MonitorLink.hpp>
#include <Process/Monitoring/SampleRing.hpp>

#include <Effect/EffectLayer.hpp>

#include <ossia/math/filters.hpp>

#include <Ui/Monitor/PitchTracker.hpp>
#include <halp/audio.hpp>
#include <halp/controls.hpp>
#include <halp/meta.hpp>

#include <memory>
#include <vector>

/**
 * A tuner: the pitch of the signal, by YIN, as a note, its frequency and how
 * many cents it is off, against a reference for A4.
 */
namespace Ui::Tuner
{
struct TunerMonitor final : Process::Monitor
{
  // SampleRing reads at most half its capacity: 85 ms even at 384 kHz.
  Process::SampleRing ring;
};

struct Layer;

struct Node
{
  halp_meta(name, "Tuner")
  halp_meta(c_name, "Tuner")
  halp_meta(category, "Monitoring/Audio")
  halp_meta(author, "ossia score")
  halp_meta(manual_url, "")
  halp_meta(description, "Shows the note the signal plays, and how many cents it is off")
  halp_meta(uuid, "bc22f3ed-7ee8-4de4-80c4-cae2f372b2d7")
  halp_flag(fully_custom_item);
  using Layer = Ui::Tuner::Layer;

  struct
  {
    halp::dynamic_audio_bus<"Audio", double> audio;
    struct : halp::spinbox_f32<"A4", halp::range{400., 480., 440.}>
    {
      halp_meta(description, "Frequency of the A above middle C, in Hz")
    } reference;
  } inputs;

  struct
  {
  } outputs;

  std::shared_ptr<TunerMonitor> monitor = std::make_shared<TunerMonitor>();

  void prepare(halp::setup s)
  {
    auto& ring = monitor->ring;
    const double rate = s.rate > 0 && ossia::safe_isfinite(s.rate) ? s.rate : 48000.;
    if(ring.rate() != rate)
    {
      ring.restart();
      ring.set_rate(rate);
    }
  }

  void operator()(int frames)
  {
    const int nch = inputs.audio.channels;
    if(frames > 0 && monitor->watched())
      monitor->ring.write(nch, frames, [&](int c) { return inputs.audio[c]; });
  }
};

//! Per view: only a new span of audio advances the display filter.
struct Reading
{
  void reset() noexcept
  {
    last = 0;
    smooth.reset();
    frequency = 0.;
  }

  void refresh(Process::SampleRing& ring)
  {
    ring.provision();
    const int nch = std::min(ring.channels(), 8);
    const auto rate = ring.rate();
    const auto end = ring.written();
    const auto size = std::min<std::size_t>(
        Ui::Monitor::PitchTracker::frameSize(rate), ring.capacity() / 2);
    if(nch == 0 || end < size)
      return reset();
    if(last == end)
      return;

    mix.resize(size);
    if(!ring.read(0, end - size, mix))
      return reset();
    if(nch > 1)
    {
      channel.resize(size);
      for(int c = 1; c < nch; ++c)
      {
        if(!ring.read(c, end - size, channel))
          return reset();
        for(std::size_t i = 0; i < size; ++i)
          mix[i] += channel[i];
      }
      for(auto& v : mix)
        v /= nch;
    }

    const double hz = pitch(mix, rate);
    const auto elapsed = end - last;
    last = end;
    if(hz <= 0.)
    {
      smooth.reset();
      frequency = 0.;
      return;
    }

    // Smooth in cents, not Hz. Never glide through a change of note.
    const double octaves = std::log2(hz);
    if(elapsed >= size || std::abs(octaves - smooth.y) > 1. / 24.)
      smooth.reset();
    frequency = std::exp2(smooth(octaves, ossia::lag_alpha(0.04, elapsed / rate)));
  }

  Ui::Monitor::PitchTracker pitch;
  std::vector<float> channel, mix;
  ossia::one_pole_filter<double> smooth;
  uint64_t last{};
  double frequency{};
};

struct Layer : public Process::EffectLayerView
{
  Layer(
      const Process::ProcessModel& process, const Process::Context& doc,
      QGraphicsItem* parent);

  void paint_impl(QPainter* p) const override;

private:
  double reference() const;

  const Process::ControlInlet* m_reference{};
  Process::MonitorLink* m_link{};
  Reading m_reading;
};
}
