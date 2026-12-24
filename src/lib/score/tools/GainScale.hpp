#pragma once
#include <ossia/network/dataspace/gain.hpp>

#include <QLocale>
#include <QString>

#include <algorithm>
#include <cmath>
#include <optional>

namespace score
{
//! Where a linear gain (1 is 0 dB) sits on a control that goes from silence, at
//! 0, to `max_db`, at 1. Linear in decibels, as the scale of the level meters.
struct GainScale
{
  //! One step under the -60 dB that the meters end at.
  static constexpr double silence_db = -61.;

  double max_db{0.};

  [[nodiscard]] constexpr double dbToPosition(double db) const noexcept
  {
    return std::clamp((db - silence_db) / (max_db - silence_db), 0., 1.);
  }

  //! `silence_db` stands for silence.
  [[nodiscard]] constexpr double positionToDb(double position) const noexcept
  {
    return silence_db + std::clamp(position, 0., 1.) * (max_db - silence_db);
  }

  [[nodiscard]] double gainToPosition(double gain) const noexcept
  {
    // Below the scale, a gain that is still heard is not silence: the control
    // can be moved down to it.
    return gain > 0. ? std::max(
                           dbToPosition(ossia::detail::LinearGainToDecibels(gain)), 1e-9)
                     : 0.;
  }

  [[nodiscard]] double positionToGain(double position) const noexcept
  {
    return position > 0. ? ossia::detail::DecibelsToLinearGain(positionToDb(position))
                         : 0.;
  }

  //! Where to mark 0 dB.
  [[nodiscard]] constexpr double unityPosition() const noexcept
  {
    return dbToPosition(0.);
  }
};

//! "-6.0 dB", "-inf dB"
inline QString gainToText(double gain)
{
  if(!(gain > 0.))
    return QStringLiteral("-inf dB");
  const double db = ossia::detail::LinearGainToDecibels(gain);
  if(std::abs(db) < 0.05)
    return QStringLiteral("0.0 dB"); // not "-0.0"
  return QString::number(db, 'f', 1) + QStringLiteral(" dB");
}

//! The number in a typed gain, with a point for the decimals: "-1,5 dB" is
//! "-1.5". A unit that is still being typed is left out too.
inline QString gainTextNumber(QString text)
{
  text = text.trimmed();
  for(const auto unit : {QLatin1String("dB"), QLatin1String("d")})
  {
    if(text.endsWith(unit, Qt::CaseInsensitive))
    {
      text.chop(unit.size());
      break;
    }
  }
  return text.trimmed().replace(QLatin1Char(','), QLatin1Char('.'));
}

inline bool isSilenceText(const QString& number) noexcept
{
  return number.compare(QLatin1String("-inf"), Qt::CaseInsensitive) == 0;
}

//! The linear gain for "-6", "-1,5", "-6 dB" or "-inf", if it is one.
inline std::optional<double> gainFromText(const QString& text)
{
  const auto number = gainTextNumber(text);
  if(isSilenceText(number))
    return 0.;

  // Digits only: toDouble() also reads "nan" and "inf".
  for(const QChar c : number)
    if(c.isLetter())
      return std::nullopt;

  bool ok{};
  const double db = QLocale::c().toDouble(number, &ok);
  if(!ok)
    return std::nullopt;
  return db > GainScale::silence_db ? ossia::detail::DecibelsToLinearGain(db) : 0.;
}
}
