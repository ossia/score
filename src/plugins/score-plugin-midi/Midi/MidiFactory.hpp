#pragma once
#include <Process/GenericProcessFactory.hpp>

#include <Midi/MidiPresenter.hpp>
#include <Midi/MidiProcess.hpp>
#include <Midi/MidiStyle.hpp>
#include <Midi/MidiView.hpp>

namespace Midi
{
using ProcessFactory = Process::ProcessFactory_T<Midi::ProcessModel>;
class LayerFactory final
    : public Process::LayerFactory_T<Midi::ProcessModel, Midi::Presenter, Midi::View>
{
  //! The colour of its notes
  QColor schematicColor(const Process::ProcessModel&) const override
  {
    return MidiStyle::instance().noteBaseBrush.color();
  }
};
}
