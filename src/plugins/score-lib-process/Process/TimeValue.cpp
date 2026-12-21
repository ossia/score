#include <Process/TimeValue.hpp>
#include <Process/TimeValueSerialization.hpp>

#include <ossia/detail/flicks.hpp>

#include <QTime>

#if defined(SCORE_DEBUG_DELIMITERS)
SCORE_SERALIZE_DATASTREAM_DEFINE(TimeVal)
#else
// The same int64 DataStreamReader writes, without one: QSettings streams the
// default duration while flushing, which can happen after the application's
// components are gone (as for UuidKey).
QDataStream& operator<<(QDataStream& stream, const TimeVal& obj)
{
  return stream << obj.impl;
}

QDataStream& operator>>(QDataStream& stream, TimeVal& obj)
{
  return stream >> obj.impl;
}
#endif
TimeVal::TimeVal(const QTime& t) noexcept
    : time_value{int64_t(
        ossia::flicks_per_millisecond<
            double> * (t.msec() + 1000. * t.second() + 60000. * t.minute() + 3600000. * t.hour()))}
{
}

QTime TimeVal::toQTime() const noexcept
{
  if(infinite())
    return QTime(23, 59, 59, 999);
  else
    return QTime(0, 0, 0, 0).addMSecs(msec());
}

QString TimeVal::toString() const noexcept
{
  int64_t hours{}, minutes{}, seconds{}, msecs{};
  if(infinite())
  {
    const auto qT = this->toQTime();
    hours = qT.hour();
    minutes = qT.minute();
    seconds = qT.second();
    msecs = qT.msec();
  }
  else
  {
    // Hours keep counting past a day: a date months into a scenario
    const uint64_t magnitude = impl < 0 ? 0 - uint64_t(impl) : uint64_t(impl);
    const uint64_t ms = magnitude / ossia::flicks_per_millisecond<uint64_t>;
    hours = ms / 3'600'000;
    minutes = (ms / 60'000) % 60;
    seconds = (ms / 1'000) % 60;
    msecs = ms % 1'000;
  }
  return QString("%1%2%3%4 s %5 ms")
      .arg(
          impl < 0 && !infinite() ? QStringLiteral("-") : QString(),
          hours != 0 ? QString::number(hours) % QStringLiteral(" h ") : QString(),
          minutes != 0 ? QString::number(minutes) % QStringLiteral(" min ") : QString(),
          QString::number(seconds), QString::number(msecs));
}
