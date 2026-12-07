#include "ControlClipboard.hpp"

#include <State/ValueClipboard.hpp>

#include <Process/Commands/SetControlValue.hpp>
#include <Process/Dataflow/Port.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/document/DocumentContext.hpp>

#include <ossia/network/domain/domain.hpp>

#include <QApplication>
#include <QClipboard>
#include <QMenu>

namespace Process
{
std::optional<ossia::value>
pastableControlValue(const Process::ControlInlet& inlet, const QMimeData* mime)
{
  auto v = State::valueFromMimeData(mime);
  if(!v)
    return std::nullopt;
  return State::conformValue(
      std::move(*v), inlet.value(), inlet.domain().get(), ossia::bounding_mode::CLIP);
}

bool pasteControlValue(
    const Process::ControlInlet& inlet, const QMimeData* mime,
    const score::DocumentContext& ctx)
{
  auto v = pastableControlValue(inlet, mime);
  if(!v)
    return false;
  if(*v != inlet.value())
    CommandDispatcher<>{ctx.commandStack}.submit(
        new Process::SetControlValue{inlet, std::move(*v)});
  return true;
}

void addControlValueActions(
    QMenu& menu, const Process::Port& port, const score::DocumentContext& ctx)
{
  const ossia::value* current{};
  auto inlet = qobject_cast<const Process::ControlInlet*>(&port);
  if(inlet)
    current = &inlet->value();
  else if(auto outlet = qobject_cast<const Process::ControlOutlet*>(&port))
    current = &outlet->value();
  else
    return;

  auto copy = menu.addAction(QObject::tr("Copy value"));
  copy->setEnabled(current->valid());
  QObject::connect(copy, &QAction::triggered, &port, [current] {
    State::copyValueToClipboard(*current);
  }, Qt::QueuedConnection);

  if(!inlet)
    return;

  auto paste = menu.addAction(QObject::tr("Paste value"));
  paste->setEnabled(bool(pastableControlValue(*inlet, qApp->clipboard()->mimeData())));
  QObject::connect(paste, &QAction::triggered, inlet, [inlet, &ctx] {
    pasteControlValue(*inlet, qApp->clipboard()->mimeData(), ctx);
  }, Qt::QueuedConnection);
}
}
