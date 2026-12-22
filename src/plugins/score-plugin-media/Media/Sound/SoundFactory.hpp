#pragma once
#include <Process/GenericProcessFactory.hpp>

#include <Media/Sound/SoundMetadata.hpp>
#include <Media/Sound/SoundModel.hpp>
#include <Media/Sound/SoundPresenter.hpp>
#include <Media/Sound/SoundView.hpp>

namespace Media
{
namespace Sound
{
using ProcessFactory = Process::ProcessFactory_T<Sound::ProcessModel>;
class LayerFactory final
    : public Process::LayerFactory_T<
          Sound::ProcessModel, Sound::LayerPresenter, Sound::LayerView>
{
  //! Its waveform's envelope, from the levels computed when the file was read
  void paintSchematic(
      QPainter& p, const Process::ProcessModel& proc, const QRectF& rect,
      const TimeVal& duration) const override;
  QColor schematicColor(const Process::ProcessModel&) const override;
};
}
}
