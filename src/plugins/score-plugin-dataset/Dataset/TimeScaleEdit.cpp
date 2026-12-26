#include "TimeScaleEdit.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QStyle>
#include <QStyleOptionComboBox>

#include <algorithm>
#include <cmath>

namespace Dataset
{
QString scaleUnitName(ScaleUnit u, bool plural)
{
  switch(u)
  {
    case ScaleUnit::Millisecond:
      return plural ? QObject::tr("milliseconds") : QObject::tr("millisecond");
    case ScaleUnit::Second:
      return plural ? QObject::tr("seconds") : QObject::tr("second");
    case ScaleUnit::Minute:
      return plural ? QObject::tr("minutes") : QObject::tr("minute");
    case ScaleUnit::Hour:
      return plural ? QObject::tr("hours") : QObject::tr("hour");
    case ScaleUnit::Day:
      return plural ? QObject::tr("days") : QObject::tr("day");
    case ScaleUnit::Week:
      return plural ? QObject::tr("weeks") : QObject::tr("week");
    case ScaleUnit::Month:
      return plural ? QObject::tr("months") : QObject::tr("month");
    case ScaleUnit::Year:
      return plural ? QObject::tr("years") : QObject::tr("year");
  }
  return {};
}

ScaleUnit naturalScaleUnit(int64_t dataNs) noexcept
{
  // Weeks and months are seldom what data is counted in
  for(auto u :
      {ScaleUnit::Year, ScaleUnit::Day, ScaleUnit::Hour, ScaleUnit::Minute,
       ScaleUnit::Second})
    if(dataNs >= 2 * scaleUnitNs(u))
      return u;
  return dataNs >= scaleUnitNs(ScaleUnit::Second) ? ScaleUnit::Second
                                                  : ScaleUnit::Millisecond;
}

QString durationText(double s)
{
  if(s < 120.)
    return QString::number(s, 'g', std::abs(s) >= 100. ? 6 : 4) + QStringLiteral(" s");
  if(s < 7200.)
    return QObject::tr("%1 min %2 s").arg(int(s / 60.)).arg(int(std::fmod(s, 60.)));
  constexpr double day = 86400.;
  if(s < 2. * day)
    return QObject::tr("%1 h %2 min").arg(int(s / 3600.)).arg(int(std::fmod(s, 3600.) / 60.));
  constexpr double year = 31'556'952.;
  if(s < 2. * year)
    return QObject::tr("%1 d %2 h").arg(int64_t(s / day)).arg(int(std::fmod(s, day) / 3600.));
  return QObject::tr("%1 years %2 d")
      .arg(int64_t(s / year))
      .arg(int(std::fmod(s, year) / day));
}

TimeScaleEdit::TimeScaleEdit(QWidget* parent)
    : QWidget{parent}
{
  auto* lay = new QHBoxLayout{this};
  lay->setContentsMargins(0, 0, 0, 0);
  lay->setSpacing(4);
  const auto count = [this](const QString& name) {
    auto* s = new QSpinBox{this};
    s->setObjectName(name);
    s->setRange(1, TimeScale::maxCount);
    // A number typed is one change, when entered
    s->setKeyboardTracking(false);
    return s;
  };
  const auto unit = [this](const QString& name) {
    auto* c = new QComboBox{this};
    c->setObjectName(name);
    int longest = 0;
    for(int u = 0; u <= int(lastScaleUnit); u++)
    {
      c->addItem(scaleUnitName(ScaleUnit(u), false), u);
      longest = std::max(
          longest, c->fontMetrics().horizontalAdvance(scaleUnitName(ScaleUnit(u), true)));
    }
    // As wide as the longest name, plural: "milliseconds" is not cut when
    // the count goes past 1
    QStyleOptionComboBox opt;
    opt.initFrom(c);
    c->setMinimumWidth(
        c->style()
            ->sizeFromContents(
                QStyle::CT_ComboBox, &opt, QSize{longest, c->fontMetrics().height()}, c)
            .width());
    return c;
  };
  m_data = count(QStringLiteral("scaleData"));
  m_dataUnit = unit(QStringLiteral("scaleDataUnit"));
  m_score = count(QStringLiteral("scaleScore"));
  m_scoreUnit = unit(QStringLiteral("scaleScoreUnit"));
  m_calendar = new QCheckBox{this};
  m_calendar->setObjectName(QStringLiteral("scaleCalendar"));
  lay->addWidget(m_data);
  lay->addWidget(m_dataUnit);
  lay->addWidget(m_calendar);
  lay->addWidget(new QLabel{tr("of data in"), this});
  lay->addWidget(m_score);
  lay->addWidget(m_scoreUnit);
  lay->addStretch(1);
  setToolTip(tr("How long the data lasts in score: \"1 day of data in 1 minute\". Under "
                "Own clock, Speed multiplies it."));
  setValue({});

  for(auto* s : {m_data, m_score})
  {
    connect(s, &QSpinBox::valueChanged, this, [this] {
      updateUnitNames();
      edited();
    });
    connect(s, &QSpinBox::editingFinished, this, [this] { committed(); });
  }
  for(auto* c : {m_dataUnit, m_scoreUnit})
    connect(c, &QComboBox::currentIndexChanged, this, [this] {
      updateUnitNames();
      edited();
      committed();
    });
  connect(m_calendar, &QCheckBox::toggled, this, [this] {
    edited();
    committed();
  });
}

void TimeScaleEdit::setCalendarAvailable(bool dates)
{
  m_calendar->setEnabled(dates);
  updateUnitNames();
}

TimeScale TimeScaleEdit::value() const noexcept
{
  TimeScale s{
      int32_t(m_data->value()), ScaleUnit(m_dataUnit->currentData().toInt()),
      int32_t(m_score->value()), ScaleUnit(m_scoreUnit->currentData().toInt())};
  s.calendar = s.calendarUnit() && m_calendar->isChecked();
  return s;
}

void TimeScaleEdit::setValue(const TimeScale& s)
{
  const QSignalBlocker b1{m_data}, b2{m_dataUnit}, b3{m_score}, b4{m_scoreUnit},
      b5{m_calendar};
  m_calendar->setChecked(s.calendar);
  m_data->setValue(s.data);
  m_dataUnit->setCurrentIndex(m_dataUnit->findData(int(s.dataUnit)));
  m_score->setValue(s.score);
  m_scoreUnit->setCurrentIndex(m_scoreUnit->findData(int(s.scoreUnit)));
  m_committed = value();
  updateUnitNames();
}

void TimeScaleEdit::updateUnitNames()
{
  for(auto [count, unit] : {std::pair{m_data, m_dataUnit}, std::pair{m_score, m_scoreUnit}})
    for(int i = 0; i < unit->count(); i++)
      unit->setItemText(i, scaleUnitName(ScaleUnit(i), count->value() != 1));

  // Months and years of data: the average ones, or each of the calendar
  const auto u = ScaleUnit(m_dataUnit->currentData().toInt());
  const bool years = u == ScaleUnit::Year;
  m_calendar->setVisible(u == ScaleUnit::Month || years);
  m_calendar->setText(tr("on the calendar"));
  m_calendar->setToolTip(
      !m_calendar->isEnabled()
          ? tr("Only for times that are dates")
      : years
          ? tr("Each year of the data lasts the same in score, 365 or 366 days. "
               "Unchecked: every year is 365.2425 days")
          : tr("Each month of the data lasts the same in score, 28 or 31 days: "
               "monthly rows fall on the beats. Unchecked: every month is 30.44 days, "
               "every day of the data lasts the same"));
}

void TimeScaleEdit::edited()
{
  if(onEdited)
    onEdited(value());
}

void TimeScaleEdit::committed()
{
  const auto v = value();
  if(v == m_committed)
    return;
  m_committed = v;
  if(onCommitted)
    onCommitted(v);
}
}
