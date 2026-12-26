// SPDX-License-Identifier: MIT
#pragma once
#include <QMetaType>
#include <QString>

#include <verdigris>

namespace PixLite
{
// Only connection configuration is serialized. No password or authentication hash.
struct Settings
{
  QString host{QStringLiteral("127.0.0.1")};
  int port{80};
};
}
Q_DECLARE_METATYPE(PixLite::Settings)
W_REGISTER_ARGTYPE(PixLite::Settings)
