#pragma once
#include <Audio/Settings/Model.hpp>

#include <ossia/detail/hash_map.hpp>

#include <QString>
#include <QStringList>

#include <algorithm>
#include <utility>

namespace Audio::Settings
{
// The JACK and PipeWire ports of score: "input 1", "output 1"... from the first
// channel.
inline QString inputPortPrefix()
{
  return QStringLiteral("input");
}
inline QString outputPortPrefix()
{
  return QStringLiteral("output");
}
inline QString portName(const QString& prefix, int index)
{
  return prefix + QLatin1Char(' ') + QString::number(index + 1);
}
inline QString inputPortName(int index)
{
  return portName(inputPortPrefix(), index);
}
inline QString outputPortName(int index)
{
  return portName(outputPortPrefix(), index);
}

// The "filter-char" setting of pipewire-jack: "input 1" and "input_1" are the
// same port then.
inline QChar filteredPortChar(QChar c)
{
  return QStringLiteral(" ()[].*$").contains(c) ? QLatin1Char('_') : c;
}
inline bool samePortName(const QString& a, const QString& b)
{
  return std::equal(a.cbegin(), a.cend(), b.cbegin(), b.cend(), [](QChar l, QChar r) {
    return l == r || filteredPortChar(l) == filteredPortChar(r);
  });
}

// The names in use, filtered.
class UsedPortNames
{
public:
  void reserve(std::size_t size) { m_names.reserve(size); }
  void insert(const QString& name) { m_names.insert(filtered(name)); }
  void insert(const QStringList& names)
  {
    for(const auto& name : names)
      insert(name);
  }
  bool contains(const QString& name) const { return m_names.contains(filtered(name)); }

private:
  static QString filtered(QString name)
  {
    for(auto& c : name)
      c = filteredPortChar(c);
    return name;
  }

  ossia::hash_set<QString> m_names;
};

// JACK refuses two ports of one client with the same name: the settings page
// adds "_" as well.
inline QString freePortName(const UsedPortNames& used, const QString& prefix, int index)
{
  QString name = portName(prefix, index);
  while(used.contains(name))
    name += QLatin1Char('_');
  return name;
}

// The names of the ports past those the settings name.
inline void
completePortNames(QStringList& inputs, QStringList& outputs, int inCount, int outCount)
{
  UsedPortNames used;
  used.reserve(
      std::max(inCount, int(inputs.size())) + std::max(outCount, int(outputs.size())));
  used.insert(inputs);
  used.insert(outputs);
  const auto complete = [&](QStringList& names, int count, const QString& prefix) {
    names.reserve(std::max(count, int(names.size())));
    while(names.size() < count)
    {
      names.push_back(freePortName(used, prefix, names.size()));
      used.insert(names.back());
    }
  };
  complete(inputs, inCount, inputPortPrefix());
  complete(outputs, outCount, outputPortPrefix());
}

// The inputs and outputs that JACK and PipeWire open: one per name saved, and at
// least as many as the counts saved.
inline std::pair<QStringList, QStringList> openedPortNames(const Model& set)
{
  std::pair<QStringList, QStringList> names{set.getInputNames(), set.getOutputNames()};
  completePortNames(names.first, names.second, set.getDefaultIn(), set.getDefaultOut());
  return names;
}

// Settings saved by score 3.9.1 and earlier name them "in_0", "in_1"... An
// entry with its old default name at its own position takes the new one. The
// prefix is another one because pipewire-jack can be set to replace the space
// with "_": "in 1" would become the old name of the second input.
// JACK refuses two ports of one client with the same name, so a new name that
// an input or an output already has gets "_" added, as the settings page does.
inline std::pair<QStringList, QStringList>
upgradePortNames(QStringList inputs, QStringList outputs)
{
  const auto isOldName = [](const QString& name, const QString& prefix, int i) {
    return name == prefix + QLatin1Char('_') + QString::number(i);
  };

  UsedPortNames used;
  used.reserve(inputs.size() + outputs.size());
  for(int i = 0; i < inputs.size(); i++)
    if(!isOldName(inputs.at(i), QStringLiteral("in"), i))
      used.insert(inputs.at(i));
  for(int i = 0; i < outputs.size(); i++)
    if(!isOldName(outputs.at(i), QStringLiteral("out"), i))
      used.insert(outputs.at(i));

  const auto rename
      = [&](QStringList& names, const QString& oldPrefix, const QString& prefix) {
    for(int i = 0; i < names.size(); i++)
    {
      if(!isOldName(names.at(i), oldPrefix, i))
        continue;
      names[i] = freePortName(used, prefix, i);
      used.insert(names.at(i));
    }
  };
  rename(inputs, QStringLiteral("in"), inputPortPrefix());
  rename(outputs, QStringLiteral("out"), outputPortPrefix());
  return {std::move(inputs), std::move(outputs)};
}
}
