#include "Search.hpp"

#include <algorithm>

namespace Library
{
namespace
{
enum Answer : int
{
  ExactName,
  NameStart,
  WordOfName,
  TagStart,
  InsideName,
  Elsewhere
};

int answerOf(const QString& name, const QString& q) noexcept
{
  if(name.compare(q, Qt::CaseInsensitive) == 0)
    return ExactName;
  if(name.startsWith(q, Qt::CaseInsensitive))
    return NameStart;
  int res = Elsewhere;
  for(auto i = name.indexOf(q, 1, Qt::CaseInsensitive); i > 0;
      i = name.indexOf(q, i + 1, Qt::CaseInsensitive))
  {
    // "lowpass" in "Ladder lowpass", "Pass" in "LowPass"
    const QChar before = name[i - 1];
    if(!before.isLetterOrNumber() || (before.isLower() && name[i].isUpper()))
      return WordOfName;
    res = InsideName;
  }
  return res;
}

bool startsWord(const QString& text, const QString& q) noexcept
{
  for(auto i = text.indexOf(q, 0, Qt::CaseInsensitive); i >= 0;
      i = text.indexOf(q, i + 1, Qt::CaseInsensitive))
    if(i == 0 || !text[i - 1].isLetterOrNumber())
      return true;
  return false;
}
}

SearchQuery::SearchQuery(const QString& text)
    : m_words{text.split(QLatin1Char(' '), Qt::SkipEmptyParts)}
    , m_whole{m_words.join(QLatin1Char(' '))}
{
}

std::optional<int> SearchQuery::rank(
    Kind kind, const QString& name, const QString& tags,
    const QString& where) const noexcept
{
  const bool all = std::ranges::all_of(m_words, [&](const QString& w) {
    return name.contains(w, Qt::CaseInsensitive) || tags.contains(w, Qt::CaseInsensitive)
           || where.contains(w, Qt::CaseInsensitive);
  });
  if(!all)
    return {};
  if(m_words.isEmpty())
    return 0;

  constexpr int others = Elsewhere + 1;
  if(kind == Kind::Folder)
    return others * 4;

  int res = answerOf(name, m_whole);
  if(m_words.size() > 1)
    res = std::min(res, std::max<int>(NameStart, answerOf(name, m_words.front())));
  if(res > TagStart && startsWord(tags, m_words.front()))
    res = TagStart;
  if(kind == Kind::Process && res <= TagStart)
    return res;
  return others + 2 * res + (kind == Kind::Preset);
}
}
