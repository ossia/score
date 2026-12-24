#include <Audio/Settings/Model.hpp>
#include <Audio/Settings/PortLists.hpp>
#include <Audio/Settings/PortNames.hpp>

#include <score/command/Dispatchers/SettingsCommandDispatcher.hpp>
#include <score/widgets/AddRemoveList.hpp>

namespace Audio::Settings
{
void loadPortLists(const Model& m, score::AddRemoveList& in, score::AddRemoveList& out)
{
  const auto [inputs, outputs] = openedPortNames(m);
  in.load(inputs, inputs.size());
  out.load(outputs, outputs.size());
}

void editPortLists(
    Model& m, score::AddRemoveList& in, score::AddRemoveList& out,
    score::SettingsCommandDispatcher& disp)
{
  const auto edit = [&](score::AddRemoveList& changed, score::AddRemoveList& other) {
    changed.setSameName(&samePortName);
    QObject::connect(
        &changed, &score::AddRemoveList::changed, &other,
        [&m, &in, &out, &changed, &other, &disp] {
      score::AddRemoveList::sanitize(&changed, &other);
      disp.submitDeferredCommand<SetModelInputNames>(m, in.content());
      disp.submitDeferredCommand<SetModelOutputNames>(m, out.content());
    });
  };
  edit(in, out);
  edit(out, in);
}
}
