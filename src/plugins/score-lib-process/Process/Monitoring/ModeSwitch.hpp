#pragma once
#include <Process/Dataflow/ControlWidgets.hpp>
#include <Process/Dataflow/WidgetInlets.hpp>
#include <Process/LayerView.hpp>
#include <Process/Process.hpp>
#include <Process/ProcessContext.hpp>

#include <score/graphics/widgets/QGraphicsCombo.hpp>
#include <score/model/Skin.hpp>

#include <QFont>
#include <QPointF>

namespace Process
{
/**
 * The mode of a view, switched from the view itself: the combo box the
 * inspector shows for the control, the same look and the same edits, at the
 * top left of the view. A view too small to hold it next to what it draws
 * does not show it: the inspector still switches the mode.
 */
struct ModeSwitch
{
  //! Where views put it: right of the inlets of their top-left corner.
  static constexpr QPointF position{14., 1.};
  //! The views draw from 18 px down or lower
  static constexpr double height = 16.;
  //! A view lower than this keeps all of its height for what it draws
  static constexpr double min_view_height = 48.;

  //! Whether a view of that size has room for a switch that wide
  static constexpr bool fits(double view_w, double view_h, double switch_w) noexcept
  {
    return view_h >= min_view_height && view_w >= position.x() + switch_w + 2.;
  }

  //! The small text of the monitoring views.
  static const QFont& font()
  {
    static const QFont f = [] {
      QFont f = score::Skin::instance().SansFontSmall;
      f.setPixelSize(9);
      return f;
    }();
    return f;
  }

  //! The switch for `mode`, a combo box control, or null when it is not one.
  static score::QGraphicsCombo* make(
      const Process::ControlInlet* mode, const Process::Context& ctx,
      QGraphicsItem* parent, QObject* owner)
  {
    auto* c = qobject_cast<const Process::ComboBox*>(mode);
    if(!c || c->alternatives.size() < 2)
      return nullptr;
    auto& control = const_cast<Process::ComboBox&>(*c);
    auto* item = static_cast<score::QGraphicsCombo*>(
        WidgetFactory::ComboBox::make_item(control, control, ctx, parent, owner));
    item->setParentItem(parent);
    item->setPos(position);
    // Within the strip the views keep free above what they draw, in their
    // text, as wide as the longest mode
    item->setRect(QRectF{0., 0., 0., height});
    item->setFont(font());
    item->init();
    item->setZValue(50.);

    // Shown while the view has room for it
    if(auto* view = dynamic_cast<Process::LayerView*>(parent))
    {
      const auto place = [view, item] {
        item->setVisible(
            fits(view->width(), view->height(), item->boundingRect().width()));
      };
      QObject::connect(view, &Process::LayerView::sizeChanged, item, place);
      place();
    }
    return item;
  }

  //! The switch for the control named "Mode" of `p`, if it has one.
  static score::QGraphicsCombo* make(
      const Process::ProcessModel& p, const Process::Context& ctx, QGraphicsItem* parent,
      QObject* owner)
  {
    for(auto* inlet : p.inlets())
      if(auto* c = qobject_cast<Process::ComboBox*>(inlet))
        if(c->name() == QStringLiteral("Mode"))
          return make(c, ctx, parent, owner);
    return nullptr;
  }
};
}
