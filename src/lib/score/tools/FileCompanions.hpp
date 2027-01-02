#pragma once
#include <score/tools/ProjectFiles.hpp>

namespace score::detail
{
inline QString qmlUiPath(const QString& path) noexcept
{
  if(!path.endsWith(".qml", Qt::CaseInsensitive))
    return {};
  return path.chopped(3) + QStringLiteral("ui.qml");
}

//! An import is addressed by its literal relative path. Only the script's
//! own UI is looked up by the name of the placed script instead.
struct CompanionNames
{
  CompanionNames(FileKind kind, const QString& source, const QString& destination)
  {
    if(kind == FileKind::Script)
    {
      sourceUi = qmlUiPath(source);
      destinationUi = qmlUiPath(destination);
    }
  }

  const QString& destinationFor(const QString& relative) const noexcept
  {
    return !sourceUi.isEmpty() && relative == sourceUi ? destinationUi : relative;
  }

  QString sourceUi;
  QString destinationUi;
};
}
