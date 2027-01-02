#include "Sampler.hpp"

#include <Process/Commands/SetControlValue.hpp>
#include <Process/Dataflow/WidgetInlets.hpp>
#include <Process/Process.hpp>
#include <Process/ProcessList.hpp>

#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Metadata/ChangeElementName.hpp>

#include <score/application/ApplicationContext.hpp>
#include <score/document/DocumentContext.hpp>
#include <score/tools/FilePath.hpp>

#include <ossia/network/value/value_conversion.hpp>

#include <QFileInfo>

namespace NoteRack
{
PadSampler::~PadSampler() = default;
QString PadSampler::file(const Process::ProcessModel&) const
{
  return {};
}
PadSamplerList::~PadSamplerList() = default;

const PadSampler*
PadSamplerList::find(const QString& file, const score::ApplicationContext& ctx) const
{
  for(const auto& sampler : *this)
    if(sampler.isThere(ctx) && sampler.takes(file))
      return &sampler;
  return nullptr;
}

Process::ControlInlet*
PadSamplerList::rootNote(const Process::ProcessModel& process) const
{
  for(const auto& sampler : *this)
    if(sampler.made(process))
      return sampler.rootNote(process);
  return nullptr;
}

static const UuidKey<Process::ProcessModel>& minibang()
{
  static const auto key = UuidKey<Process::ProcessModel>::fromString(
      QStringLiteral("686cb911-42ad-4bc6-a058-1962e746367f"));
  return key;
}

template <typename T>
static const T* firstInlet(const Process::ProcessModel& p)
{
  for(auto in : p.inlets())
    if(auto res = qobject_cast<const T*>(in))
      return res;
  return nullptr;
}

bool MinibangSampler::isThere(const score::ApplicationContext& ctx) const
{
  return ctx.interfaces<Process::ProcessFactoryList>().get(minibang());
}

bool MinibangSampler::takes(const QString&) const
{
  return true;
}

Process::ProcessModel* MinibangSampler::make(
    Scenario::Command::Macro& m, const Process::ProcessModel& graph, const QString& file,
    QPointF pos, const score::DocumentContext& ctx) const
{
  const auto p = m.createChildProcess(graph, minibang(), {}, pos);
  if(!p || !firstInlet<Process::FileChooserBase>(*p))
    return nullptr;
  load(m, *p, file, ctx);
  return p;
}

bool MinibangSampler::made(const Process::ProcessModel& process) const
{
  return process.concreteKey() == minibang();
}

void MinibangSampler::load(
    Scenario::Command::Macro& m, const Process::ProcessModel& sampler,
    const QString& file, const score::DocumentContext& ctx) const
{
  const auto sound = firstInlet<Process::FileChooserBase>(sampler);
  if(!sound)
    return;
  m.submit(new Scenario::Command::ChangeElementName<Process::ProcessModel>{
      sampler, QFileInfo{file}.completeBaseName()});
  m.submit(new Process::SetControlValue{
      *sound, score::relativizeFilePath(file, ctx).toStdString()});
}

QString MinibangSampler::file(const Process::ProcessModel& sampler) const
{
  const auto sound = firstInlet<Process::FileChooserBase>(sampler);
  return sound ? QString::fromStdString(ossia::convert<std::string>(sound->value()))
               : QString{};
}

Process::ControlInlet*
MinibangSampler::rootNote(const Process::ProcessModel& sampler) const
{
  return const_cast<Process::IntSpinBox*>(firstInlet<Process::IntSpinBox>(sampler));
}
}
