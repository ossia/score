#pragma once

#include <QListWidget>

#include <verdigris>

namespace score
{
class CommandStack;

class UndoListWidget final : public QListWidget
{
public:
  explicit UndoListWidget(score::CommandStack& s);
  ~UndoListWidget() override;

public:
  void on_stackChanged();

protected:
  void showEvent(QShowEvent* event) override;

private:
  void refresh(bool all);

  score::CommandStack& m_stack;
  // The stack's index when the list was last brought up to date: the
  // commands before it and before the current one are the same ones.
  int m_shownIndex{0};
  // The stack changed while the list was not on screen.
  bool m_stale{false};
};
}
