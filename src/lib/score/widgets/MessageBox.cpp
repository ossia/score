#include "MessageBox.hpp"

#include <score/application/ApplicationContext.hpp>
#include <score/application/GUIApplicationContext.hpp>
#include <score/widgets/Notifications.hpp>
#include <score/widgets/Pixmap.hpp>

#include <core/application/ApplicationSettings.hpp>

#include <QApplication>
#include <QDebug>
#include <QMainWindow>
#include <QMessageBox>

namespace score
{
bool interactiveSession() noexcept
{
  if(qEnvironmentVariableIsSet("SCORE_SANITIZE_SKIP_CHECKS"))
    return false;
  const auto& settings = score::AppContext().applicationSettings;
  if(!settings.gui)
    return false;
  // A script drives the session: a dialog would wait for a click that never
  // comes.
  if(settings.hasScript)
    return false;
  if(!qobject_cast<QApplication*>(qApp))
    return false;

  const auto& platform = QGuiApplication::platformName();
  return platform != QLatin1String("offscreen")
         && platform != QLatin1String("minimal");
}

namespace
{
//! Whether what is reported is about a dialog, or a window of its own: a card
//! in the main window would be behind it, or could not be reached
bool inDialog(const QWidget* parent)
{
  if(QApplication::activeModalWidget())
    return true;
  const QWidget* main = score::GUIAppContext().mainWindow;
  return !main || (parent && parent->window() != main);
}

#if defined(__EMSCRIPTEN__)
// QMessageBox::exec() needs a nested event loop, which the browser main thread
// cannot provide: the call must return before the user answers. Notifications
// (which nothing waits on) are therefore shown modeless, so that errors are at
// least visible; question(), whose answer is a return value, stays text-only.
int notify(
    QWidget* parent, const QString& title, const QString& text, const QString& icon)
{
  qDebug() << title << "\n" << text;

  if(!score::AppContext().applicationSettings.gui)
    return 0;

  auto msg = new QMessageBox{{}, title, text, QMessageBox::Ok, parent};
  msg->setIconPixmap(score::get_pixmap(icon));
  msg->setAttribute(Qt::WA_DeleteOnClose);
  msg->setWindowModality(Qt::NonModal);
  msg->show();
  msg->raise();
  return 0;
}
#endif
}

int question(QWidget* parent, const QString& title, const QString& text)
{
#if !defined(__EMSCRIPTEN__)
  if(score::AppContext().applicationSettings.gui)
  {
    auto msg
        = new QMessageBox{{}, title, text, QMessageBox::Yes | QMessageBox::No, parent};
    msg->setIconPixmap(
        score::get_pixmap(QStringLiteral(":/icons/message_question.png")));

    int idx = msg->exec();
    msg->deleteLater();
    return idx;
  }
  else
#endif
  {
    qDebug() << title << "\n" << text;
    return 0;
  }
}

int information(QWidget* parent, const QString& title, const QString& text)
{
#if defined(__EMSCRIPTEN__)
  return notify(
      parent, title, text, QStringLiteral(":/icons/message_information.png"));
#else
  // Nobody to close it (a script drives the session, tests, offscreen): exec()
  // would never return
  if(interactiveSession())
  {
    auto msg = new QMessageBox{{}, title, text, QMessageBox::Ok, parent};
    msg->setIconPixmap(
        score::get_pixmap(QStringLiteral(":/icons/message_information.png")));

    int idx = msg->exec();
    msg->deleteLater();
    return idx;
  }
  else
  {
    qInfo().noquote() << title + QStringLiteral(": ") + text;
    return 0;
  }
#endif
}

int warning(QWidget* parent, const QString& title, const QString& text)
{
  if(interactiveSession() && inDialog(parent))
  {
#if defined(__EMSCRIPTEN__)
    return notify(parent, title, text, QStringLiteral(":/icons/message_warning.png"));
#else
    auto msg = new QMessageBox{{}, title, text, QMessageBox::Ok, parent};
    msg->setIconPixmap(score::get_pixmap(QStringLiteral(":/icons/message_warning.png")));

    int idx = msg->exec();
    msg->deleteLater();
    return idx;
#endif
  }

  score::notify({.title = title, .text = text, .kind = NotificationKind::Error});
  return QMessageBox::Ok;
}
}
