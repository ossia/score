#include <Process/Dataflow/Cable.hpp>
#include <Process/Dataflow/InletSources.hpp>

#include <score/document/DocumentInterface.hpp>

#include <core/document/Document.hpp>

#include <ossia/detail/algorithms.hpp>

namespace Process
{
bool hasCableOn(const Port& port)
{
  if(port.cables().empty())
    return false;
  auto doc = score::IDocument::try_documentFromObject(port);
  return !doc || ossia::any_of(port.cables(), [&](const Path<Cable>& path) {
    const auto cable = path.try_find(doc->context());
    return !cable || cable->enabled();
  });
}

bool isFed(const Port& port)
{
  if(auto inlet = qobject_cast<const Inlet*>(&port))
    return (inlet->address().isSet() && inlet->addressUse() != AddressUse::Off)
           || hasCableOn(*inlet);
  return port.address().isSet() || !port.cables().empty();
}
}
