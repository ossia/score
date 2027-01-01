#include "LeavingRows.hpp"

#include <Process/Dataflow/Port.hpp>
#include <Process/Dataflow/UserPorts.hpp>
#include <Process/Process.hpp>

#include <Scenario/Document/Interval/IntervalModel.hpp>

#include <Dataflow/UserPorts.hpp>
#include <Inspector/InspectorLayout.hpp>

#include <score/document/DocumentContext.hpp>
#include <score/document/DocumentInterface.hpp>
#include <score/model/path/ObjectPath.hpp>
#include <score/selection/SelectionDispatcher.hpp>
#include <score/selection/SelectionStack.hpp>
#include <score/tools/Bind.hpp>
#include <score/widgets/HelpInteraction.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>

#include <ossia/detail/algorithms.hpp>

#include <utility>
#include <vector>

#include <QLabel>

namespace Scenario
{
//! What gives this type
static std::vector<const Process::ProcessModel*>
sourcesOf(const IntervalModel& interval, Process::PortType type)
{
  std::vector<const Process::ProcessModel*> res;
  for(const auto outlet : Dataflow::outletsLeaving(interval, type))
    if(const auto process = Process::parentProcess(outlet);
       process && !ossia::contains(res, process))
      res.push_back(process);
  return res;
}

LeavingRows::LeavingRows(
    const IntervalModel& interval, const score::DocumentContext& ctx,
    Inspector::Layout& lay, QWidget* parent)
    : QObject{parent}
    , m_interval{&interval}
    , m_context{ctx}
    , m_rows{
          Row{.type = Process::PortType::Midi}, Row{.type = Process::PortType::Texture},
          Row{.type = Process::PortType::Geometry}}
{
  for(auto& row : m_rows)
  {
    row.from = new QLabel{parent};
    row.from->setObjectName(QStringLiteral("Leaving") + Process::portTypeKey(row.type));
    row.from->setTextFormat(Qt::RichText);
    row.from->setTextInteractionFlags(Qt::LinksAccessibleByMouse);
    row.from->setWordWrap(true);
    score::setHelp(
        row.from, tr("What else goes up from this interval to its parent, and from "
                     "which process"));
    lay.addRow(Process::portTypeKey(row.type), row.from);
    row.label = lay.labelForField(row.from);
    connect(
        row.from, &QLabel::linkActivated, this,
        [this, type = row.type](const QString& link) {
      if(!m_interval)
        return;
      for(const auto process : sourcesOf(*m_interval, type))
        if(score::IDocument::unsafe_path(*process).toString() == link)
          return score::SelectionDispatcher{m_context.selectionStack}.select(*process);
    }, Qt::QueuedConnection);
  }
  con(ctx.document.commandStack(), &score::CommandStack::stackChanged, this, [this] {
    if(std::exchange(m_pending, true))
      return;
    QMetaObject::invokeMethod(this, [this] {
      m_pending = false;
      update();
    }, Qt::QueuedConnection);
  });
  update();
}

LeavingRows::~LeavingRows() = default;

void LeavingRows::update()
{
  if(!m_interval)
    return;
  for(auto& row : m_rows)
  {
    QStringList links;
    for(const auto process : sourcesOf(*m_interval, row.type))
    {
      const auto& name = process->metadata().getName();
      links.push_back(
          QStringLiteral("<a href=\"%1\">%2</a>")
              .arg(
                  score::IDocument::unsafe_path(*process).toString().toHtmlEscaped(),
                  (name.isEmpty() ? process->prettyName() : name).toHtmlEscaped()));
    }
    row.from->setText(links.join(QStringLiteral(", ")));
    row.from->setVisible(!links.empty());
    if(row.label)
      row.label->setVisible(!links.empty());
  }
}
}
