#pragma once
#include <Process/FollowSettings.hpp>

#include <QWidget>

#include <score_lib_process_export.h>

#include <verdigris>

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;

namespace Process
{
//! Edits FollowSettings: whether a clock drives its interval, and how.
class SCORE_LIB_PROCESS_EXPORT FollowSettingsWidget final : public QWidget
{
  W_OBJECT(FollowSettingsWidget)
public:
  explicit FollowSettingsWidget(QWidget* parent = nullptr);
  ~FollowSettingsWidget() override;

  void setSettings(const FollowSettings& s);
  FollowSettings settings() const noexcept;

  //! Whether the Drive interval toggle shows; without it the options always do
  void setDriveToggle(bool shown);

  void edited(const Process::FollowSettings& s)
      E_SIGNAL(SCORE_LIB_PROCESS_EXPORT, edited, s)

private:
  void changed();
  void updateVisibility();

  QCheckBox* m_drive{};
  QWidget* m_options{};
  QDoubleSpinBox* m_offset{};
  QComboBox* m_mode{};
  QComboBox* m_noSync{};
  QDoubleSpinBox* m_jump{};
  QDoubleSpinBox* m_maxCorrection{};
  QDoubleSpinBox* m_timeConstant{};
  QDoubleSpinBox* m_smoothing{};
  QDoubleSpinBox* m_deadReckoning{};
  QDoubleSpinBox* m_window{};
  QDoubleSpinBox* m_filter{};
  QCheckBox* m_jam{};
  bool m_updating{};
  bool m_driveToggle{true};
};
}
