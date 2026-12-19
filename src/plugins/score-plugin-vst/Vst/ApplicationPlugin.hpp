#pragma once
#include <Vst/Loader.hpp>

#include <score/plugins/application/GUIApplicationPlugin.hpp>

#include <ossia/detail/hash_map.hpp>

#include <QtCore/qglobal.h>

#include <score_plugin_vst_export.h>

#include <thread>
#include <verdigris>

class QTimer;
class QJsonObject;
namespace Media
{
class PluginScanner;
}

namespace vst
{
struct VSTInfo
{
  QString path;
  QString prettyName;
  QString displayName;
  QString author;
  int32_t uniqueID{};
  int32_t controls{};
  bool isSynth{};
  bool isValid{};
  //! One of the plug-ins of a VST 2 shell, several in one file: created by
  //! asking the file for uniqueID (audioMasterCurrentId)
  bool inShell{};
};

//! Build a VSTInfo from a vstpuppet scan reply. The path is the scanned
//! file, not whatever the reply claims.
SCORE_PLUGIN_VST_TEST_EXPORT
VSTInfo parseVstReply(const QString& path, const QJsonObject& obj);

//! The plug-ins of a vstpuppet scan reply: the one of the file, or each one
//! of a shell. Empty when there is none.
SCORE_PLUGIN_VST_TEST_EXPORT
std::vector<VSTInfo> parseVstReplies(const QString& path, const QJsonObject& obj);

//! The scan cache as saved, migrated from older formats. Entries that could
//! not be scanned by an older score are left out, to be scanned again: VST 2
//! shells were among them.
SCORE_PLUGIN_VST_TEST_EXPORT
std::vector<VSTInfo> loadVstCache();
SCORE_PLUGIN_VST_TEST_EXPORT
void saveVstCache(const std::vector<VSTInfo>&);

class Model;
class SCORE_PLUGIN_VST_TEST_EXPORT ApplicationPlugin
    : public QObject
    , public score::ApplicationPlugin
{
  W_OBJECT(ApplicationPlugin)
public:
  ApplicationPlugin(const score::ApplicationContext& app);
  void initialize() override;
  ~ApplicationPlugin() override;

  void clearVSTs();
  void rescanVSTs(QStringList);

  // Used for idle timers
  void registerRunningVST(vst::Model*);
  void unregisterRunningVST(vst::Model*);

  void vstChanged() E_SIGNAL(SCORE_PLUGIN_VST_EXPORT, vstChanged);

  std::vector<VSTInfo> vst_infos;
  ossia::hash_map<int32_t, vst::Module*> vst_modules;

  const std::thread::id m_tid{std::this_thread::get_id()};
  auto mainThreadId() const noexcept { return m_tid; }
  std::vector<vst::Model*> m_runningVSTs;

private:
  void onScanned(const QString& path, const QJsonObject& obj);
  void onScanFailed(const QString& path, const QString& reason);
  void removeEntriesForPath(const QString& path);
  void persistCache();
  void schedulePersist();

#if QT_CONFIG(process)
  std::unique_ptr<Media::PluginScanner> m_scanner;
#endif
  QTimer* m_persistTimer{};
  bool m_scanRan{};

  void timerEvent(QTimerEvent* event) override;
};

class GUIApplicationPlugin
    : public QObject
    , public score::GUIApplicationPlugin
{
public:
  GUIApplicationPlugin(const score::GUIApplicationContext& app);
  void initialize() override;
};
}
