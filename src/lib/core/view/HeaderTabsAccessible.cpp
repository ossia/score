#include <core/view/HeaderBar.hpp>
#include <core/view/HeaderTabsAccessible.hpp>

#include <ossia/detail/algorithms.hpp>
#include <ossia/detail/math.hpp>

#include <QAccessible>
#include <QCoreApplication>
#include <QPointer>
#include <QTabBar>
#include <QTabWidget>
#include <QWindow>

#if QT_CONFIG(accessibility)
#include <QAccessibleWidget>

#include <memory>
#include <utility>
#include <vector>
#endif

namespace score
{
#if QT_CONFIG(accessibility)
namespace
{
class DocumentTab final
    : public QAccessibleInterface
    , public QAccessibleActionInterface
{
public:
  DocumentTab(HeaderTabs& tabs, QWidget* page)
      : m_tabs{&tabs}
      , m_page{page}
  {
  }

  int index() const { return m_tabs && m_page ? m_tabs->documents().indexOf(m_page) : -1; }

  bool isValid() const override { return index() >= 0; }
  QObject* object() const override { return nullptr; }
  QWindow* window() const override
  {
    return m_tabs ? m_tabs->window()->windowHandle() : nullptr;
  }
  QAccessibleInterface* parent() const override
  {
    return QAccessible::queryAccessibleInterface(m_tabs);
  }
  QAccessibleInterface* child(int) const override { return nullptr; }
  QAccessibleInterface* childAt(int, int) const override { return nullptr; }
  int childCount() const override { return 0; }
  int indexOfChild(const QAccessibleInterface*) const override { return -1; }

  QAccessible::Role role() const override { return QAccessible::PageTab; }
  QAccessible::State state() const override
  {
    QAccessible::State s;
    const int i = index();
    if(i < 0)
    {
      s.invalid = true;
      return s;
    }
    s.selectable = true;
    s.selected = i == m_tabs->documents().currentIndex();
    s.invisible = !m_tabs->isVisible();
    s.offscreen = !m_tabs->tabRect(i).intersects(m_tabs->rect());
    return s;
  }
  QRect rect() const override
  {
    const int i = index();
    if(i < 0 || !m_tabs->isVisible())
      return {};
    const QRect r = m_tabs->tabRect(i);
    return {m_tabs->mapToGlobal(r.topLeft()), r.size()};
  }
  QString text(QAccessible::Text t) const override
  {
    const int i = index();
    if(i < 0)
      return {};
    const auto& documents = m_tabs->documents();
    switch(t)
    {
      case QAccessible::Name: {
        const QString name = documents.tabText(i);
        return documents.tabBar()->tabData(i).toBool() ? name + '*' : name;
      }
      case QAccessible::Description:
        return documents.tabToolTip(i);
      default:
        return {};
    }
  }
  void setText(QAccessible::Text, const QString&) override { }

  void* interface_cast(QAccessible::InterfaceType t) override
  {
    return t == QAccessible::ActionInterface
               ? static_cast<QAccessibleActionInterface*>(this)
               : nullptr;
  }

  static QString closeAction() { return QStringLiteral("Close"); }
  QStringList actionNames() const override
  {
    return isValid() ? QStringList{pressAction(), closeAction()} : QStringList{};
  }
  QString localizedActionName(const QString& name) const override
  {
    return name == closeAction() ? QCoreApplication::translate("score::HeaderTabs", "Close")
                                 : QAccessibleActionInterface::localizedActionName(name);
  }
  void doAction(const QString& name) override
  {
    const int i = index();
    if(i < 0)
      return;
    auto& documents = m_tabs->documents();
    if(name == pressAction())
      documents.setCurrentIndex(i);
    else if(name == closeAction())
      documents.tabCloseRequested(i);
  }
  QStringList keyBindingsForAction(const QString&) const override { return {}; }

private:
  QPointer<HeaderTabs> m_tabs;
  QPointer<QWidget> m_page;
};

class DocumentTabs final : public QAccessibleWidget
{
public:
  explicit DocumentTabs(HeaderTabs& tabs)
      : QAccessibleWidget{&tabs, QAccessible::PageTabList}
      , m_tabs{tabs}
  {
    sync(false);
  }
  ~DocumentTabs() override
  {
    for(const auto& tab : m_shown)
      QAccessible::deleteAccessibleInterface(tab.id);
  }

