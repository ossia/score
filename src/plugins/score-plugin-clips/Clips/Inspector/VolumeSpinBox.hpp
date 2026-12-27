#pragma once
#include <Process/Style/Volume.hpp>

#include <QDoubleSpinBox>

namespace Clips
{
//! A volume, in decibels. The lowest is silence.
class VolumeSpinBox : public QDoubleSpinBox
{
public:
  static constexpr double silence = score::GainScale::silence_db;
  static constexpr double loudest = Process::volumeScale.max_db;

  explicit VolumeSpinBox(QWidget* parent = nullptr);

  [[nodiscard]] static double toDb(double gain) noexcept;
  [[nodiscard]] static double toGain(double db) noexcept;

  [[nodiscard]] QString textFromValue(double db) const override;
  [[nodiscard]] double valueFromText(const QString& text) const override;
  [[nodiscard]] QValidator::State validate(QString& text, int& pos) const override;
};
}
