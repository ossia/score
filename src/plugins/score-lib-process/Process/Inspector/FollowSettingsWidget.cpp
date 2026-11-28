#include "FollowSettingsWidget.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QVBoxLayout>

#include <wobjectimpl.h>
W_OBJECT_IMPL(Process::FollowSettingsWidget)

namespace Process
{
namespace
{
QDoubleSpinBox* spin(double min, double max, double step, int decimals, QString suffix)
{
  auto s = new QDoubleSpinBox;
  s->setRange(min, max);
  s->setSingleStep(step);
  s->setDecimals(decimals);
  s->setSuffix(suffix);
  s->setKeyboardTracking(false);
  return s;
}
}

FollowSettingsWidget::FollowSettingsWidget(QWidget* parent)
    : QWidget{parent}
{
  auto lay = new QVBoxLayout{this};
  lay->setContentsMargins(0, 0, 0, 0);
  lay->setSpacing(2);

  m_drive = new QCheckBox{tr("Drive interval"), this};
  m_drive->setObjectName("drive");
  lay->addWidget(m_drive);

  m_options = new QWidget{this};
  auto form = new QFormLayout{m_options};
  form->setContentsMargins(0, 0, 0, 0);
  form->setSpacing(2);
  lay->addWidget(m_options);

  m_offset = spin(-1e6, 1e6, 1., 3, tr(" s"));
  m_mode = new QComboBox;
  m_mode->addItems({tr("Position and speed"), tr("Speed only"), tr("Position only")});
  m_noSync = new QComboBox;
  m_noSync->addItems({tr("Stall"), tr("Stop"), tr("Keep speed")});
  m_jump = spin(0.001, 10., 0.05, 3, tr(" s"));
  m_maxCorrection = spin(0., 10., 0.01, 3, {});
  m_timeConstant = spin(0.001, 100., 0.1, 3, tr(" s"));
  m_smoothing = spin(0., 1., 0.01, 3, {});
  m_deadReckoning = spin(0., 10., 0.1, 2, tr(" s"));
  m_window = spin(0.01, 2., 0.01, 2, tr(" s"));
  m_filter = spin(0., 1., 0.05, 2, {});
  m_jam = new QCheckBox;

  form->addRow(tr("Offset"), m_offset);
  form->addRow(tr("Follow"), m_mode);
  form->addRow(tr("If no sync"), m_noSync);
  form->addRow(tr("Jump threshold"), m_jump);
  form->addRow(tr("Max correction"), m_maxCorrection);
  form->addRow(tr("Time constant"), m_timeConstant);
  form->addRow(tr("Smoothing"), m_smoothing);
  form->addRow(tr("Dead reckoning"), m_deadReckoning);
  form->addRow(tr("Estimation window"), m_window);
  form->addRow(tr("Filter strength"), m_filter);
  form->addRow(tr("Jam sync"), m_jam);

  connect(m_drive, &QCheckBox::toggled, this, [this] {
    updateVisibility();
    changed();
  });
  connect(m_jam, &QCheckBox::toggled, this, [this] { changed(); });
  for(auto c : {m_mode, m_noSync})
    connect(c, &QComboBox::currentIndexChanged, this, [this] { changed(); });
  for(auto s : {m_offset, m_jump, m_maxCorrection, m_timeConstant, m_smoothing,
                m_deadReckoning, m_window, m_filter})
    connect(s, &QDoubleSpinBox::valueChanged, this, [this] { changed(); });

  setSettings({});
}

FollowSettingsWidget::~FollowSettingsWidget() = default;

void FollowSettingsWidget::setSettings(const FollowSettings& s)
{
  m_updating = true;
  m_drive->setChecked(s.drive);
  m_offset->setValue(s.offset);
  m_mode->setCurrentIndex(int(s.mode));
  m_noSync->setCurrentIndex(int(s.ifNoSync));
  m_jump->setValue(s.jumpThreshold);
  m_maxCorrection->setValue(s.maxCorrection);
  m_timeConstant->setValue(s.timeConstant);
  m_smoothing->setValue(s.smoothing);
  m_deadReckoning->setValue(s.deadReckoning);
  m_window->setValue(s.estimationWindow);
  m_filter->setValue(s.filterStrength);
  m_jam->setChecked(s.jamSync);
  m_updating = false;
  updateVisibility();
}

FollowSettings FollowSettingsWidget::settings() const noexcept
{
  FollowSettings s;
  s.drive = m_drive->isChecked();
  s.offset = m_offset->value();
  s.mode = FollowSettings::Mode(m_mode->currentIndex());
  s.ifNoSync = FollowSettings::NoSync(m_noSync->currentIndex());
  s.jumpThreshold = m_jump->value();
  s.maxCorrection = m_maxCorrection->value();
  s.timeConstant = m_timeConstant->value();
  s.smoothing = m_smoothing->value();
  s.deadReckoning = m_deadReckoning->value();
  s.estimationWindow = m_window->value();
  s.filterStrength = m_filter->value();
  s.jamSync = m_jam->isChecked();
  return s;
}

void FollowSettingsWidget::setDriveToggle(bool shown)
{
  m_driveToggle = shown;
  m_drive->setVisible(shown);
  updateVisibility();
}

void FollowSettingsWidget::updateVisibility()
{
  m_options->setVisible(!m_driveToggle || m_drive->isChecked());
}

void FollowSettingsWidget::changed()
{
  if(!m_updating)
    edited(settings());
}
}
