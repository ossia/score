// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com
#include "Action.hpp"
#include <QLocale>
#include <QInputMethod>
#include <QGuiApplication>

#include <score/actions/ActionManager.hpp>
#include <score/actions/KeyboardLayout.hpp>
#include <score/selection/SelectionStack.hpp>
#include <score/widgets/HelpInteraction.hpp>

#include <core/presenter/DocumentManager.hpp>

#include <ossia/detail/algorithms.hpp>

#include <wobjectimpl.h>
W_OBJECT_IMPL(score::CustomActionCondition)
namespace score
{

EnableActionIfDocument::~EnableActionIfDocument() { }

void EnableActionIfDocument::action(ActionManager& mgr, MaybeDocument doc)
{
  setEnabled(mgr, bool(doc));
}

ActionCondition::ActionCondition(StringKey<ActionCondition> k)
    : m_key{std::move(k)}
{
}

ActionCondition::~ActionCondition() { }

void ActionCondition::action(ActionManager& mgr, MaybeDocument) { }

StringKey<ActionCondition> ActionCondition::key() const
{
  return m_key;
}

void ActionCondition::setEnabled(ActionManager& mgr, bool b)
{
  for(auto& action : m_actions)
  {
    auto& act = mgr.get().at(action);
    act.action()->setEnabled(b);
  }
}

ActionGroup::ActionGroup(QString prettyName, ActionGroupKey key)
    : m_name{std::move(prettyName)}
    , m_key{std::move(key)}
{
}

QString ActionGroup::prettyName() const
{
  return m_name;
}

ActionGroupKey ActionGroup::key() const
{
  return m_key;
}

Action::Action(
    QAction* act, QString text, ActionKey key, ActionGroupKey k,
    const QKeySequence& defaultShortcut)
    : m_impl{act}
    , m_text{std::move(text)}
    , m_key{std::move(key)}
    , m_groupKey{std::move(k)}
    , m_default{defaultShortcut}
    , m_current{defaultShortcut}
{
  m_impl->setShortcut(m_current);
  updateTexts();
}
namespace
{
//! Whether the keyboard types digits with Shift, as AZERTY does. macOS tells
//! what each key types; on Windows Qt tells the keyboard's language; elsewhere
//! it is the system's, which is the best guess there is.
bool keyboardDigitsNeedShift() noexcept
{
  if(!qGuiApp)
    return false;
  if(const auto shift = layoutDigitsNeedShift())
    return *shift;
  // Without an input method that tells, the system's
  QLocale kb = QGuiApplication::inputMethod()->locale();
  if(kb.territory() == QLocale::AnyTerritory)
    kb = QLocale::system();
  switch(kb.territory())
  {
    case QLocale::France:
    case QLocale::Belgium:
    case QLocale::Monaco:
      return true;
    default:
      return false;
  }
}

//! b is a with Shift, on a key that types a digit
bool shiftedDigit(const QKeySequence& a, const QKeySequence& b) noexcept
{
  if(a.count() != 1 || b.count() != 1)
    return false;
  const auto ka = a[0], kb = b[0];
  return kb.key() == ka.key() && ka.key() >= Qt::Key_0 && ka.key() <= Qt::Key_9
         && kb.keyboardModifiers() == (ka.keyboardModifiers() | Qt::ShiftModifier);
}
}

Action::Action(
    QAction* act, QString text, ActionKey key, ActionGroupKey k,
    const QKeySequence& defaultShortcut, const QKeySequence& defaultShortcut2)
    : m_impl{act}
    , m_text{std::move(text)}
    , m_key{std::move(key)}
    , m_groupKey{std::move(k)}
{
  // The one the keyboard types is the one shown: first
  const bool shifted
      = shiftedDigit(defaultShortcut, defaultShortcut2) && keyboardDigitsNeedShift();
  m_default = shifted ? defaultShortcut2 : defaultShortcut;
  m_current = m_default;
  m_impl->setShortcuts({m_current, shifted ? defaultShortcut : defaultShortcut2});
  updateTexts();
}

Action::Action(
    QAction* act, QString text, const char* key, const char* group_key,
    const QKeySequence& defaultShortcut)
    : m_impl{act}
    , m_text{std::move(text)}
    , m_key{key}
    , m_groupKey{group_key}
    , m_default{defaultShortcut}
    , m_current{defaultShortcut}
{
  m_impl->setShortcut(m_current);
  updateTexts();
}

namespace
{
//! Where the first line of a tooltip ends: its name, the help comes under it
qsizetype nameEnd(const QString& tip) noexcept
{
  const auto end = tip.indexOf('\n');
  return end < 0 ? tip.size() : end;
}

//! The tooltip with the keys after its name, unless they are there already,
//! alone or among others: "Select and Move (S, M)"
QString withKeys(QString tip, const QKeySequence& keys)
{
  if(keys.isEmpty())
    return tip;
  const auto end = nameEnd(tip);
  const QString name = tip.left(end);
  if(const auto open = name.lastIndexOf(QStringLiteral(" (")); open >= 0 && name.endsWith(')'))
  {
    const auto shown = name.mid(open + 2, name.size() - open - 3).split(QStringLiteral(", "));
    if(shown.contains(keys.toString(QKeySequence::NativeText))
       || shown.contains(keys.toString(QKeySequence::PortableText)))
      return tip;
  }
  return tip.replace(0, end, score::withShortcut(name, keys));
}

//! The tooltip without these keys after its name
QString withoutKeys(QString tip, const QKeySequence& keys)
{
  if(keys.isEmpty())
    return tip;
  const auto end = nameEnd(tip);
  for(auto format : {QKeySequence::NativeText, QKeySequence::PortableText})
  {
    const QString shown = QStringLiteral(" (%1)").arg(keys.toString(format));
    if(QStringView{tip}.left(end).endsWith(shown))
      return tip.remove(end - shown.size(), shown.size());
  }
  return tip;
}
}

ActionKey Action::key() const
{
  return m_key;
}

QAction* Action::action() const
{
  return m_impl;
}

QKeySequence Action::shortcut()
{
  return m_current;
}

void Action::setShortcut(const QKeySequence& shortcut)
{
  const QKeySequence previous = m_impl->shortcut();
  m_current = shortcut;
  m_impl->setShortcut(shortcut);
  const QString tip = m_impl->toolTip();
  if(const QString name = withoutKeys(tip, previous); name != tip)
    m_impl->setToolTip(name);
  updateTexts();
}

QKeySequence Action::defaultShortcut()
{
  return m_default;
}

void Action::updateTexts()
{
  m_impl->setText(m_text);

  const QKeySequence keys = m_impl->shortcut();
  QString clearText = m_text;
  clearText.remove('&');
  clearText = score::withShortcut(clearText, keys);

  // Never empty: without one of its own, Qt gives the action's text, which it
  // then keeps following
  const QString tip = m_impl->toolTip();
  if(const QString shown = withKeys(tip, keys); shown != tip)
    m_impl->setToolTip(shown);
  if(m_impl->whatsThis().isEmpty())
    m_impl->setWhatsThis(clearText);
  if(m_impl->statusTip().isEmpty())
    m_impl->setStatusTip(clearText);
}

DocumentActionCondition::~DocumentActionCondition() { }

FocusActionCondition::~FocusActionCondition() { }

SelectionActionCondition::~SelectionActionCondition() { }

CustomActionCondition::~CustomActionCondition() { }
}
