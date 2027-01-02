#include "VolumeSpinBox.hpp"

namespace Clips
{
VolumeSpinBox::VolumeSpinBox(QWidget* parent)
    : QDoubleSpinBox{parent}
{
  setDecimals(1);
  setSingleStep(1.);
  setRange(silence, loudest);
  setKeyboardTracking(false);
}

double VolumeSpinBox::toDb(double gain) noexcept
{
  return Process::volumeScale.positionToDb(Process::volumeScale.gainToPosition(gain));
}

double VolumeSpinBox::toGain(double db) noexcept
{
  return Process::volumeScale.positionToGain(Process::volumeScale.dbToPosition(db));
}

QString VolumeSpinBox::textFromValue(double db) const
{
  return score::gainToText(toGain(db));
}

double VolumeSpinBox::valueFromText(const QString& text) const
{
  if(!specialValueText().isEmpty() && text == specialValueText())
    return minimum();
  const auto gain = score::gainFromText(text);
  return gain ? toDb(*gain) : value();
}

QValidator::State VolumeSpinBox::validate(QString& text, int&) const
{
  if((!specialValueText().isEmpty() && text == specialValueText())
     || score::gainFromText(text))
    return QValidator::Acceptable;
  const auto number = score::gainTextNumber(text);
  return number.isEmpty() || number == QLatin1String("-")
                 || QStringLiteral("-inf").startsWith(number, Qt::CaseInsensitive)
             ? QValidator::Intermediate
             : QValidator::Invalid;
}
}
