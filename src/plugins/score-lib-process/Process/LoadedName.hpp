#pragma once
#include <score/model/ModelMetadata.hpp>

#include <QString>

namespace Process
{
/**
 * Loading a plug-in or compiling a script names its process after it. When this
 * is done to load a document, its name and label there are put back at the end
 * of the scope.
 */
class LoadedName
{
public:
  explicit LoadedName(score::ModelMetadata& m) noexcept
      : m_metadata{m}
      , m_name{m.getName()}
      , m_label{m.getLabel()}
      , m_touched{m.touchedName()}
  {
  }

  LoadedName(const LoadedName&) = delete;
  LoadedName& operator=(const LoadedName&) = delete;

  ~LoadedName()
  {
    if(!m_name.isEmpty())
      m_metadata.restoreName(m_name, m_touched);
    if(!m_name.isEmpty() || !m_label.isEmpty())
      m_metadata.setLabel(m_label);
  }

private:
  score::ModelMetadata& m_metadata;
  const QString m_name;
  const QString m_label;
  const bool m_touched{};
};
}
