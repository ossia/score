#pragma once
#include <QByteArray>
#include <QHash>
#include <QString>

namespace Library
{
//! A provider's offline verification, not a license inferred from display text.
struct MediaCredit
{
  QString credit;
  QByteArray sha256; //!< SHA-256, lowercase hex, of the exact credited bytes.
  bool projectCopy{}; //!< Explicit permission to include an unmodified copy and its credits.
  QHash<QString, QByteArray> companions; //!< Relative path -> approved file's SHA-256.
};
}
