// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com
#include "MessagesPanel.hpp"

#include <score/tools/Bind.hpp>
#include <score/widgets/HelpInteraction.hpp>
#include <score/widgets/Notifications.hpp>

#include <core/application/SafeQApplication.hpp>

#include <ossia/detail/fmt.hpp>
#include <ossia/detail/logger.hpp>
#include <ossia/detail/ssize.hpp>

#include <ossia-qt/invoke.hpp>

#include <QFileInfo>
#include <QListView>
#include <QMenu>
#include <QTabWidget>
#include <QTimer>

#include <wobjectimpl.h>

#include <deque>
W_OBJECT_IMPL(score::MessagesPanelDelegate)
namespace score
{
struct LogMessage
{
  QString message;
  QColor color;
};

class LogMessagesItemModel final : public QAbstractItemModel
{
public:
  LogMessagesItemModel(QObject* parent)
      : QAbstractItemModel{parent}
      , m_buffer{}
  {
    m_updateScheduler.setInterval(100);
    con(m_updateScheduler, &QTimer::timeout, this, &LogMessagesItemModel::update);
    m_updateScheduler.start();
  }

  std::size_t m_lastCount = 0;
  void update()
  {
    const auto n = m_buffer.size();
    if(m_lastCount < n)
    {
      beginInsertRows(QModelIndex(), m_lastCount, n);
      m_lastCount = n;
      endInsertRows();

      if(n > 600)
      {
        auto diff = n - 500;
        beginRemoveRows(QModelIndex(), 0, diff);
        m_buffer.erase(m_buffer.begin(), m_buffer.begin() + diff);
        m_lastCount = 500;
        endRemoveRows();
      }
    }
  }

  void push(LogMessage m) { m_buffer.push_back(std::move(m)); }

  void clear()
  {
    beginResetModel();
    m_buffer.clear();
    m_lastCount = 0;
    endResetModel();
  }

  QModelIndex index(int row, int column, const QModelIndex& parent) const override
  {
    return createIndex(row, column, nullptr);
  }
  QModelIndex parent(const QModelIndex& child) const override { return {}; }
  int rowCount(const QModelIndex& parent) const override { return m_lastCount; }
  int columnCount(const QModelIndex& parent) const override { return 1; }

  QVariant data(const QModelIndex& index, int role) const override
  {
    if(index.row() < std::ssize(m_buffer))
    {
      switch(role)
      {
        case Qt::DisplayRole:
          return m_buffer[index.row()].message;
        case Qt::BackgroundRole:
          return m_buffer[index.row()].color;
      }
    }

    return {};
  }

  std::deque<LogMessage> m_buffer;

