// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com
#include "ApplicationComponents.hpp"

#include <score/command/CommandGeneratorMap.hpp>
#include <score/plugins/PluginInstances.hpp>
#include <score/plugins/application/GUIApplicationPlugin.hpp>
#include <score/plugins/documentdelegate/DocumentDelegateFactory.hpp>
#include <score/plugins/panel/PanelDelegate.hpp>
#include <score/tools/RecursiveWatch.hpp>
#include <score/tools/exceptions/MissingCommand.hpp>
#include <score/tools/std/String.hpp>

#include <ossia/detail/algorithms.hpp>

namespace score
{
ApplicationComponentsData::ApplicationComponentsData() = default;
ApplicationComponentsData::~ApplicationComponentsData()
{
  // Asynchronous library scans call the interfaces destroyed below from a
  // worker thread: stop them first.
  score::RecursiveWatch::cancelAll();

  commands.clear();
  /*
   for(auto& elt : settings)
   {
       delete elt;
   }*/

  for(auto& elt : guiAppPlugins)
  {
    delete elt;
  }
  guiAppPlugins.clear();

  for(auto& elt : appPlugins)
  {
    delete elt;
  }
  appPlugins.clear();

  const auto& static_plugs = score::staticPlugins();
  for(auto& elt : addons)
  {
    if(elt.plugin && ossia::find(static_plugs, elt.plugin) == static_plugs.end())
    {
      if(auto obj = dynamic_cast<QObject*>(elt.plugin))
      {
        obj->deleteLater();
      }
      else
      {
        delete obj;
      }
    }
  }
  addons.clear();
}

InterfaceListBase* ApplicationComponentsData::findInterfaceList(
    const UuidKey<score::InterfaceBase>& k) const noexcept
{
  auto it = factories.find(k);
  if(it != factories.end())
  {
    return it->second.get();
  }
  return nullptr;
}

std::vector<std::pair<CommandGroupKey, CommandKey>>
ApplicationComponents::availableCommands() const
{
  std::vector<std::pair<CommandGroupKey, CommandKey>> res;
  res.reserve(m_data.commands.size());
  for(const auto& [key, factory] : m_data.commands)
    res.push_back(key);
  return res;
}

Command* ApplicationComponents::instantiateUndoCommand(const CommandData& cmd) const
{
  auto it = m_data.commands.find({cmd.parentKey, cmd.commandKey});
  if(it != m_data.commands.end())
  {
    return (*it->second)(cmd.data);
  }

#if defined(SCORE_DEBUG)
  qDebug() << "ALERT: Command" << cmd.parentKey.toString()
           << "::" << cmd.commandKey.toString() << "could not be instantiated.";
  SCORE_ABORT;
#else
  throw MissingCommandException(cmd.parentKey, cmd.commandKey);
#endif
  return nullptr;
}

Command*
ApplicationComponents::instantiateUndoCommandIfAvailable(const CommandData& cmd) const noexcept
{
  auto it = m_data.commands.find({cmd.parentKey, cmd.commandKey});
  if(it == m_data.commands.end())
    return nullptr;

  try
  {
    return (*it->second)(cmd.data);
  }
  catch(const std::exception& e)
  {
    // The command exists but its payload does not deserialize here: it can name
    // a factory this build lacks, e.g. a protocol compiled in under #if.
    qDebug() << "Command" << cmd.parentKey.toString() << "::"
             << cmd.commandKey.toString() << "could not be read:" << e.what();
    return nullptr;
  }
  catch(...)
  {
    qDebug() << "Command" << cmd.parentKey.toString()
             << "::" << cmd.commandKey.toString() << "could not be read.";
    return nullptr;
  }
}
}
