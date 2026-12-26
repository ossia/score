#pragma once
#include <score/model/ModelMetadata.hpp>

#include <ossia-qt/name_utils.hpp>

#include <QString>

namespace Process
{
//! The name and label of a process, to put them back as they were.
struct SavedName
{
  SavedName() = default;
  explicit SavedName(const score::ModelMetadata& m) noexcept
      : name{m.getName()}
      , label{m.getLabel()}
      , touched{m.touchedName()}
  {
  }

  void restore(score::ModelMetadata& m) const
  {
    m.restoreName(name, touched);
    m.setLabel(label);
  }

  QString name;
  QString label;
  bool touched{};
};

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
      , m_saved{m}
  {
  }

  LoadedName(const LoadedName&) = delete;
  LoadedName& operator=(const LoadedName&) = delete;

  ~LoadedName()
  {
    if(!m_saved.name.isEmpty())
      m_saved.restore(m_metadata);
    else if(!m_saved.label.isEmpty())
      m_metadata.setLabel(m_saved.label);
  }

private:
  score::ModelMetadata& m_metadata;
  const SavedName m_saved;
};

//! Whether a process has the name of its script, or that name with the number
//! that tells it from its siblings.
inline bool isNamedAfter(const score::ModelMetadata& m, QString script)
{
  static constexpr auto withoutNumber = [](QStringView name) {
    const auto dot = name.lastIndexOf(u'.');
    bool numbered = false;
    if(dot >= 0)
      name.sliced(dot + 1).toInt(&numbered);
    return numbered ? name.first(dot) : name;
  };
  ossia::net::sanitize_name(script);
  return withoutNumber(m.getName()) == withoutNumber(script);
}

//! Names a process after the script it has now. A name that the user chose
//! stays: one that is not that of the previous script.
inline void
nameAfterScript(score::ModelMetadata& m, const QString& previous, const QString& script)
{
  if(script.isEmpty())
    return;
  if(!m.touchedName() || (script != previous && isNamedAfter(m, previous)))
    m.setName(script);
}

//! The same for its label.
inline void
labelAfterScript(score::ModelMetadata& m, const QString& previous, const QString& script)
{
  if(m.getLabel().isEmpty() || m.getLabel() == previous)
    m.setLabel(script);
}
}
