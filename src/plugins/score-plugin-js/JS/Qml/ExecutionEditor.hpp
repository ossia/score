#pragma once
#include <score/tools/ProjectFiles.hpp>

#include <QObject>
#include <QString>
#include <QVariantList>

#include <functional>

#include <score_plugin_js_export.h>

#include <verdigris>

namespace JS
{
class ProcessModel;
/**
 * @brief What `Editor` can do in a script that runs off the GUI thread.
 *
 * A Script runs on the execution thread (or the render thread for one with
 * texture ports), where no document object may be touched. Its `Editor` only
 * resolves file paths, against the roots of the document of the process that
 * is running. Any other function is queued to the GUI thread and run there on
 * the document of the process, returning undefined; with `Editor.strict` set
 * it throws instead. Structural edits belong to the ScriptUI, which the Script
 * can ask through uiSend().
 */
class SCORE_PLUGIN_JS_EXPORT ExecutionEditor final : public QObject
{
  W_OBJECT(ExecutionEditor)
public:
  using QObject::QObject;

  QString locateFilePath(QString path);
  W_SLOT(locateFilePath)
  QString relativizeFilePath(QString path);
  W_SLOT(relativizeFilePath)

  //! Queues Editor.<name>(args...) for the GUI thread.
  void forward(QString name, QVariantList args);
  W_SLOT(forward)

  bool strict() const noexcept { return m_strict; }
  void setStrict(bool s) noexcept { m_strict = s; }
  W_PROPERTY(bool, strict READ strict WRITE setStrict)

  //! How the calls of a Script reach the GUI thread.
  using Forward = std::function<void(const QString&, const QVariantList&)>;
  //! Queues the calls to run against the document of `process`, through the
  //! same queued connection as Script.uiSend.
  static Forward forwarderFor(ProcessModel& process);

  //! Engines that run Script objects get the restricted Editor, whichever
  //! thread they are on: a GPU script renders on the GUI thread unless the
  //! graphics are threaded.
  static void markExecutionEngine(QObject& engine);
  static bool isExecutionEngine(const QObject& engine);

  //! Sets the roots the scripts of this thread resolve against, and where
  //! their other Editor calls go, while it lives.
  struct Scope
  {
    explicit Scope(
        const score::PathRoots* roots, const Forward* forward = nullptr) noexcept;
    ~Scope();
    Scope(const Scope&) = delete;
    Scope& operator=(const Scope&) = delete;

  private:
    const score::PathRoots* m_previous{};
    const Forward* m_previousForward{};
  };

private:
  bool m_strict{};
  bool m_warned{};
};
}
