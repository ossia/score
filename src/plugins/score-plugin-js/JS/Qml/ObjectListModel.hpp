#pragma once
#include <QAbstractListModel>
#include <QJSValue>
#include <QPointer>
#include <QQmlParserStatus>
#include <QVariantMap>

#include <score_plugin_js_export.h>

#include <memory>
#include <vector>
#include <verdigris>

namespace JS
{
class Handle;

/**
 * @brief The children of a scenario or of a process host as a list model
 * that follows the document.
 *
 * @code
 * ListView {
 *   model: Score.UI.ObjectList {
 *     target: root.scenario   // a scenario, an interval or a process host
 *     type: "Interval"        // "Interval", "Sync", "Event", "State", "Process"
 *     tag: "cue"              // only the objects with this tag
 *     sortBy: "date"          // "date", "name", "y", or "" for the model's order
 *   }
 *   delegate: Text { text: name + " " + date }
 * }
 * @endcode
 *
 * Rows are matched by object: after each edit, undo or redo the rows
 * concerned are inserted, removed or moved, and only the rows whose roles
 * changed are updated, in place, so views keep their delegates. Moves in the timeline count once the drag
 * is over. Roles: object (a handle), name, tags, date and
 * duration (ms), y, objectId.
 */
class SCORE_PLUGIN_JS_EXPORT ObjectListModel
    : public QAbstractListModel
    , public QQmlParserStatus
{
  W_OBJECT(ObjectListModel)
  W_INTERFACE(QQmlParserStatus)

public:
  explicit ObjectListModel(QObject* parent = nullptr);
  ~ObjectListModel() override;

  void classBegin() override;
  void componentComplete() override;

  int rowCount(const QModelIndex& parent = {}) const override;
  QVariant data(const QModelIndex& index, int role) const override;
  QHash<int, QByteArray> roleNames() const override;

  QJSValue target() const noexcept { return m_target; }
  void setTarget(const QJSValue& t);
  void targetChanged() W_SIGNAL(targetChanged)
  W_PROPERTY(QJSValue, target READ target WRITE setTarget NOTIFY targetChanged)

  QString type() const noexcept { return m_type; }
  void setType(const QString& t);
  void typeChanged() W_SIGNAL(typeChanged)
  W_PROPERTY(QString, type READ type WRITE setType NOTIFY typeChanged)

  QString tag() const noexcept { return m_tag; }
  void setTag(const QString& t);
  void tagChanged() W_SIGNAL(tagChanged)
  W_PROPERTY(QString, tag READ tag WRITE setTag NOTIFY tagChanged)

  QString sortBy() const noexcept { return m_sortBy; }
  void setSortBy(const QString& t);
  void sortByChanged() W_SIGNAL(sortByChanged)
  W_PROPERTY(QString, sortBy READ sortBy WRITE setSortBy NOTIFY sortByChanged)

  int count() const noexcept { return int(m_rows.size()); }
  void countChanged() W_SIGNAL(countChanged)
  W_PROPERTY(int, count READ count NOTIFY countChanged)

  //! The handle of a row, or null.
  QObject* get(int row) const;
  W_INVOKABLE(get)

  //! Recomputes the rows now rather than on the next event-loop turn.
  void refresh();
  W_INVOKABLE(refresh)

private:
  void schedule();
  void rewatch();
  QObject* resolveTarget() const;
  std::vector<QObject*> compute() const;

  QJSValue m_target;
  QString m_type{QStringLiteral("Interval")};
  QString m_tag;
  QString m_sortBy;

  struct Row
  {
    QPointer<QObject> object;
    QObject* handle{};
    // What the views were last told, to tell them only of what changed.
    QString name;
    QVariantMap tags;
    double date{};
    double duration{};
    double y{};
  };
  //! Reads the roles of the row from its object; the roles that changed.
  static QList<int> update(Row& row);
  //! Refreshes when `obj` goes away.
  void watch(QObject* obj);
  std::vector<Row> m_rows;
  std::vector<QMetaObject::Connection> m_connections;
  struct Watcher;
  std::unique_ptr<Watcher> m_watcher;
  bool m_complete{};
  bool m_scheduled{};
};
}
