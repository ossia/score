#pragma once
#include <QString>
#include <QStringList>

#include <score_plugin_library_export.h>

#include <cstdint>
#include <optional>

namespace Library
{
/**
 * @brief What was typed in a search field, for all that lists processes.
 */
class SCORE_PLUGIN_LIBRARY_TEST_EXPORT SearchQuery
{
public:
  enum class Kind : uint8_t
  {
    Process,
    //! Of a process: a shader, a script, a plug-in
    File,
    Preset,
    Folder
  };

  SearchQuery() = default;
  explicit SearchQuery(const QString& text);

  bool empty() const noexcept { return m_words.isEmpty(); }
  const QStringList& words() const noexcept { return m_words; }

  /**
   * The lowest is the best answer; none when a word is nowhere.
   *
   * The processes that have this name, start with it, have a word or a tag that
   * starts with it come first, in this order; then what comes from the files.
   *
   * @param tags separated by spaces
   * @param where the folders it is in
   */
  std::optional<int> rank(
      Kind kind, const QString& name, const QString& tags = {},
      const QString& where = {}) const noexcept;

private:
  QStringList m_words;
  QString m_whole;
};
}
