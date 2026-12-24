#pragma once
#include <Gfx/StreamRequests.hpp>
#include <Gfx/WindowDevice.hpp>
#include <Threedim/CalibrationPlan.hpp>
#include <Threedim/CalibrationRun.hpp>

#include <score/plugins/application/GUIApplicationPlugin.hpp>

#include <core/document/Document.hpp>

#include <ossia/detail/flat_map.hpp>

#include <QDialog>
#include <QPointer>
#include <QTimer>

#include <verdigris>

#include <array>
#include <memory>
#include <optional>

class QAction;
class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QProgressBar;
class QPushButton;
class QSpinBox;
namespace score
{
struct DocumentContext;
}
namespace ossia::net
{
class parameter_base;
}
namespace Gfx
{
class video_texture_input_protocol;
}

namespace Threedim
{
//! Calibrates the projectors of a multi-window device with a camera, as a
//! tool of its own: the patterns go straight to the device's windows and the
//! camera is read without playing the score or adding anything to it. At the
//! end, each output follows its calibration (and the blend maps).
class CalibrationWizard final : public QDialog
{
  W_OBJECT(CalibrationWizard)
public:
  CalibrationWizard(score::Document& doc, QWidget* parent = nullptr);
  ~CalibrationWizard() override;

  const score::Document* document() const noexcept { return m_doc; }
  bool busy() const noexcept { return m_run && m_run->running(); }

  void refreshDevices();
  //! recompute: from the saved measurements, without capturing.
  bool start(bool recompute = false);
  void abort();
  void abort(const QString& why);
  //! The document is going away: stop without touching it.
  void detach();

  void done(int r) override;

  //! The running node of a multi-window device, or null.
  static score::gfx::MultiWindowNode*
  multiWindowNode(const score::DocumentContext& ctx, const QString& device);
  //! The parameter at `address` ("Device:/path"), or null.
  static ossia::net::parameter_base*
  parameterAt(const score::DocumentContext& ctx, const QString& address);

private:
  const score::DocumentContext* context() const;
  void log(const QString& s);
  void poll();
  void finish();
  void updateButtons();
  void updatePlan();
  //! The rates of the camera chosen; the current choice stays if it has it.
  void refreshRates();
  //! 0 = the one of the device.
  double chosenRate() const;
  double deviceRate() const;
  //! Of the camera stream, in microseconds; 0 = unknown or automatic.
  double knownExposure() const;
  Gfx::video_texture_input_protocol* videoStream(const QString& device) const;
  //! The camera streams at the rate chosen for the run only: its settings do
  //! not change, and endRun() gives the stream back its own.
  double beginRate(const QString& device);
  void endRun();
  bool updateDevice(const QString& device, const Gfx::WindowSettings& ws);
  std::optional<Gfx::WindowSettings> deviceSettings(const QString& name) const;
  //! This window hides part of a fullscreen output, whatever is on top.
  bool coversOutput(const Gfx::WindowSettings& ws) const;
  double estimateMs(
      const CalibrationPlan& plan, const StructuredLightSession::Settings& s,
      const std::vector<float>& exposures) const;
  //! The exposures of the camera response, around the capture exposure.
  std::vector<float> responseExposures(float captureExposure) const;
  //! The plan of the device at its windows' physical pixel size.
  CalibrationPlan livePlan(const Gfx::WindowSettings& ws, QStringList* notes = nullptr) const;
  StructuredLightSession::Settings sessionSettings() const;
  //! Per document: the group of its options, and its calibration name
  //! relative to its folder.
  QString optionsGroup() const;
  QString documentFolder() const;
  void loadOptions();
  void saveOptions() const;
  void setRunning(bool running);

  QPointer<score::Document> m_doc;
  QComboBox* m_device{};
  QLabel* m_info{};
  QComboBox* m_camera{};
  QComboBox* m_rate{};
  QComboBox* m_positions{};
  QComboBox* m_mode{};
  QLineEdit* m_name{};
  QLineEdit* m_outputs{};
  QLineEdit* m_alignTo{};
  QSpinBox* m_settle{};
  QDoubleSpinBox* m_fov{};
  QComboBox* m_lens{};
  QLineEdit* m_lensK{};
  QCheckBox* m_estimateLens{};
  QDoubleSpinBox* m_level{};
  QSpinBox* m_stripe{};
  QSpinBox* m_frames{};
  QDoubleSpinBox* m_exposure{};
  QCheckBox* m_blend{};
  QComboBox* m_display{};
  QCheckBox* m_flat{};
  QCheckBox* m_black{};
  QComboBox* m_geometry{};
  std::array<QDoubleSpinBox*, 6> m_box{};
  QLineEdit* m_model{};
  std::array<QDoubleSpinBox*, 3> m_camPos{};
  std::array<QDoubleSpinBox*, 3> m_camRot{};
  QCheckBox* m_refinePose{};
  QWidget* m_boxRow{};
  QWidget* m_modelRow{};
  QWidget* m_poseRow{};
  void updateGeometryRows();
  QCheckBox* m_photometric{};
  QPushButton* m_refreshBtn{};
  QPushButton* m_startBtn{};
  QPushButton* m_abortBtn{};
  QPushButton* m_recomputeBtn{};
  QProgressBar* m_progress{};
  QLabel* m_status{};
  QPlainTextEdit* m_log{};
  QWidget* m_options{};

  std::unique_ptr<CalibrationRun> m_run;
  QString m_runDevice;
  double m_estimateMs{};
  QTimer m_timer;
  //! Camera devices this dialog keeps streaming with the score stopped:
  //! between runs too, released with the dialog.
  ossia::flat_map<QString, std::unique_ptr<Gfx::StreamRequests::Hold>> m_streams;
  //! Devices of another protocol this dialog keeps started: their protocol
  //! does not count the requests, so that they are started again when playing
  //! stops, and forgotten when their device is created again.
  ossia::flat_map<QString, QMetaObject::Connection> m_started;
  void keepStreaming(const QStringList& devices, bool on);
  QString m_rateDevice;
  double m_runRate{};
  double m_closedAt{-1.};
  bool m_refreshing{};
  void releaseCameras();
  void forget(const QString& name);
  QStringList m_cameraDevices;
};

class CalibrationApplicationPlugin final : public score::GUIApplicationPlugin
{
public:
  using score::GUIApplicationPlugin::GUIApplicationPlugin;
  score::GUIElements makeGUIElements() override;
  void on_documentChanged(score::Document* olddoc, score::Document* newdoc) override;
  void on_documentCloseRequested(score::Document& doc) override;
  void on_closeDocument(score::Document& doc) override;

private:
  void open();
  QPointer<CalibrationWizard> m_wizard;
  QPointer<QAction> m_action;
};
}
