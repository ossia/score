#pragma once
#include <score/plugins/panel/PanelDelegate.hpp>
#include <score/plugins/panel/PanelDelegateFactory.hpp>

#include <QListView>
#include <QListWidget>
#include <QWidget>

#include <score_lib_base_export.h>
#include <wobjectimpl.h>
class QTabWidget;
class QDockWidget;
namespace score
{
class LogMessagesItemModel;

// REFACTORME
namespace log
{
static const QColor dark1 = QColor(Qt::darkGray).darker();
static const QColor dark2 = dark1.darker(); // almost darker than black
static const QColor dark3 = QColor(Qt::darkRed).darker();
static const QColor dark4 = QColor(Qt::darkBlue).darker();
}

template <typename T>
class VisibilityNotifying : public T
{
  W_OBJECT(VisibilityNotifying<T>)
public:
  using T::T;

  void visibilityChanged(bool visible) W_SIGNAL(visibilityChanged, visible);

  void showEvent(QShowEvent* event) override
  {
    visibilityChanged(true);
    T::showEvent(event);
  }
  void hideEvent(QHideEvent* event) override
  {
    visibilityChanged(false);
    T::hideEvent(event);
  }
};

W_OBJECT_IMPL(VisibilityNotifying<T>, template <typename T>)

class SCORE_LIB_BASE_EXPORT MessagesPanelDelegate final
    : public QObject
    , public score::PanelDelegate
{
  friend class err_sink;
  W_OBJECT(MessagesPanelDelegate)

public:
  MessagesPanelDelegate(const score::GUIApplicationContext& ctx);
  ~MessagesPanelDelegate();

  void push(const QString& str, const QColor& col);
  void qtLog(const std::string& str);

  QWidget* widget() override;
  //! What score and its libraries print, a tab of the panel
  VisibilityNotifying<QListView>* log() const noexcept { return m_widget; }

private:
  const score::PanelStatus& defaultPanelStatus() const override;

  LogMessagesItemModel* m_itemModel{};
  void refreshNotifications();

  VisibilityNotifying<QListView>* m_widget{};
  QTabWidget* m_tabs{};
  VisibilityNotifying<QListWidget>* m_notifications{};
};

class MessagesPanelDelegateFactory final : public score::PanelDelegateFactory
{
  SCORE_CONCRETE("84a66cbe-aee3-496a-b7f4-0ea0d699deac")

  std::unique_ptr<score::PanelDelegate>
  make(const score::GUIApplicationContext& ctx) override;
};
}
