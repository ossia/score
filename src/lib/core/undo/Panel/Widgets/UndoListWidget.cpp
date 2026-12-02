// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com
#include "UndoListWidget.hpp"

#include <score/tools/Bind.hpp>

#include <core/command/CommandStack.hpp>

#include <QItemSelectionModel>

#include <algorithm>

namespace score
{
UndoListWidget::UndoListWidget(score::CommandStack& s)
    : m_stack{s}
{
  // Every row is one line of text: the view need not measure each of them.
  setUniformItemSizes(true);
  refresh(true);

  con(m_stack, &score::CommandStack::stackChanged, this,
      &score::UndoListWidget::on_stackChanged);
  connect(this, &QListWidget::currentRowChanged, &m_stack, &CommandStack::setIndex);
}

UndoListWidget::~UndoListWidget() = default;

// The list used to be emptied and filled again on every change of the stack:
// with n commands that is n rows to make and lay out per command, so a
// script that sets values in every frame (each one a command) got slower
// with every frame. Moving 32 lights per frame took 450 ms a frame after
// two seconds. Now nothing is done while the list is not on screen, and
// when it is, only the rows that can have changed are made again.
void UndoListWidget::on_stackChanged()
{
  if(!isVisible())
  {
    m_stale = true;
    return;
  }
  refresh(false);
}

void UndoListWidget::showEvent(QShowEvent* event)
{
  if(m_stale)
    refresh(true);
  QListWidget::showEvent(event);
}

void UndoListWidget::refresh(bool all)
{
  this->blockSignals(true);
  const int index = m_stack.currentIndex();
  // A change seen as it happens is an undo, a redo or a push: the commands
  // before both the index it had and the one it has are untouched (a push
  // adds after the index and drops what could be redone). Several changes
  // at once say nothing of the kind.
  // (Less one: the command at the top is made again too, should something
  // replace it in place.)
  int keep = (all || m_stale) ? 0 : std::min(m_shownIndex, index) - 1;
  keep = std::clamp(keep, 0, std::max(0, count() - 1));
  if(count() == 0)
    addItem("<Clean state>");
  while(count() > keep + 1)
    delete takeItem(count() - 1);
  for(int i = keep; i < m_stack.size(); i++)
    addItem(m_stack.command(i)->description());
  m_shownIndex = index;
  m_stale = false;

  this->setCurrentRow(index, QItemSelectionModel::SelectionFlag::ClearAndSelect);

  this->blockSignals(false);
}
}
