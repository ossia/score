#pragma once
#include <Process/GenericProcessFactory.hpp>
#include <Process/ProcessFactory.hpp>
#include <Process/Script/ScriptEditor.hpp>
#include <Process/Script/MultiScriptEditor.hpp>

#include <Control/DefaultEffectItem.hpp>
#include <Effect/EffectFactory.hpp>
#include <JS/JSProcessMetadata.hpp>
#include <JS/JSProcessModel.hpp>

#include <Dataflow/HostLayer.hpp>

namespace JS
{
struct LanguageSpec
{
  static constexpr const char* language = "JS";
};

using ProcessFactory = Process::ProcessFactory_T<JS::ProcessModel>;
struct LayerFactory : Process::EffectLayerFactory_Base
{
  using Model_T = JS::ProcessModel;
  using ScriptView_T = Process::ProcessMultiScriptEditDialog<ProcessModel, ProcessModel::p_program>;

  UuidKey<Process::ProcessModel> concreteKey() const noexcept override
  {
    return Metadata<ConcreteKey_k, Model_T>::get();
  }

  QWidget* makeScriptUI(
      Process::ProcessModel& proc, const score::DocumentContext& ctx,
      QWidget* parent) const final override
  {
    try
    {
      return new ScriptView_T{safe_cast<Model_T&>(proc), ctx, parent};
    }
    catch(...)
    {
    }
    return nullptr;
  }


  bool hasExternalUI(
      const Process::ProcessModel& proc,
      const score::DocumentContext& ctx) const noexcept override
  {
    return ((Model_T&)proc).hasExternalUI();
  }

  QWidget* makeExternalUI(
      Process::ProcessModel& proc, const score::DocumentContext& ctx,
      QWidget* parent) const final override
  {
    try
    {
      return safe_cast<Model_T&>(proc).createWindowForUI(ctx, parent);
    }
    catch(...)
    {
    }
    return nullptr;
  }

  bool matches(const UuidKey<Process::ProcessModel>& p) const override
  {
    return p == Metadata<ConcreteKey_k, Model_T>::get();
  }

  // Shown alone, the process is what it hosts: its children as nodes. Its
  // script UI stays an external UI.
  bool fullViewIsTemporal(const Process::ProcessModel&) const noexcept override
  {
    return false;
  }
  Process::LayerView* makeFullView(
      const Process::ProcessModel&, const Process::Context&,
      QGraphicsItem* parent) const override
  {
    return new Dataflow::HostView{parent};
  }
  Process::LayerPresenter* makeFullViewPresenter(
      const Process::ProcessModel& proc, Process::LayerView* view,
      const Process::Context& ctx, QObject* parent) const override
  {
    return new Dataflow::HostPresenter{
        proc, static_cast<Dataflow::HostView*>(view), ctx, parent};
  }
};
}
