#pragma once
#include <Process/GenericProcessFactory.hpp>

#include <Gfx/Video/Presenter.hpp>
#include <Gfx/Video/Process.hpp>
#include <Gfx/Video/View.hpp>

namespace Gfx::Video
{
class LayerFactory final
    : public Process::LayerFactory_T<
          Gfx::Video::Model, Gfx::Video::Presenter, Gfx::Video::View>
{
  //! A strip of film
  void paintSchematic(
      QPainter& p, const Process::ProcessModel& proc, const QRectF& rect,
      const TimeVal& duration) const override;
};
}
