#pragma once
#include <QJSValue>
#include <QObject>
#include <QPointer>
#include <QQmlParserStatus>

#include <score_plugin_js_export.h>

#include <verdigris>

namespace JS
{
class Observation;

/**
 * @brief Editor.observe as a QML item.
 *
 * @code
 * Score.UI.Observer {
 *   target: someHandle      // an object or a handle; null for the document
 *   what: "name"            // what Editor.observe accepts
 *   onValueChanged: console.log(value)
 * }
 * @endcode
 *
 * `value` holds what was last observed, starting with the current state on
 * the first event-loop turn (set `initial: false` to only hear changes).
 * The observation follows the target across undo and redo, and works on the
 * document of the ScriptUI the item belongs to.
 */
class SCORE_PLUGIN_JS_EXPORT ObserverItem
    : public QObject
    , public QQmlParserStatus
{
  W_OBJECT(ObserverItem)
  W_INTERFACE(QQmlParserStatus)

public:
  explicit ObserverItem(QObject* parent = nullptr);
  ~ObserverItem() override;

  void classBegin() override;
  void componentComplete() override;

  QJSValue target() const noexcept { return m_target; }
  void setTarget(const QJSValue& t);
  void targetChanged() W_SIGNAL(targetChanged)
  W_PROPERTY(QJSValue, target READ target WRITE setTarget NOTIFY targetChanged)

  QString what() const noexcept { return m_what; }
  void setWhat(const QString& w);
  void whatChanged() W_SIGNAL(whatChanged)
  W_PROPERTY(QString, what READ what WRITE setWhat NOTIFY whatChanged)

  bool enabled() const noexcept { return m_enabled; }
  void setEnabled(bool e);
  void enabledChanged() W_SIGNAL(enabledChanged)
  W_PROPERTY(bool, enabled READ enabled WRITE setEnabled NOTIFY enabledChanged)

  bool initial() const noexcept { return m_initial; }
  void setInitial(bool i);
  void initialChanged() W_SIGNAL(initialChanged)
  W_PROPERTY(bool, initial READ initial WRITE setInitial NOTIFY initialChanged)

  QJSValue value() const noexcept { return m_value; }
  void valueChanged() W_SIGNAL(valueChanged)
  W_PROPERTY(QJSValue, value READ value NOTIFY valueChanged)

  void observed(QJSValue v);
  W_INVOKABLE(observed)

private:
  void rebuild();
  void stop();

  QJSValue m_target;
  QString m_what;
  QJSValue m_value;
  QPointer<Observation> m_observation;
  bool m_complete{};
  bool m_enabled{true};
  bool m_initial{true};
};
}