  int childCount() const override { return m_tabs.documents().count(); }
  QAccessibleInterface* child(int index) const override
  {
    const_cast<DocumentTabs*>(this)->sync(false);
    return ossia::valid_index(index, m_shown)
               ? QAccessible::accessibleInterface(m_shown[index].id)
               : nullptr;
  }
  int indexOfChild(const QAccessibleInterface* child) const override
  {
    const auto* tab = dynamic_cast<const DocumentTab*>(child);
    return tab ? tab->index() : -1;
  }
  QAccessibleInterface* childAt(int x, int y) const override
  {
    return child(m_tabs.tabAt(m_tabs.mapFromGlobal(QPoint{x, y})));
  }

  //! One child for each document, in the order of the tabs
  void sync(bool tell)
  {
    const auto& documents = m_tabs.documents();
    std::vector<Tab> now;
    now.reserve(documents.count());
    std::vector<QAccessible::Id> added;
    for(int i = 0; i < documents.count(); i++)
    {
      auto* page = documents.widget(i);
      const auto it = ossia::find_if(m_shown, [&](const Tab& t) { return t.page == page; });
      if(it != m_shown.end())
      {
        now.push_back(std::move(*it));
        m_shown.erase(it);
      }
      else
      {
        const auto id
            = QAccessible::registerAccessibleInterface(new DocumentTab{m_tabs, page});
        now.push_back({page, id, {}});
        added.push_back(id);
      }
    }
    const auto gone = std::exchange(m_shown, std::move(now));
    for(const auto& tab : gone)
    {
      if(tell)
        send(tab.id, QAccessible::ObjectDestroyed);
      QAccessible::deleteAccessibleInterface(tab.id);
    }

    for(auto& tab : m_shown)
    {
      auto name = QAccessible::accessibleInterface(tab.id)->text(QAccessible::Name);
      const bool isNew = ossia::contains(added, tab.id);
      const bool renamed = std::exchange(tab.name, name) != name && !isNew;
      if(tell && (isNew || renamed))
        send(tab.id, isNew ? QAccessible::ObjectCreated : QAccessible::NameChanged);
    }

    const int index = documents.currentIndex();
    const auto current
        = ossia::valid_index(index, m_shown) ? m_shown[index].id : QAccessible::Id{};
    if(std::exchange(m_current, current) != current && current && tell)
      send(current, QAccessible::Selection);
  }

private:
  struct Tab
  {
    QPointer<QWidget> page;
    QAccessible::Id id{};
    QString name;
  };

  static void send(QAccessible::Id id, QAccessible::Event type)
  {
    QAccessibleEvent event{QAccessible::accessibleInterface(id), type};
    QAccessible::updateAccessibility(&event);
  }

  HeaderTabs& m_tabs;
  std::vector<Tab> m_shown;
  QAccessible::Id m_current{};
};

QAccessibleInterface* makeInterface(const QString&, QObject* object)
{
  auto* tabs = dynamic_cast<HeaderTabs*>(object);
  return tabs ? new DocumentTabs{*tabs} : nullptr;
}
}

void makeAccessible(HeaderTabs&)
{
  QAccessible::installFactory(makeInterface);
}

void tellAccessibility(HeaderTabs& tabs)
{
  if(auto* i = dynamic_cast<DocumentTabs*>(QAccessible::queryAccessibleInterface(&tabs)))
    i->sync(true);
}
#else
void makeAccessible(HeaderTabs&) { }
void tellAccessibility(HeaderTabs&) { }
#endif
}