  QTimer m_updateScheduler;
};

static MessagesPanelDelegate* g_messagesPanel{};

static void
LogToMessagePanel(QtMsgType type, const QMessageLogContext& context, const QString& msg)
{
  SafeQApplication::DebugOutput(type, context, msg);

  // Same throttle decision, so a runaway message does not fill the panel
  // either. DebugOutput has already counted this message.
  if(SafeQApplication::lastMessageWasSuppressed())
    return;

  if(!g_messagesPanel)
    return;

  auto basename_arr = QFileInfo(context.file).baseName().toUtf8();
  auto filename = basename_arr.constData();

  QByteArray localMsg = msg.toLocal8Bit();
  switch(type)
  {
    case QtDebugMsg:
      g_messagesPanel->qtLog(fmt::format(
          "Debug: {} ({}:{})", localMsg.constData(), filename, context.line));
      break;
    case QtInfoMsg:
      g_messagesPanel->qtLog(
          fmt::format("Info: {} ({}:{})", localMsg.constData(), filename, context.line));
      break;
    case QtWarningMsg:
      g_messagesPanel->qtLog(
          fmt::format("Warn: {} ({}:{})", localMsg.constData(), filename, context.line));
      break;
    case QtCriticalMsg:
      g_messagesPanel->qtLog(fmt::format(
          "Critical: {} ({}:{})", localMsg.constData(), filename, context.line));
      break;
    case QtFatalMsg:
      g_messagesPanel->qtLog(fmt::format(
          "Fatal: {} ({}:{})", localMsg.constData(), filename, context.line));
  }
}

MessagesPanelDelegate::MessagesPanelDelegate(const score::GUIApplicationContext& ctx)
    : score::PanelDelegate{ctx}
    , m_itemModel{new LogMessagesItemModel{this}}
    , m_widget{new VisibilityNotifying<QListView>}
    , m_tabs{new QTabWidget}
    , m_notifications{new VisibilityNotifying<QListWidget>}
{
  qInstallMessageHandler(LogToMessagePanel);
  m_widget->setModel(m_itemModel);
  score::setHelp(
      m_widget, QObject::tr("This panel displays all warnings, errors and logs. \n"
                            "It is generally a good place to look first if something \n"
                            "is not behaving as it should"));
  m_widget->setContextMenuPolicy(Qt::ContextMenuPolicy::CustomContextMenu);
  connect(
      m_widget, &QListView::customContextMenuRequested, this, [this](const QPoint& pos) {
    QMenu m{};
    auto act = m.addAction(QObject::tr("Clear"));
    auto res = m.exec(QCursor::pos());
    if(res == act)
    {
      m_itemModel->clear();
    }
  });

  m_notifications->setWordWrap(true);
  m_notifications->setSelectionMode(QAbstractItemView::NoSelection);
  m_notifications->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  score::setHelp(
      m_notifications,
      QObject::tr("The notifications since score started, the last one first"));
  connect(
      &Notifications::instance(), &Notifications::historyChanged, this,
      &MessagesPanelDelegate::refreshNotifications);
  connect(
      m_notifications, &VisibilityNotifying<QListWidget>::visibilityChanged, this,
      &MessagesPanelDelegate::refreshNotifications);

  m_tabs->setDocumentMode(true);
  m_tabs->addTab(m_widget, QObject::tr("Log"));
  m_tabs->addTab(m_notifications, QObject::tr("Notifications"));

  g_messagesPanel = this;
}

void MessagesPanelDelegate::refreshNotifications()
{
  if(!m_notifications->isVisible())
    return;
  m_notifications->clear();
  const auto& records = Notifications::instance().history();
  for(auto it = records.rbegin(); it != records.rend(); ++it)
  {
    QString line = it->time.toString(QStringLiteral("HH:mm:ss  ")) + it->title;
    if(it->count > 1)
      line += QStringLiteral(" (%1×)").arg(it->count);
    if(!it->text.isEmpty())
      line += QChar('\n') + it->text;
    m_notifications->addItem(line);
  }
}

MessagesPanelDelegate::~MessagesPanelDelegate()
{
  g_messagesPanel = nullptr;
  qInstallMessageHandler(SafeQApplication::DebugOutput);
}

QWidget* MessagesPanelDelegate::widget()
{
  return m_tabs;
}

const score::PanelStatus& MessagesPanelDelegate::defaultPanelStatus() const
{
  static const score::PanelStatus status{
      false,
      false,
      Qt::LeftDockWidgetArea,
      10,
      QObject::tr("Message log"),
      "messages",
      QObject::tr("Ctrl+Shift+G")};

  return status;
}

void MessagesPanelDelegate::qtLog(const std::string& str)
{
  ossia::qt::run_async(this, [this, str] {
    if(m_itemModel && m_widget)
    {
      push(QString::fromStdString(str), score::log::dark4);
    }
  });
}

void MessagesPanelDelegate::push(const QString& str, const QColor& col)
{
  if(!m_widget->isVisible())
    return;

  m_itemModel->push({str, col});
  m_widget->scrollToBottom();
}

std::unique_ptr<score::PanelDelegate>
MessagesPanelDelegateFactory::make(const score::GUIApplicationContext& ctx)
{
  return std::make_unique<MessagesPanelDelegate>(ctx);
}
}
