#pragma once

#include <Device/Address/AddressSettings.hpp>
#include <Device/Node/DeviceNode.hpp>
#include <Device/Protocol/DeviceSettings.hpp>

#include <QDialog>
#include <QWidget>

#include <functional>

#include <score_lib_device_export.h>

#include <verdigris>

class QLineEdit;
class QPushButton;
class QComboBox;
class QSpinBox;
class QTextEdit;
class QCheckBox;
class QStackedWidget;
class QPlainTextEdit;
class QLabel;

namespace score
{
struct DocumentContext;
}

namespace Device
{
class SCORE_LIB_DEVICE_EXPORT ProtocolSettingsWidget : public QWidget
{
  W_OBJECT(ProtocolSettingsWidget)
public:
  using QWidget::QWidget;
  virtual ~ProtocolSettingsWidget();
  virtual Device::DeviceSettings getSettings() const = 0;
  virtual Device::Node getDevice() const;
  virtual void setSettings(const Device::DeviceSettings& settings) = 0;

  //! Called before setSettings(). The original name is empty for new devices.
  virtual void setDocumentContext(const score::DocumentContext&, const QString&) { }

  //! Optional guidance for incomplete settings. Set before emitting changed().
  //! Keep this on the widget: the document must not store transient UI errors.
  void setValidationError(const QString& message) { m_validationError = message; }
  const QString& validationError() const noexcept { return m_validationError; }

  void changed() E_SIGNAL(SCORE_LIB_DEVICE_EXPORT, changed)

  void checkForChanges(QLineEdit*);
  void checkForChanges(QComboBox*);
  void checkForChanges(QSpinBox*);
  void checkForChanges(QTextEdit*);
  void checkForChanges(QCheckBox*);

  //! Calls f when the edit of a code editor ends. QCodeEditor's signals are
  //! inline: with hidden inline visibility, only this library's copy is the one
  //! its meta-object knows, so a connect() from another library fails.
  void onEditingFinished(QTextEdit*, std::function<void()> f);

private:
  QString m_validationError;
};

class SCORE_LIB_DEVICE_EXPORT AddressDialog : public QDialog
{
public:
  using QDialog::QDialog;
  virtual ~AddressDialog();
  virtual Device::AddressSettings getSettings() const = 0;
  //! Where the edited address is, for the dialogs that check its name.
  virtual void setAddress(const State::Address&) { }
  //! Same, when adding one: where it goes.
  virtual void setParentAddress(const State::Address&) { }
};
}
