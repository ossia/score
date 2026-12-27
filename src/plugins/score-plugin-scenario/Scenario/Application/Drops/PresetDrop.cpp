#include "PresetDrop.hpp"

#include <Process/Process.hpp>
#include <Process/ProcessState.hpp>

#include <QApplication>
#include <QCursor>
#include <QMenu>

#include <utility>

namespace Scenario
{
std::function<std::optional<PresetDrop>(const PresetDropChoices&)> presetDropChooser;

static bool asksWhatToDrop()
{
  return qApp->keyboardModifiers() & Qt::ControlModifier;
}

template <typename T>
static std::optional<T> pickDrop(const std::vector<std::pair<T, QString>>& choices)
{
  if(choices.empty())
    return std::nullopt;
  QMenu menu;
  for(const auto& [choice, text] : choices)
    menu.addAction(text)->setData(int(choice));
  if(const auto act = menu.exec(QCursor::pos()))
    return T(act->data().toInt());
  return std::nullopt;
}

PresetDropChoices presetDropChoices(
    const std::vector<const Process::ProcessModel*>& processes, bool copy,
    bool withState)
{
  PresetDropChoices res;
  res.copy = copy;
  for(auto p : processes)
  {
    bool controls = false;
    p->forEachControl(
        [&](Process::ControlInlet&, const ossia::value&) { controls = true; });
    res.controls |= controls;
    if(withState && !res.controlsAndState && !Process::stateBeyondControls(*p).isEmpty())
      res.controlsAndState = true;
  }
  return res;
}

std::optional<PresetDrop> choosePresetDrop(
    const std::vector<const Process::ProcessModel*>& processes, bool copy)
{
  if(presetDropChooser)
    return presetDropChooser(presetDropChoices(processes, copy));

  if(!asksWhatToDrop())
  {
    const auto choices = presetDropChoices(processes, copy, false);
    if(choices.controls)
      return PresetDrop::Controls;
    if(choices.copy)
      return PresetDrop::Copy;
    if(presetDropChoices(processes, copy).controlsAndState)
      return PresetDrop::ControlsAndState;
    return std::nullopt;
  }

  const auto choices = presetDropChoices(processes, copy);
  std::vector<std::pair<PresetDrop, QString>> menu;
  if(choices.controls)
    menu.emplace_back(PresetDrop::Controls, QObject::tr("Cue of the controls"));
  if(choices.controlsAndState)
    menu.emplace_back(
        PresetDrop::ControlsAndState, QObject::tr("Cue of the controls and the state"));
  if(choices.copy)
    menu.emplace_back(PresetDrop::Copy, QObject::tr("Copy in a new box"));
  return pickDrop(menu);
}

std::optional<SameKindDrop>
chooseSameKindDrop(std::initializer_list<SameKindDrop> choices)
{
  if(choices.size() == 0)
    return std::nullopt;
  if(!asksWhatToDrop())
    return *choices.begin();

  std::vector<std::pair<SameKindDrop, QString>> menu;
  menu.reserve(choices.size());
  for(const auto choice : choices)
  {
    switch(choice)
    {
      case SameKindDrop::AddInside:
        menu.emplace_back(choice, QObject::tr("Add it inside"));
        break;
      case SameKindDrop::NewBox:
        menu.emplace_back(choice, QObject::tr("Add it in a new box"));
        break;
      case SameKindDrop::AddContent:
        menu.emplace_back(choice, QObject::tr("Add its content to this one"));
        break;
      case SameKindDrop::ReplaceContent:
        menu.emplace_back(choice, QObject::tr("Replace the content of this one"));
        break;
    }
  }
  return pickDrop(menu);
}
}
