#pragma once
#include <QString>
#include <QStringList>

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
inline QStringList upgradePortNames(QStringList names, const QString& prefix)
{
  for(int i = 0; i < names.size(); i++)
    if(names[i] == prefix + QLatin1Char('_') + QString::number(i))
      names[i] = portName(prefix, i);
  return names;
}
}
