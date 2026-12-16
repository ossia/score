#include <Process/ProcessMimeSerialization.hpp>

#include <score/tools/File.hpp>

#include <QByteArray>
#include <QFile>
#include <QFileInfo>
#include <QMimeData>
#include <QRegularExpression>
#include <QString>
#include <QUrl>

#include <Patternist/PatternParsing.hpp>

namespace Patternist
{
/*
 * https://docs.google.com/spreadsheets/d/11BHkbCAcndX9THTIpN03ySzx13Z0HJu6PfuCdKf5Eq8/htmlview
  36 BD Bass drum
  37 RS Rim shot
  38 SD Snare drum
  39 CP Clap
  42 CH Closed hihat
  43 LT Low tom
  46 OH Open hihat
  47 MT Mid tom
  49 CY Crash cymbal
  50 HT High tom
  56 CB Cowbell

  64 LC Low Conga
  65 MC Mid Conga -> Mute Hi Conga / Lo Timbale? 
  66 HC Hi Conga -> Open Hi Conga / Hi Timbale?

  70 MA Maracas

  75 CL Claves

  AC Accent
  SL Slide
  GH Ghost

*/
std::vector<Pattern> parsePatterns(const QByteArray& data) noexcept
{
  static const QRegularExpression exp{QStringLiteral("[0-9A-Z][0-9A-Z] [-xXfF012]+")};
  std::vector<Pattern> patterns;
  Pattern p;

  for(QString lane : data.split('\n'))
  {
    lane = lane.section(exp, 0);
    if(lane.isEmpty())
      continue;

    auto split = lane.split(' ');
    if(split.size() >= 2) // Allows for comments at the end in a very crude way
    {
      Lane lane;
      bool ok = false;
      lane.note = split[0].toInt(&ok);
      if(!ok)
      {
        ok = true;
        split[0] = split[0].toLower();
        if(split[0] == "ac")
          lane.note = 255;
        else if(split[0] == "sl")
          lane.note = 254;
        else if(split[0] == "bd")
          lane.note = 36;
        else if(split[0] == "rs")
          lane.note = 37;
        else if(split[0] == "sd")
          lane.note = 38;
        else if(split[0] == "cp")
          lane.note = 39;
        else if(split[0] == "ch")
          lane.note = 42;
        else if(split[0] == "lt")
          lane.note = 43;
        else if(split[0] == "oh")
          lane.note = 46;
        else if(split[0] == "mt")
          lane.note = 47;
        else if(split[0] == "cy")
          lane.note = 49;
        else if(split[0] == "ht")
          lane.note = 50;
        else if(split[0] == "cb")
          lane.note = 56;
        else if(split[0] == "lc")
          lane.note = 64;
        else if(split[0] == "mc")
          lane.note = 65;
        else if(split[0] == "hc")
          lane.note = 66;
        else if(split[0] == "ma")
          lane.note = 70;
        else if(split[0] == "cl")
          lane.note = 75;
        else
          ok = false;
      }

      bool is_new_pattern = false;
      for(auto& other_lane : p.lanes)
      {
        if(lane.note == other_lane.note)
        {
          is_new_pattern = true;
          break;
        }
      }

      if(is_new_pattern)
      {
        if(!p.lanes.empty() && p.length > 0)
          patterns.push_back(std::move(p));
        p = Pattern{};
      }

      if(ok)
      {
        const int length = split[1].size();
        for(int i = 0; i < length; i++)
        {
          char c = split[1][i].toLatin1();
          switch(c)
          {
            default:
            case '-':
            case '0':
              lane.pattern.push_back(Note::Rest);
              break;
            case '1':
            case 'x':
            case 'X':
            case 'f':
            case 'F':
              lane.pattern.push_back(Note::Note);
              break;
            case '2':
              lane.pattern.push_back(Note::Legato);
              break;
          }
        }

        if(!lane.pattern.empty())
        {
          if(p.lanes.empty() || lane.pattern.size() == p.lanes[0].pattern.size())
          {
            p.length = length;
            p.lanes.push_back(lane);
          }
        }
      }
    }
  }

  if(!p.lanes.empty() && p.length > 0)
    patterns.push_back(std::move(p));

  for(auto& pat : patterns)
    std::sort(pat.lanes.begin(), pat.lanes.end(), [](const Lane& lhs, const Lane& rhs) {
      return char(lhs.note) > char(rhs.note);
    });

  return patterns;
}

std::vector<Pattern> parsePatternFile(const QString& path) noexcept
{
  QFile f{path};
  const auto suffix = QFileInfo{f}.suffix().toLower();
  if(!(suffix.contains(QStringLiteral("pat")) || suffix.contains(QStringLiteral("txt"))))
    return {};

  if(!f.open(QIODevice::ReadOnly))
    return {};

  return parsePatterns(score::mapAsByteArray(f));
}

std::vector<std::vector<Pattern>> parsePatternFiles(const QMimeData& mime) noexcept
{
  std::vector<std::vector<Pattern>> pat;

  if(mime.hasUrls())
  {
    for(auto& url : mime.urls())
    {
      if(auto res = parsePatternFile(url.toLocalFile()); !res.empty())
      {
        pat.push_back(std::move(res));
      }
    }
  }
  else if(mime.hasFormat(score::mime::processdata()))
  {
    Mime<Process::ProcessData>::Deserializer des{mime};
    Process::ProcessData p = des.deserialize();
    if(p.key == Metadata<ConcreteKey_k, Patternist::ProcessModel>::get())
    {
      if(auto res = parsePatternFile(p.customData); !res.empty())
      {
        pat.push_back(std::move(res));
      }
    }
  }

  return pat;
}

bool acceptsDrop(const QMimeData& mime) noexcept
{
  if(mime.hasUrls() || mime.hasFormat("audio/midi") || mime.hasFormat("audio/x-midi"))
    return true;
  if(mime.hasFormat(score::mime::processdata()))
  {
    Mime<Process::ProcessData>::Deserializer des{mime};
    return des.deserialize().key
           == Metadata<ConcreteKey_k, Patternist::ProcessModel>::get();
  }
  return false;
}

}
