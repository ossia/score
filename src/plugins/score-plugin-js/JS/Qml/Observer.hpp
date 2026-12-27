#pragma once
#include <QJSValue>
#include <QObject>
#include <QPointer>
#include <QVariant>

#include <score_plugin_js_export.h>

#include <optional>
#include <vector>
#include <verdigris>

class QJSEngine;
namespace score
{
class Document;
}
namespace JS
{
class Handle;

/**
 * @brief One Editor.observe() subscription.
 *
 * Follows a handle rather than an object: when the object goes away (an undo)
 * and comes back (the redo), the subscription attaches to the new one. The
 * callback runs at most once per event-loop turn, and only when what it
 * watches differs from what it was last given.
 */
class SCORE_PLUGIN_JS_EXPORT Observation final : public QObject
{
  W_OBJECT(Observation)
public:
  enum class What
  {
    Value,
    Name,
    Label,
    Comment,
    Tags,
    Processes,
    Children,
    Ports,
    Cables,
    Executing,
    Position,
    Date,
    Duration,
    Waiting,
    Pending,
    Runs,
    Scene,
    Triggered,
    Alive,
    UndoIndex,
    Devices,
    Playing
  };
  static std::optional<What> parse(const QString& what) noexcept;
  static bool isDocumentLevel(What w) noexcept;
  //! Comma-separated list of what parse() accepts, for error messages.
  static QString accepted();

  //! @p target is null for document-level observations. With @p initial, the
  //! callback also runs once, on the next event-loop turn, with the current
  //! state.
  Observation(
      QJSEngine& engine, score::Document& doc, const Handle* target, What what,
      QJSValue callback, QObject* parent, bool initial = false);
  ~Observation() override;

  void dispose();
  W_INVOKABLE(dispose)

  bool active() const noexcept { return !m_disposed; }
  //! False when what it was asked to follow does not exist in the target.
  bool follows() const noexcept { return m_follows; }

private:
  void attach();
  void detach();
  void schedule();
  void fire();
  //! Null when the target does not resolve.
  std::optional<QVariant> snapshot(QObject* obj) const;
  QJSValue toJs(const QVariant& v) const;
  bool eventFilter(QObject* watched, QEvent* event) override;

  QPointer<QJSEngine> m_engine;
  QPointer<score::Document> m_doc;
  Handle* m_target{};
  What m_what{};
  QJSValue m_callback;

  QPointer<QObject> m_attached;
  std::vector<QMetaObject::Connection> m_connections;
  std::optional<QVariant> m_last;
  int m_fired{};
  bool m_pending{};
  bool m_disposed{};
  bool m_follows{true};
};
}
