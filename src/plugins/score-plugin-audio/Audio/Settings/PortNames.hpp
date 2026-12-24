#pragma once
#include <ossia/detail/hash_map.hpp>

#include <QString>
#include <QStringList>

#include <utility>

namespace Audio::Settings
{
// The JACK and PipeWire ports of score: "in 1", "out 1"... from the first channel.
inline QString portName(const QString& prefix, int index)
{
  return prefix + QLatin1Char(' ') + QString::number(index + 1);
}
inline QString inputPortName(int index)
{
  return portName(QStringLiteral("in"), index);
}
inline QString outputPortName(int index)
{
  return portName(QStringLiteral("out"), index);
}

// Settings saved by score 3.9.1 and earlier name them "in_0", "in_1"... An
// entry with its old default name at its own position takes the new one. The
// prefix changes with the numbering, so a patchbay link saved against an old
// name finds no port. With the old prefix it would reach the next channel.
// JACK refuses two ports of one client with the same name, so a new name that
// an input or an output already has gets "_" added, as the settings page does.
inline std::pair<QStringList, QStringList>
upgradePortNames(QStringList inputs, QStringList outputs)
{
  const auto isOldName = [](const QString& name, const QString& prefix, int i) {
    return name == prefix + QLatin1Char('_') + QString::number(i);
  };

  ossia::hash_set<QString> used;
  used.reserve(inputs.size() + outputs.size());
  for(int i = 0; i < inputs.size(); i++)
    if(!isOldName(inputs.at(i), QStringLiteral("in"), i))
      used.insert(inputs.at(i));
  for(int i = 0; i < outputs.size(); i++)
    if(!isOldName(outputs.at(i), QStringLiteral("out"), i))
      used.insert(outputs.at(i));

  const auto rename = [&](QStringList& names, const QString& prefix) {
    for(int i = 0; i < names.size(); i++)
    {
      if(!isOldName(names.at(i), prefix, i))
        continue;
      QString name = portName(prefix, i);
      while(used.contains(name))
        name += QLatin1Char('_');
      used.insert(name);
      names[i] = name;
    }
  };
  rename(inputs, QStringLiteral("in"));
  rename(outputs, QStringLiteral("out"));
  return {std::move(inputs), std::move(outputs)};
}
}
