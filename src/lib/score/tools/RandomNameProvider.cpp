// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com
#include "RandomNameProvider.hpp"

#include <score/tools/File.hpp>
#include <score/tools/IdentifierGeneration.hpp>

#include <QFile>
#include <QStringList>

#include <cstdlib>

struct WordList : public QStringList
{
  WordList() noexcept
  {
    QFile f(":/dict.txt");
    if(f.open(QFile::Text | QFile::ReadOnly))
    {
      QString list = score::readFileAsQString(f);
      static_cast<QStringList&>(*this) = list.split("\n", {} /* Qt::KeepEmptyParts */);
    }
    else
    {
      append("some");
      append("basic");
      append("words");
      append("lambda");
      append("default");
    }
  }
};

static const QStringList& nameWords()
{
  static const WordList words;
  return words;
}

QString RandomNameProvider::generateRandomName()
{
  const auto& words = nameWords();

  return words.at(
             std::abs(score::random_id_generator::getRandomId() % (words.size() - 1)))
         + QString::number(std::abs(score::random_id_generator::getRandomId() % 99))
         + words.at(
             std::abs(score::random_id_generator::getRandomId() % (words.size() - 1)))
         + QString::number(std::abs(score::random_id_generator::getRandomId() % 99));
}

QString RandomNameProvider::generateShortRandomName()
{
  const auto& words = nameWords();

  return words.at(
             std::abs(score::random_id_generator::getRandomId() % (words.size() - 1)))
         + QString::number(std::abs(score::random_id_generator::getRandomId() % 99));
}

bool RandomNameProvider::isGeneratedName(QStringView name, const QString& prefix)
{
  if(name.size() <= prefix.size() + 1 || !name.startsWith(prefix)
     || name[prefix.size()] != QLatin1Char('.'))
    return false;
  name = name.sliced(prefix.size() + 1);

  // One more number is added to a name that a sibling has
  if(const auto dot = name.lastIndexOf(QLatin1Char('.')); dot >= 0)
  {
    bool instance{};
    name.sliced(dot + 1).toUInt(&instance);
    if(!instance)
      return false;
    name = name.first(dot);
  }

  auto digits = name.size();
  while(digits > 0 && name[digits - 1].isDigit())
    digits--;
  if(digits == name.size())
    return false;
  return digits == 0 || nameWords().contains(name.first(digits));
}
