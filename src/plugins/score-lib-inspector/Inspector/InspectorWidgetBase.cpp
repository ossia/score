// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com
#include "InspectorWidgetBase.hpp"

#include <Inspector/InspectorHeader.hpp>
#include <Inspector/InspectorLayout.hpp>

#include <score/model/Skin.hpp>
#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/document/DocumentContext.hpp>
#include <score/model/IdentifiedObjectAbstract.hpp>
#include <score/selection/SelectionDispatcher.hpp>
#include <score/widgets/InspectorSection.hpp>
#include <score/widgets/MarginLess.hpp>

#include <QScrollArea>

#include <span>

#include <wobjectimpl.h>
W_OBJECT_IMPL(Inspector::InspectorWidgetBase)
namespace Inspector
{
InspectorWidgetBase::InspectorWidgetBase(
    const IdentifiedObjectAbstract& inspectedObj, const score::DocumentContext& ctx,
    QWidget* parent, QString name)
    : QWidget(parent)
    , m_inspectedObject{inspectedObj}
    , m_context{ctx}
    , m_commandDispatcher(new CommandDispatcher<>{ctx.commandStack})
{
  m_layout = new VBoxLayout;
  m_layout->setSpacing(0);
  setLayout(m_layout);
  setupColumns(*this);

  m_header = new Header{name, this};

  // Everything but the band scrolls together
  auto scrollArea = new QScrollArea;
  scrollArea->setWidgetResizable(true);
  scrollArea->setFrameStyle(QFrame::NoFrame);
  scrollArea->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  scrollArea->setSizeAdjustPolicy(QScrollArea::AdjustToContents);
  scrollArea->setSizePolicy(
      QSizePolicy::MinimumExpanding, QSizePolicy::MinimumExpanding);
  auto contents = new QWidget;
  auto contentsLayout = new VBoxLayout{contents};
  contentsLayout->setSpacing(0);
  contentsLayout->setSizeConstraint(QLayout::SetMinimumSize);
  m_headerLayout = new VBoxLayout;
  m_headerLayout->setContentsMargins(0, score::scaledPixels(8), 0, 0);
  contentsLayout->addLayout(m_headerLayout);
  m_scrollAreaLayout = new VBoxLayout;
  contentsLayout->addLayout(m_scrollAreaLayout, 1);
  scrollArea->setWidget(contents);

  m_layout->addWidget(m_header);
  m_layout->addWidget(scrollArea);
}

InspectorWidgetBase::~InspectorWidgetBase()
{
  delete m_commandDispatcher;
}

void InspectorWidgetBase::updateSectionsView(
    QVBoxLayout* layout, const std::vector<QWidget*>& contents)
{
  // The band and the scroll area stay
  if(layout == m_layout)
    return updateAreaLayout(contents);

  while(!layout->isEmpty())
  {
    auto item = layout->takeAt(0);

    if(auto widg = item->widget())
      delete widg;
    delete item;
  }

  for(auto section : contents)
  {
    layout->addWidget(section);
  }
}

void InspectorWidgetBase::updateAreaLayout(std::initializer_list<QWidget*> contents)
{
  fillArea(contents.begin(), contents.size());
}

void InspectorWidgetBase::updateAreaLayout(const std::vector<QWidget*>& contents)
{
  fillArea(contents.data(), contents.size());
}

void InspectorWidgetBase::fillArea(QWidget* const* contents, std::size_t count)
{
  while(!m_scrollAreaLayout->isEmpty())
  {
    auto item = m_scrollAreaLayout->takeAt(m_scrollAreaLayout->count() - 1);

    delete item->widget();
    delete item;
  }

  for(auto* widget : std::span{contents, count})
  {
    // Sections and forms go to the sides of the panel and keep their own
    // margins; anything else gets them here
    if(!qobject_cast<score::CollapsibleSection*>(widget) && !qobject_cast<Form*>(widget)
       && widget->contentsMargins().isNull())
    {
      widget->setContentsMargins(sideMargin(), 0, sideMargin(), 0);
      alignForms(*widget);
    }
    m_scrollAreaLayout->addWidget(widget);
  }
  m_scrollAreaLayout->addStretch(1);
}

void InspectorWidgetBase::addHeader(QWidget* header)
{
  m_headerLayout->addWidget(header);
}

const IdentifiedObjectAbstract& InspectorWidgetBase::inspectedObject() const
{
  return m_inspectedObject;
}
}
