#pragma once
#include <score/model/Skin.hpp>
#include <State/Value.hpp>

#include <Process/Commands/SetControlValue.hpp>
#include <Process/Dataflow/ControlWidgetDomains.hpp>
#include <Process/Dataflow/Port.hpp>
#include <Process/Dataflow/TimeSignature.hpp>
#include <Process/Dataflow/WidgetInlets.hpp>
#include <Process/Drop/FileDrop.hpp>
#include <Process/Process.hpp>
#include <Process/ProcessMimeSerialization.hpp>
#include <Process/Script/ScriptEditor.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/document/DocumentContext.hpp>
#include <score/graphics/GraphicWidgets.hpp>
#include <score/graphics/GraphicsItem.hpp>
#include <score/graphics/GraphicsLayout.hpp>
#include <score/graphics/RectItem.hpp>
#include <score/graphics/TextItem.hpp>
#include <score/tools/File.hpp>
#include <score/tools/FilePath.hpp>
#include <score/tools/Unused.hpp>
#include <score/widgets/ComboBox.hpp>
#include <score/widgets/ControlWidgets.hpp>
#include <score/widgets/HelpInteraction.hpp>
#include <score/widgets/SignalUtils.hpp>
#include <score/widgets/SpinBoxes.hpp>

#include <ossia/detail/algorithms.hpp>
#include <ossia/network/domain/domain_functions.hpp>
#include <ossia/network/value/value_conversion.hpp>

#include <ossia-qt/invoke.hpp>

#include <halp/mappers.hpp>

#include <QSignalBlocker>
#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QFileDialog>
#include <QGraphicsItem>
#include <QGraphicsSceneDragDropEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMimeData>
#include <QPalette>
#include <QTextDocument>

#include <score_lib_process_export.h>

#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <utility>

#include <verdigris>
namespace Process
{

struct SCORE_LIB_PROCESS_EXPORT DefaultControlLayouts
{
  static Process::PortItemLayout knob() noexcept;
  static Process::PortItemLayout slider() noexcept;
  static Process::PortItemLayout bargraph() noexcept;
  static Process::PortItemLayout combo() noexcept;
  static Process::PortItemLayout list() noexcept;
  static Process::PortItemLayout lineedit() noexcept;
  static Process::PortItemLayout spinbox() noexcept;
  static Process::PortItemLayout toggle() noexcept;
  static Process::PortItemLayout pad() noexcept;
  static Process::PortItemLayout bang() noexcept;
  static Process::PortItemLayout button() noexcept;
  static Process::PortItemLayout chooser_toggle() noexcept;
};
}

namespace WidgetFactory
{
static_assert(std::numeric_limits<float>::is_iec559, "IEEE 754 required");
template <typename T>
using SetControlValue = typename std::conditional_t<
    std::is_base_of<Process::ControlInlet, T>::value, Process::SetControlValue,
    Process::SetControlOutletValue>;

inline QString valueText(const ossia::value& val)
{
  return QString::fromStdString(ossia::convert<std::string>(val));
}

//! The text of a value shown in a text item. A QTextDocument gives back the
//! line ends of the value as others: an edit is what makes its text differ from
//! the one shown, not from the value.
class ShownText
{
public:
  //! With every character as typed: QTextDocument::toPlainText() gives a
  //! non-breaking space as a space
  static QString textOf(const QTextDocument& doc)
  {
    auto text = doc.toRawText();
    text.replace(QChar::ParagraphSeparator, u'\n');
    text.replace(QChar::LineSeparator, u'\n');
    return text;
  }

  explicit ShownText(QTextDocument& doc)
      : m_doc{doc}
      , m_shown{textOf(doc)}
  {
  }

  void show(const ossia::value& val)
  {
    if(const auto str = valueText(val); str != textOf(m_doc))
    {
      m_showing = true;
      m_doc.setPlainText(str);
      m_showing = false;
    }
    m_shown = textOf(m_doc);
  }

  //! The text if it was edited since it was last shown or taken
  std::optional<std::string> takeEdit()
  {
    if(m_showing)
      return std::nullopt;
    auto text = textOf(m_doc);
    if(text == m_shown)
      return std::nullopt;
    m_shown = std::move(text);
    return m_shown.toStdString();
  }

private:
  QTextDocument& m_doc;
  QString m_shown;
  bool m_showing{};
};

//! A file chosen in a file control: the command its process asks for, else
//! a SetControlValue
template <typename T>
void submitFile(const score::DocumentContext& ctx, T& inlet, ossia::value v)
{
  if constexpr(std::is_base_of_v<Process::FileChooserBase, T>)
  {
    if(inlet.makeCommand)
    {
      if(auto* cmd = inlet.makeCommand(v))
        CommandDispatcher<>{ctx.commandStack}.submit(cmd);
      return;
    }
  }
  CommandDispatcher<>{ctx.commandStack}.submit<SetControlValue<T>>(inlet, std::move(v));
}

template <typename Normalizer, typename T>
using ConcreteNormalizer = std::conditional_t<
    std::is_base_of_v<Process::ControlInlet, T>
        || std::is_base_of_v<Process::ControlOutlet, T>,
    UpdatingNormalizer<Normalizer, T>, FixedNormalizer<Normalizer>>;

//! A slider whose text, box to type in and default value have the scale of the
//! control, as its position has.
template <typename Normalizer>
struct NormalizedSlider final : score::ValueDoubleSlider
{
  using score::ValueDoubleSlider::ValueDoubleSlider;

  double getMin() const noexcept { return this->min; }
  double getMax() const noexcept { return this->max; }

  double map(double v) const override { return Normalizer::from01(*this, v); }
  double unmap(double v) const override { return Normalizer::to01(*this, v); }
};

template <typename ControlUI, typename Normalizer, bool Control>
struct FloatControl
{
  static Process::PortItemLayout layout() noexcept
  {
    using namespace Process;
    if constexpr(
        std::is_base_of_v<score::QGraphicsKnob, ControlUI>
        || std::is_base_of_v<score::QGraphicsLogKnob, ControlUI>)
    {
      return DefaultControlLayouts::knob();
    }
    else
    {
      if constexpr(Control) // Inlet
        return DefaultControlLayouts::slider();
      else
        return DefaultControlLayouts::bargraph();
    }
  }

  template <typename T>
  static auto make_widget(
      T& inlet, const score::DocumentContext& ctx, QWidget* parent, QObject* context)
  {
    ConcreteNormalizer<Normalizer, T> norm{inlet};

    auto sl = new NormalizedSlider<Normalizer>{parent};
    sl->setOrientation(Qt::Horizontal);
    sl->setContentsMargins(0, 0, 0, 0);
    initWidgetProperties(inlet, *sl);
    bindFloatDomain(inlet, inlet, *sl);
    sl->setValue(norm.to01(ossia::convert<double>(inlet.value())));

    if constexpr(Control)
    {
      QObject::connect(
          sl, &score::DoubleSlider::sliderMoved, context,
          [sl, norm, &inlet, &ctx](double v) {
        sl->moving = true;
        ctx.dispatcher.submit<SetControlValue<T>>(inlet, norm.from01(sl->value()));
          });
      QObject::connect(
          sl, &score::DoubleSlider::sliderReleased, context, [sl, &ctx] {
        ctx.dispatcher.commit();
        sl->moving = false;
      });
    }

    QObject::connect(&inlet, &T::valueChanged, sl, [sl, norm](const ossia::value& val) {
      if constexpr(Control)
      {
        if(!sl->moving)
          sl->setValue(norm.to01(ossia::convert<double>(val)));
      }
      else
      {
        sl->setValue(norm.to01(ossia::convert<double>(val)));
      }
    });

    return sl;
  }

  template <typename T, typename Control_T>
  static auto make_item(
      const T& slider, Control_T& inlet, const score::DocumentContext& ctx,
      QGraphicsItem* parent, QObject* context)
  {
    ConcreteNormalizer<Normalizer, T> norm{slider};

    auto sl = new ControlUI{nullptr};
    initWidgetProperties(inlet, *sl);
    bindFloatDomain(slider, inlet, *sl);
    sl->setValue(norm.to01(ossia::convert<double>(inlet.value())));

    if constexpr(Control)
    {
      QObject::connect(sl, &ControlUI::sliderMoved, context, [sl, norm, &inlet, &ctx] {
        sl->moving = true;
        ctx.dispatcher.submit<SetControlValue<Control_T>>(
            inlet, norm.from01(sl->value()));
      });
      QObject::connect(
          sl, &ControlUI::sliderReleased, context, [sl, &ctx] {
            ctx.dispatcher.commit();
            sl->moving = false;
          });
    }

    QObject::connect(
        &inlet, &Control_T::valueChanged, sl, [sl, norm](const ossia::value& val) {
          if constexpr(Control)
          {
            if(!sl->moving)
              sl->setValue(norm.to01(ossia::convert<double>(val)));
          }
          else
          {
            sl->setValue(norm.to01(ossia::convert<double>(val)));
          }
        });
    QObject::connect(
        &inlet, &Control_T::executionValueChanged, sl,
        [sl, norm](const ossia::value& val) {
      sl->setExecutionValue(norm.to01(ossia::convert<double>(val)));
        });
    QObject::connect(&inlet, &Control_T::executionReset, sl, &ControlUI::resetExecution);

    return sl;
  }
};

using FloatSlider = FloatControl<score::QGraphicsSlider, LinearNormalizer, true>;
using LogFloatSlider = FloatControl<score::QGraphicsLogSlider, LogNormalizer, true>;
using FloatKnob = FloatControl<score::QGraphicsKnob, LinearNormalizer, true>;
using LogFloatKnob = FloatControl<score::QGraphicsLogKnob, LogNormalizer, true>;
using FloatDisplay = FloatControl<score::QGraphicsSlider, LinearNormalizer, false>;
using LogFloatDisplay = FloatControl<score::QGraphicsLogSlider, LogNormalizer, false>;

struct IntSlider
{
  static Process::PortItemLayout layout() noexcept
  {
    return Process::DefaultControlLayouts::slider();
  }

  template <typename T>
  static auto make_widget(
      T& inlet, const score::DocumentContext& ctx, QWidget* parent, QObject* context)
  {
    auto sl = new score::ValueSlider{parent};
    sl->setOrientation(Qt::Horizontal);
    initWidgetProperties(inlet, *sl);
    bindIntDomain(inlet, inlet, *sl);
    sl->setValue(ossia::convert<int>(inlet.value()));
    sl->setContentsMargins(0, 0, 0, 0);

    QObject::connect(
        sl, &score::IntSlider::sliderMoved, context, [sl, &inlet, &ctx](int p) {
          sl->moving = true;
          ctx.dispatcher.submit<SetControlValue<T>>(inlet, p);
        });
    QObject::connect(sl, &score::IntSlider::sliderReleased, context, [sl, &ctx] {
      ctx.dispatcher.commit();
      sl->moving = false;
    });

    QObject::connect(&inlet, &T::valueChanged, sl, [sl](const ossia::value& val) {
      if(!sl->moving)
        sl->setValue(ossia::convert<int>(val));
    });

    return sl;
  }

  template <typename T, typename Control_T>
  static QGraphicsItem* make_item(
      const T& slider, Control_T& inlet, const score::DocumentContext& ctx,
      QGraphicsItem* parent, QObject* context)
  {
    auto sl = new score::QGraphicsIntSlider{nullptr};
    initWidgetProperties(inlet, *sl);
    bindIntDomain(slider, inlet, *sl);
    sl->setValue(ossia::convert<int>(inlet.value()));

    QObject::connect(
        sl, &score::QGraphicsIntSlider::sliderMoved, context, [=, &inlet, &ctx] {
          sl->moving = true;
          ctx.dispatcher.submit<SetControlValue<Control_T>>(inlet, sl->value());
        });
    QObject::connect(
        sl, &score::QGraphicsIntSlider::sliderReleased, context, [&ctx, sl]() {
          ctx.dispatcher.commit();
          sl->moving = false;
        });

    QObject::connect(&inlet, &Control_T::valueChanged, sl, [=](const ossia::value& val) {
      if(!sl->moving)
        sl->setValue(ossia::convert<int>(val));
    });
    QObject::connect(
        &inlet, &Control_T::executionValueChanged, sl, [=](const ossia::value& val) {
          sl->setExecutionValue(ossia::convert<int>(val));
        });
    QObject::connect(
        &inlet, &Control_T::executionReset, sl,
        &score::QGraphicsIntSlider::resetExecution);

    return sl;
  }
};

//! Shared inspector editor for the (start, end) controls. The graphics view has
//! score::QGraphicsRangeSlider; this is its QWidget counterpart.
template <typename T>
static auto make_range_widget(
    T& inlet, const score::DocumentContext& ctx, QWidget* parent, QObject* context,
    bool integral)
{
  auto sl = new score::RangeWidget{integral, parent};
  if(integral)
    bindIntDomain(inlet, inlet, *sl);
  else
    bindFloatDomain(inlet, inlet, *sl);
  sl->setValue(ossia::convert<ossia::vec2f>(inlet.value()));
  sl->setContentsMargins(0, 0, 0, 0);

  QObject::connect(sl, &score::RangeWidget::sliderMoved, context, [sl, &inlet, &ctx] {
    ctx.dispatcher.submit<SetControlValue<T>>(inlet, sl->value());
  });
  QObject::connect(sl, &score::RangeWidget::sliderReleased, context, [&ctx] {
    ctx.dispatcher.commit();
  });

  QObject::connect(&inlet, &T::valueChanged, sl, [sl](const ossia::value& val) {
    if(!sl->moving)
      sl->setValue(ossia::convert<ossia::vec2f>(val));
  });

  return sl;
}

struct IntRangeSlider
{
  static Process::PortItemLayout layout() noexcept
  {
    return Process::DefaultControlLayouts::slider();
  }

  template <typename T>
  static auto make_widget(
      T& inlet, const score::DocumentContext& ctx, QWidget* parent, QObject* context)
  {
    return make_range_widget(inlet, ctx, parent, context, /* integral */ true);
  }

  template <typename T, typename Control_T>
  static QGraphicsItem* make_item(
      const T& slider, Control_T& inlet, const score::DocumentContext& ctx,
      QGraphicsItem* parent, QObject* context)
  {
    auto sl = new score::QGraphicsRangeSlider{parent};
    initWidgetProperties(inlet, *sl);
    bindIntDomain(slider, inlet, *sl);
    sl->setValue(ossia::convert<ossia::vec2f>(inlet.value()));

    QObject::connect(
        sl, &score::QGraphicsRangeSlider::sliderMoved, context, [=, &inlet, &ctx] {
          sl->moving = true;
          ctx.dispatcher.submit<SetControlValue<Control_T>>(inlet, sl->value());
        });
    QObject::connect(
        sl, &score::QGraphicsRangeSlider::sliderReleased, context, [&ctx, sl]() {
          ctx.dispatcher.commit();
          sl->moving = false;
        });

    QObject::connect(&inlet, &Control_T::valueChanged, sl, [=](const ossia::value& val) {
      if(!sl->moving)
        sl->setValue(ossia::convert<ossia::vec2f>(val));
    });
    QObject::connect(
        &inlet, &Control_T::executionValueChanged, sl, [=](const ossia::value& val) {
          // TODO
          // sl->setExecutionValue(ossia::convert<ossia::vec2f>(val));
        });
    QObject::connect(
        &inlet, &Control_T::executionReset, sl,
        &score::QGraphicsRangeSlider::resetExecution);

    return sl;
  }
};
struct FloatRangeSlider
{
  static Process::PortItemLayout layout() noexcept
  {
    return Process::DefaultControlLayouts::slider();
  }

  template <typename T>
  static auto make_widget(
      T& inlet, const score::DocumentContext& ctx, QWidget* parent, QObject* context)
  {
    return make_range_widget(inlet, ctx, parent, context, /* integral */ false);
  }

  template <typename T, typename Control_T>
  static QGraphicsItem* make_item(
      const T& slider, Control_T& inlet, const score::DocumentContext& ctx,
      QGraphicsItem* parent, QObject* context)
  {
    auto sl = new score::QGraphicsRangeSlider{parent};
    initWidgetProperties(inlet, *sl);
    bindFloatDomain(slider, inlet, *sl);
    sl->setValue(ossia::convert<ossia::vec2f>(inlet.value()));

    QObject::connect(
        sl, &score::QGraphicsRangeSlider::sliderMoved, context, [=, &inlet, &ctx] {
          sl->moving = true;
          ctx.dispatcher.submit<SetControlValue<Control_T>>(inlet, sl->value());
        });
    QObject::connect(
        sl, &score::QGraphicsRangeSlider::sliderReleased, context, [&ctx, sl]() {
          ctx.dispatcher.commit();
          sl->moving = false;
        });

    QObject::connect(&inlet, &Control_T::valueChanged, sl, [=](const ossia::value& val) {
      if(!sl->moving)
        sl->setValue(ossia::convert<ossia::vec2f>(val));
    });
    QObject::connect(
        &inlet, &Control_T::executionValueChanged, sl, [=](const ossia::value& val) {
          // TODO
          // sl->setExecutionValue(ossia::convert<ossia::vec2f>(val));
        });
    QObject::connect(
        &inlet, &Control_T::executionReset, sl,
        &score::QGraphicsRangeSlider::resetExecution);

    return sl;
  }
};
struct IntRangeSpinBox
{
  static Process::PortItemLayout layout() noexcept
  {
    return Process::DefaultControlLayouts::pad();
  }

  template <typename T>
  static auto make_widget(
      T& inlet, const score::DocumentContext& ctx, QWidget* parent, QObject* context)
  {
    return make_range_widget(inlet, ctx, parent, context, /* integral */ true);
  }

  template <typename T, typename Control_T>
  static QGraphicsItem* make_item(
      const T& slider, Control_T& inlet, const score::DocumentContext& ctx,
      QGraphicsItem* parent, QObject* context)
  {
    auto sl = new score::QGraphicsIntXYSpinboxChooser{true, nullptr};
    initWidgetProperties(inlet, *sl);
    bindVec2Domain(slider, inlet, *sl);
    sl->setValue(ossia::convert<ossia::vec2f>(inlet.value()));

    QObject::connect(
        sl, &score::QGraphicsIntXYSpinboxChooser::sliderMoved, context,
        [=, &inlet, &ctx] {
      sl->moving = true;
      auto [x, y] = sl->value();
      ctx.dispatcher.submit<SetControlValue<Control_T>>(inlet, ossia::make_vec(x, y));
    });
    QObject::connect(
        sl, &score::QGraphicsIntXYSpinboxChooser::sliderReleased, context, [&ctx, sl]() {
          ctx.dispatcher.commit();
          sl->moving = false;
        });

    QObject::connect(&inlet, &Control_T::valueChanged, sl, [=](const ossia::value& val) {
      if(!sl->moving)
        sl->setValue(ossia::convert<ossia::vec2f>(val));
    });

    return sl;
  }
};

struct FloatRangeSpinBox
{
  static Process::PortItemLayout layout() noexcept
  {
    return Process::DefaultControlLayouts::pad();
  }

  template <typename T>
  static auto make_widget(
      T& inlet, const score::DocumentContext& ctx, QWidget* parent, QObject* context)
  {
    return make_range_widget(inlet, ctx, parent, context, /* integral */ false);
  }

  template <typename T, typename Control_T>
  static QGraphicsItem* make_item(
      const T& slider, Control_T& inlet, const score::DocumentContext& ctx,
      QGraphicsItem* parent, QObject* context)
  {
    auto sl = new score::QGraphicsXYSpinboxChooser{true, nullptr};
    initWidgetProperties(inlet, *sl);
    bindVec2Domain(slider, inlet, *sl);
    sl->setValue(
        LinearNormalizer::to01(*sl, ossia::convert<ossia::vec2f>(inlet.value())));

    QObject::connect(
        sl, &score::QGraphicsXYSpinboxChooser::sliderMoved, context, [=, &inlet, &ctx] {
          sl->moving = true;
          ctx.dispatcher.submit<SetControlValue<Control_T>>(
              inlet, LinearNormalizer::from01(*sl, sl->value()));
        });
    QObject::connect(
        sl, &score::QGraphicsXYSpinboxChooser::sliderReleased, context, [&ctx, sl]() {
          ctx.dispatcher.commit();
          sl->moving = false;
        });

    QObject::connect(&inlet, &Control_T::valueChanged, sl, [=](const ossia::value& val) {
      if(!sl->moving)
        sl->setValue(LinearNormalizer::to01(*sl, ossia::convert<ossia::vec2f>(val)));
    });

    return sl;
  }
};

struct IntSpinBox
{
  static Process::PortItemLayout layout() noexcept
  {
    return Process::DefaultControlLayouts::spinbox();
  }

  template <typename T>
  static auto make_widget(
      T& inlet, const score::DocumentContext& ctx, QWidget* parent, QObject* context)
  {
    auto sl = new QSpinBox{parent};
    initWidgetProperties(inlet, *sl);
    bindIntDomain(inlet, inlet, *sl);
    sl->setValue(ossia::convert<int>(inlet.value()));
    sl->setContentsMargins(0, 0, 0, 0);

    QObject::connect(
        sl, SignalUtils::QSpinBox_valueChanged_int(), context, [&inlet, &ctx](int val) {
      CommandDispatcher<>{ctx.commandStack}.submit<SetControlValue<T>>(inlet, val);
    });

    // Showing the value is not editing it: no command from the spin box
    QObject::connect(&inlet, &T::valueChanged, sl, [sl](const ossia::value& val) {
      QSignalBlocker block{sl};
      sl->setValue(ossia::convert<int>(val));
    });

    return sl;
  }

  template <typename T, typename Control_T>
  static QGraphicsItem* make_item(
      const T& slider, Control_T& inlet, const score::DocumentContext& ctx,
      QGraphicsItem* parent, QObject* context)
  {
    auto sl = new score::QGraphicsIntSpinbox{nullptr};
    initWidgetProperties(inlet, *sl);
    bindIntDomain(slider, inlet, *sl);
    sl->setValue(ossia::convert<int>(inlet.value()));

    QObject::connect(
        sl, &score::QGraphicsIntSpinbox::sliderMoved, context, [=, &inlet, &ctx] {
          sl->moving = true;
          ctx.dispatcher.submit<SetControlValue<Control_T>>(inlet, sl->value());
        });
    QObject::connect(
        sl, &score::QGraphicsIntSpinbox::sliderReleased, context, [&ctx, sl]() {
          ctx.dispatcher.commit();
          sl->moving = false;
        });

    QObject::connect(&inlet, &Control_T::valueChanged, sl, [=](const ossia::value& val) {
      if(!sl->moving)
        sl->setValue(ossia::convert<int>(val));
    });

    QObject::connect(
        &inlet, &Control_T::executionValueChanged, sl, [=](const ossia::value& val) {
          if(!sl->moving)
            sl->setExecutionValue(ossia::convert<int>(val));
        });
    QObject::connect(
        &inlet, &Control_T::executionReset, sl,
        &score::QGraphicsIntSpinbox::resetExecution);

    return sl;
  }
};

struct FloatSpinBox
{
  static Process::PortItemLayout layout() noexcept
  {
    return Process::DefaultControlLayouts::spinbox();
  }

  template <typename T>
  static auto make_widget(
      T& inlet, const score::DocumentContext& ctx, QWidget* parent, QObject* context)
  {
    auto sl = new QDoubleSpinBox{parent};
    initWidgetProperties(inlet, *sl);
    bindFloatDomain(inlet, inlet, *sl);
    sl->setValue(ossia::convert<float>(inlet.value()));
    sl->setContentsMargins(0, 0, 0, 0);

    QObject::connect(
        sl, SignalUtils::QDoubleSpinBox_valueChanged_double(), context,
        [sl, &inlet, &ctx](double val) {
      // Return sends the value shown, edited or not
      if(score::showsOtherThan(*sl, ossia::convert<float>(inlet.value())))
        CommandDispatcher<>{ctx.commandStack}.submit<SetControlValue<T>>(inlet, val);
    });

    // Showing the value is not editing it: no command from the spin box
    QObject::connect(&inlet, &T::valueChanged, sl, [sl](const ossia::value& val) {
      QSignalBlocker block{sl};
      sl->setValue(ossia::convert<float>(val));
    });

    return sl;
  }

  template <typename T, typename Control_T>
  static QGraphicsItem* make_item(
      const T& slider, Control_T& inlet, const score::DocumentContext& ctx,
      QGraphicsItem* parent, QObject* context)
  {
    ConcreteNormalizer<LinearNormalizer, T> norm{slider};

    auto sl = new score::QGraphicsSpinbox{nullptr};
    initWidgetProperties(inlet, *sl);
    bindFloatDomain(slider, inlet, *sl);
    sl->setValue(norm.to01(ossia::convert<float>(inlet.value())));

    QObject::connect(
        sl, &score::QGraphicsSpinbox::sliderMoved, context,
        [=, &inlet, &ctx] {
      sl->moving = true;
      ctx.dispatcher.submit<SetControlValue<Control_T>>(inlet, norm.from01(sl->value()));
        });
    QObject::connect(
        sl, &score::QGraphicsSpinbox::sliderReleased, context, [&ctx, sl]() {
          ctx.dispatcher.commit();
          sl->moving = false;
        });

    QObject::connect(&inlet, &Control_T::valueChanged, sl, [=](const ossia::value& val) {
      if(!sl->moving)
        sl->setValue(norm.to01(ossia::convert<float>(val)));
    });

    QObject::connect(
        &inlet, &Control_T::executionValueChanged, sl, [=](const ossia::value& val) {
          if(!sl->moving)
            sl->setExecutionValue(norm.to01(ossia::convert<float>(val)));
        });
    QObject::connect(
        &inlet, &Control_T::executionReset, sl,
        &score::QGraphicsSpinbox::resetExecution);

    return sl;
  }
};

//! Normalizer: how the knob's travel maps to seconds in free mode.
template <typename Normalizer>
struct TimeChooserT
{
  static Process::PortItemLayout layout() noexcept
  {
    using namespace Process;
    return DefaultControlLayouts::knob();
  }

  template <typename T>
  static auto make_widget(
      T& inlet, const score::DocumentContext& ctx, QWidget* parent, QObject* context)
  {
    // FIXME
    return nullptr;
  }

  template <typename T>
  static ossia::vec2f mapTimeFromUI(T& normalizer, ossia::vec2f in)
  {
    if(in[1] < 0.0001f)
    {
      in[0] = normalizer.from01(in[0]);
    }
    return in;
  }
  template <typename T>
  static ossia::vec2f mapTimeToUI(T& normalizer, ossia::vec2f in)
  {
    if(in[1] < 0.0001f)
    {
      in[0] = normalizer.to01(in[0]);
    }
    return in;
  }

  template <typename T, typename Control_T>
  static auto make_item(
      const T& slider, Control_T& inlet, const score::DocumentContext& ctx,
      QGraphicsItem* parent, QObject* context)
  {
    auto sl = new score::QGraphicsTimeChooser{nullptr};
    initWidgetProperties(inlet, *sl);
    bindFloatDomain(slider, inlet, *sl);

    ConcreteNormalizer<Normalizer, T> norm{slider};
    sl->positionToSeconds = [norm](double p) { return norm.from01(p); };
    sl->secondsToPosition = [norm](double s) { return norm.to01(s); };
    if constexpr(requires { inlet.offersBarSync; })
    {
      sl->offersBarSync = inlet.offersBarSync;
      sl->barSyncDefault = inlet.barSyncDefault;
    }

    sl->setValue(mapTimeToUI(norm, ossia::convert<ossia::vec2f>(inlet.value())));

    QObject::connect(
        sl, &score::QGraphicsTimeChooser::sliderMoved, context,
        [norm, sl, &inlet, &ctx] {
      sl->moving = true;
      ctx.dispatcher.submit<SetControlValue<Control_T>>(
          inlet, mapTimeFromUI(norm, ossia::convert<ossia::vec2f>(sl->value())));
    });
    QObject::connect(
        sl, &score::QGraphicsTimeChooser::sliderReleased, context, [sl, &ctx] {
      ctx.dispatcher.commit();
      sl->moving = false;
    });

    QObject::connect(
        &inlet, &Control_T::valueChanged, sl, [norm, sl](const ossia::value& val) {
      if(!sl->moving)
      {
        sl->setValue(mapTimeToUI(norm, ossia::convert<ossia::vec2f>(val)));
      }
    });
    QObject::connect(
        &inlet, &Control_T::executionValueChanged, sl,
        [norm, sl](const ossia::value& val) {
      // A scalar feedback is in seconds: converting it to vec2f would fill the
      // sync flag with it.
      if(auto* vec = val.target<ossia::vec2f>())
        sl->setExecutionValue(mapTimeToUI(norm, *vec));
      else
        sl->setExecutionValue(
            ossia::vec2f{float(norm.to01(ossia::convert<float>(val))), 0.f});
    });
    QObject::connect(
        &inlet, &Control_T::executionReset, sl,
        &score::QGraphicsTimeChooser::resetExecution);

    return sl;
  }
};

//! Every time chooser: short times get most of the knob's travel.
using TimeChooser = TimeChooserT<MappedNormalizer<halp::time_chooser_mapper>>;

//! The value goes to the model as is, {value, unit}: free times are in
//! seconds, the widget does its own taper.
struct GridChooser
{
  static Process::PortItemLayout layout() noexcept
  {
    using namespace Process;
    return DefaultControlLayouts::knob();
  }

  template <typename T>
  static auto make_widget(
      T& inlet, const score::DocumentContext& ctx, QWidget* parent, QObject* context)
  {
    return nullptr;
  }

  //! Any value a port can hold, as the widget's {value, unit}
  static ossia::vec2f toGrid(const ossia::value& v)
  {
    switch(v.get_type())
    {
      case ossia::val_type::FLOAT:
      case ossia::val_type::INT:
      case ossia::val_type::BOOL:
        return {ossia::convert<float>(v), 0.f};
      case ossia::val_type::VEC3F: {
        auto& v3 = *v.target<ossia::vec3f>();
        return {v3[0], v3[1]};
      }
      default:
        return ossia::convert<ossia::vec2f>(v);
    }
  }

  template <typename T, typename Control_T>
  static auto make_item(
      const T& slider, Control_T& inlet, const score::DocumentContext& ctx,
      QGraphicsItem* parent, QObject* context)
  {
    auto sl = new score::QGraphicsGridChooser{nullptr};
    initWidgetProperties(inlet, *sl);
    sl->setUnits(slider.units);
    sl->setMaxBars(slider.maxBars);
    sl->setMaxSeconds(slider.maxSeconds);
    sl->setPeriodName(slider.periodName);
    sl->init = toGrid(slider.init());
    sl->setValue(toGrid(inlet.value()));

    QObject::connect(
        sl, &score::QGraphicsGridChooser::sliderMoved, context, [sl, &inlet, &ctx] {
      sl->moving = true;
      ctx.dispatcher.submit<SetControlValue<Control_T>>(inlet, sl->value());
    });
    QObject::connect(
        sl, &score::QGraphicsGridChooser::sliderReleased, context, [sl, &ctx] {
      ctx.dispatcher.commit();
      sl->moving = false;
    });

    QObject::connect(
        &inlet, &Control_T::valueChanged, sl, [sl](const ossia::value& val) {
      if(!sl->moving)
        sl->setValue(toGrid(val));
    });
    QObject::connect(
        &inlet, &Control_T::executionValueChanged, sl,
        [sl](const ossia::value& val) { sl->setExecutionValue(toGrid(val)); });
    QObject::connect(
        &inlet, &Control_T::executionReset, sl,
        &score::QGraphicsGridChooser::resetExecution);

    return sl;
  }
};

struct Toggle
{
  static Process::PortItemLayout layout() noexcept
  {
    return Process::DefaultControlLayouts::toggle();
  }

  template <typename T>
  static auto make_widget(
      T& inlet, const score::DocumentContext& ctx, QWidget* parent, QObject* context)
  {
    auto sl = new QCheckBox{parent};
    sl->setChecked(ossia::convert<bool>(inlet.value()));
    QObject::connect(sl, &QCheckBox::toggled, context, [&inlet, &ctx](bool val) {
      CommandDispatcher<>{ctx.commandStack}.submit<SetControlValue<T>>(inlet, val);
    });

    // Showing the value is not editing it: no command from the check box
    QObject::connect(&inlet, &T::valueChanged, sl, [sl](const ossia::value& val) {
      QSignalBlocker block{sl};
      sl->setChecked(ossia::convert<bool>(val));
    });

    return sl;
  }

  template <typename T, typename Control_T>
  static QGraphicsItem* make_item(
      const T& toggle, Control_T& inlet, const score::DocumentContext& ctx,
      QGraphicsItem* parent, QObject* context)
  {
    auto cb = new score::QGraphicsCheckBox{nullptr};
    initWidgetProperties(inlet, *cb);
    cb->setState(ossia::convert<bool>(inlet.value()));

    QObject::connect(
        cb, &score::QGraphicsCheckBox::toggled, context,
        [=, &inlet, &ctx](bool toggled) {
      // Back from what is played to what the document has: no edit
      if(ossia::convert<bool>(inlet.value()) == toggled)
      {
        inlet.valueChanged(inlet.value());
        return;
      }
      ctx.dispatcher.submit<SetControlValue<Control_T>>(inlet, toggled);
      ctx.dispatcher.commit();
        });

    QObject::connect(
        &inlet, &Control_T::valueChanged, cb,
        [cb](const ossia::value& val) { cb->setState(ossia::convert<bool>(val)); });
    QObject::connect(
        &inlet, &Control_T::executionValueChanged, cb,
        [cb](const ossia::value& val) { cb->setState(ossia::convert<bool>(val)); });
    QObject::connect(&inlet, &Control_T::executionReset, cb, [cb, &inlet] {
      cb->setState(ossia::convert<bool>(inlet.value()));
    });

    return cb;
  }
};

struct ImpulseButton
{
  static Process::PortItemLayout layout() noexcept
  {
    return Process::DefaultControlLayouts::bang();
  }

  template <typename T>
  static auto make_widget(
      T& inlet, const score::DocumentContext& ctx, QWidget* parent, QObject* context)
  {
    auto sl = new QPushButton{parent};
    const auto& name = inlet.visualName();
    sl->setText(name.isEmpty() ? QObject::tr("Bang") : name);
    sl->setContentsMargins(0, 0, 0, 0);

    auto& cinlet = const_cast<T&>(inlet);
    QObject::connect(sl, &QPushButton::pressed, context, [&cinlet] {
      cinlet.valueChanged(ossia::impulse{});
    });

    return sl;
  }

  template <typename T, typename Control_T>
  static QGraphicsItem* make_item(
      const T& slider, Control_T& inlet, const score::DocumentContext& ctx,
      QGraphicsItem* parent, QObject* context)
  {
    auto toggle = new score::QGraphicsButton{nullptr};
    initWidgetProperties(inlet, *toggle);

    QObject::connect(
        toggle, &score::QGraphicsButton::pressed, context, [=, &inlet](bool pressed) {
          if(pressed)
          {
            inlet.valueChanged(ossia::impulse{});
          }
        });

    return toggle;
  }
};

struct Button
{
  static Process::PortItemLayout layout() noexcept
  {
    return Process::DefaultControlLayouts::bang();
  }

  template <typename T>
  static auto make_widget(
      T& inlet, const score::DocumentContext& ctx, QWidget* parent, QObject* context)
  {
    auto sl = new QPushButton{parent};
    const auto& name = inlet.visualName();
    sl->setText(name.isEmpty() ? QObject::tr("Bang") : name);
    sl->setContentsMargins(0, 0, 0, 0);

    // TODO should we not make a command here
    auto& cinlet = const_cast<T&>(inlet);
    QObject::connect(
        sl, &QPushButton::pressed, context, [&cinlet] { cinlet.setValue(true); });
    QObject::connect(
        sl, &QPushButton::released, context, [&cinlet] { cinlet.setValue(false); });

    return sl;
  }

  template <typename T, typename Control_T>
  static QGraphicsItem* make_item(
      const T& slider, Control_T& inlet, const score::DocumentContext& ctx,
      QGraphicsItem* parent, QObject* context)
  {
    auto toggle = new score::QGraphicsButton{nullptr};
    initWidgetProperties(inlet, *toggle);

    // Momentary: the press and its release are two edges of a single gesture,
    // not two edits of the score.
    QObject::connect(
        toggle, &score::QGraphicsButton::pressed, context,
        [&inlet](bool pressed) { inlet.setValue(pressed); });

    return toggle;
  }
};

struct ChooserToggle
{
  static Process::PortItemLayout layout() noexcept
  {
    return Process::DefaultControlLayouts::chooser_toggle();
  }

  template <typename T>
  static constexpr auto getAlternatives(const T& t) -> decltype(auto)
  {
    if constexpr(std::is_member_function_pointer_v<decltype(&T::alternatives)>)
    {
      return t.alternatives();
    }
    else
    {
      return t.alternatives;
    }
  }

  template <typename T>
  static auto make_widget(
      T& inlet, const score::DocumentContext& ctx, QWidget* parent, QObject* context)
  {

    const auto& alts = getAlternatives(inlet);
    SCORE_ASSERT(alts.size() == 2);
    auto toggleBtn = new score::ToggleButton{alts, parent};
    toggleBtn->setCheckable(true);
    bool b = ossia::convert<bool>(inlet.value());
    if(b && !toggleBtn->isChecked())
      toggleBtn->toggle();
    else if(!b && toggleBtn->isChecked())
      toggleBtn->toggle();

    // Showing the value is not editing it: the button also toggles for a
    // value set elsewhere, and shows its label for it, without a command
    QObject::connect(
        toggleBtn, &score::ToggleButton::toggled, context, [&inlet, &ctx](bool val) {
      if(ossia::convert<bool>(inlet.value()) == val)
        return;
      CommandDispatcher<>{ctx.commandStack}.submit<SetControlValue<T>>(inlet, val);
    });

    QObject::connect(
        &inlet, &T::valueChanged, toggleBtn, [toggleBtn](const ossia::value& val) {
      bool b = ossia::convert<bool>(val);
      if(b && !toggleBtn->isChecked())
        toggleBtn->toggle();
      else if(!b && toggleBtn->isChecked())
        toggleBtn->toggle();
    });

    return toggleBtn;
  }

  template <typename T, typename Control_T>
  static QGraphicsItem* make_item(
      const T& control, Control_T& inlet, const score::DocumentContext& ctx,
      QGraphicsItem* parent, QObject* context)
  {
    const auto& alts = getAlternatives(control);
    SCORE_ASSERT(alts.size() == 2);
    auto toggle = new score::QGraphicsToggle{alts[0], alts[1], nullptr};
    initWidgetProperties(inlet, *toggle);
    toggle->setState(ossia::convert<bool>(inlet.value()));

    QObject::connect(
        toggle, &score::QGraphicsToggle::toggled, context,
        [=, &inlet, &ctx](bool toggled) {
      ctx.dispatcher.submit<SetControlValue<Control_T>>(inlet, toggled);
      ctx.dispatcher.commit();
        });

    QObject::connect(
        &inlet, &Control_T::valueChanged, toggle, [toggle](const ossia::value& val) {
          toggle->setState(ossia::convert<bool>(val));
        });

    return toggle;
  }
};

struct LineEdit
{
  static Process::PortItemLayout layout() noexcept
  {
    return Process::DefaultControlLayouts::lineedit();
  }

  template <typename T>
  static auto make_widget(
      T& inlet, const score::DocumentContext& ctx, QWidget* parent, QObject* context)
  {
    auto sl = new QLineEdit{parent};
    sl->setMaxLength(std::numeric_limits<int>::max());
    sl->setText(valueText(inlet.value()));
    sl->setContentsMargins(0, 0, 0, 0);
    sl->setMinimumWidth(70);
    // Also emitted when the field loses the focus unchanged
    QObject::connect(sl, &QLineEdit::editingFinished, context, [sl, &inlet, &ctx]() {
      if(sl->text() != valueText(inlet.value()))
        CommandDispatcher<>{ctx.commandStack}.submit<SetControlValue<T>>(
            inlet, sl->text().toStdString());
    });

    QObject::connect(&inlet, &T::valueChanged, sl, [sl](const ossia::value& val) {
      sl->setText(QString::fromStdString(ossia::convert<std::string>(val)));
    });

    return sl;
  }

  template <typename T, typename Control_T>
  static score::QGraphicsLineEdit* make_item(
      const T& slider, Control_T& inlet, const score::DocumentContext& ctx,
      QGraphicsItem* parent, QObject* context)
  {
    auto sl = new score::QGraphicsLineEdit{parent};
    initWidgetProperties(inlet, *sl);
    sl->setTextWidth(180.);
    sl->setDefaultTextColor(QColor{"#E0B01E"});
    sl->setCursor(score::Skin::instance().cursor(Qt::IBeamCursor));

    sl->setPlainText(valueText(inlet.value()));

    auto doc = sl->document();
    auto text = std::make_shared<ShownText>(*doc);
    auto on_edit = [text, &inlet, &ctx] {
      if(auto edit = text->takeEdit();
         edit && *edit != ossia::convert<std::string>(inlet.value()))
      {
        CommandDispatcher<>{ctx.commandStack}.submit<SetControlValue<Control_T>>(
            inlet, std::move(*edit));
      }
    };

    if(!inlet.noValueChangeOnMove)
    {
      QObject::connect(doc, &QTextDocument::contentsChanged, context, on_edit);
    }
    else
    {
      QObject::connect(sl, &score::QGraphicsLineEdit::editingFinished, context, on_edit);
    }

    if(auto obj = dynamic_cast<score::ResizeableItem*>(context))
    {
      QObject::connect(
          sl, &score::QGraphicsLineEdit::sizeChanged, obj,
          &score::ResizeableItem::childrenSizeChanged);
    }

    auto played = std::make_shared<bool>(false);
    QObject::connect(&inlet, &Control_T::valueChanged, sl, [=](const ossia::value& val) {
      *played = false;
      text->show(val);
    });
    QObject::connect(
        &inlet, &Control_T::executionValueChanged, sl, [=](const ossia::value& val) {
      // Not under the cursor of who is writing in it
      if(sl->hasFocus())
        return;
      *played = true;
      text->show(val);
    });
    QObject::connect(&inlet, &Control_T::executionReset, sl, [=, &inlet] {
      if(std::exchange(*played, false))
        text->show(inlet.value());
    });

    return sl;
  }
};

struct ProgramPortScriptDialog : Process::ScriptDialog
{
  ProgramPortScriptDialog(
      std::string_view language, const Process::ControlInlet& port,
      const score::DocumentContext& ctx, QWidget* parent)
      : ScriptDialog{language, ctx, parent}
      , m_port{port}
  {
    this->setText(QString::fromStdString(ossia::convert<std::string>(port.value())));
    con(m_port, &IdentifiedObjectAbstract::identified_object_destroying, this,
        &QWidget::deleteLater);
  }

  void on_accepted() override
  {
    this->setError(0, QString{});
    auto cur = ossia::convert<std::string>(m_port.value());
    auto next = this->text().toStdString();
    if(next != cur)
    {
      ossia::qt::run_async(
          qApp, [&ctx = m_context.commandStack, port = QPointer{&m_port}, next] {
        if(port)
        {
          CommandDispatcher<>{ctx}.submit(new Process::SetControlValue{*port, next});
        }
      });
    }
  }

  const Process::ControlInlet& m_port;
};

struct ProgramEdit
{
  static Process::PortItemLayout layout() noexcept
  {
    return Process::DefaultControlLayouts::lineedit();
  }

  template <typename T>
  static auto make_widget(
      T& inlet, const score::DocumentContext& ctx, QWidget* parent, QObject* context)
  {
    auto toggle = new QPushButton{QObject::tr("Edit..."), parent};
    QObject::connect(toggle, &QPushButton::clicked, context, [=, &inlet, &ctx] {
      createDialog(inlet, ctx);
    });
    return toggle;
  }

  template <typename T, typename Control_T>
  static auto make_item(
      const T& slider, Control_T& inlet, const score::DocumentContext& ctx,
      QGraphicsItem* parent, QObject* context)
  {
    auto toggle = new score::QGraphicsTextButton{QObject::tr("Edit..."), nullptr};
    initWidgetProperties(inlet, *toggle);

    QObject::connect(
        toggle, &score::QGraphicsTextButton::pressed, context,
        [=, &inlet, &ctx] { createDialog(inlet, ctx); }, Qt::QueuedConnection);

    return toggle;
  }

  static void
  createDialog(const Process::ProgramEdit& inlet, const score::DocumentContext& ctx)
  {
    auto dial = new ProgramPortScriptDialog{inlet.language, inlet, ctx, nullptr};
    dial->exec();
  }
};

// Open a file for import. On wasm this uses the async getOpenFileContent API and
// stages the picked bytes into MEMFS (there is no local filesystem / synchronous
// dialog); `onPicked` then receives a real, readable path. On desktop it is the
// usual synchronous getOpenFileName, opened in `startDir` (see
// score::pickerStartFolder). `onPicked(const QString& path)`.
//! True while a file or folder dialog is up. One flag for the whole process:
//! these dialogs are modal and only one should ever be on screen.
inline bool& pickerInFlight() noexcept
{
  static bool b = false;
  return b;
}

template <typename F>
inline void openFileToImport(const QString& filters, const QString& startDir, F onPicked)
{
  // One picker at a time, process-wide.
  //
  // getOpenFileName runs a nested event loop, and that loop keeps delivering
  // clicks to the widget underneath the dialog: clicking a file control a
  // second time while its dialog was up opened another one the instant the
  // first closed. The wasm branch is asynchronous rather than nested, and has
  // the same problem for the same reason, so the flag is cleared from its
  // callback instead of on the way out.
  //
  // The flag lives outside this template on purpose. A static inside it would
  // be one flag per callable type, so only a repeat click on the SAME control
  // would be caught, and two different controls could still stack dialogs.
  if(pickerInFlight())
    return;
  pickerInFlight() = true;

#if defined(__EMSCRIPTEN__)
  QFileDialog::getOpenFileContent(
      filters,
      [onPicked = std::move(onPicked)](
          const QString& name, const QByteArray& data) mutable {
    pickerInFlight() = false;
    if(name.isEmpty() || data.isEmpty())
      return;
    if(QString staged = score::stageImportedFile(name, data); !staged.isEmpty())
      onPicked(staged);
  });
#else
  const QString fn
      = QFileDialog::getOpenFileName(nullptr, QObject::tr("Open File"), startDir, filters);
  pickerInFlight() = false;
  if(!fn.isEmpty())
    onPicked(fn);
#endif
}

//! Same re-entrancy guard as openFileToImport, for the folder pickers.
//! getExistingDirectory nests an event loop too, so a second click while it is
//! up queues a second dialog.
template <typename F>
inline void
openFolderToImport(const QString& title, const QString& startDir, F onPicked)
{
  if(pickerInFlight())
    return;
  pickerInFlight() = true;
  const QString dir = QFileDialog::getExistingDirectory(nullptr, title, startDir);
  pickerInFlight() = false;
  if(!dir.isEmpty())
    onPicked(dir);
}

struct FileChooser
{
  static Process::PortItemLayout layout() noexcept
  {
    // As a combobox: the label above, the port beside the button
    return Process::DefaultControlLayouts::combo();
  }
  template <typename T>
  static auto make_widget(
      T& inlet, const score::DocumentContext& ctx, QWidget* parent, QObject* context)
  {
    auto sl = new QLineEdit{parent};
    auto act = new QAction{sl};

    score::setHelp(act, QObject::tr("Opening a File"));
    act->setIcon(QIcon(":/icons/search.png"));
    sl->setPlaceholderText(QObject::tr("Open File"));
    auto on_open = [=, &ctx, &inlet] {
      const auto current = QString::fromStdString(ossia::convert<std::string>(inlet.value()));
      openFileToImport(
          inlet.filters(), score::pickerStartFolder(current, ctx),
          [=, &ctx](const QString& filename) {
        auto path = score::relativizeFilePath(filename, ctx);
        sl->setText(path);
      });
    };

    QObject::connect(sl, &QLineEdit::returnPressed, on_open);
    QObject::connect(act, &QAction::triggered, on_open);
    sl->addAction(act, QLineEdit::TrailingPosition);

    sl->setText(QString::fromStdString(ossia::convert<std::string>(inlet.value())));
    sl->setContentsMargins(0, 0, 0, 0);
    //sl->setMaximumWidth(70);

    // Also emitted when the field loses the focus unchanged
    QObject::connect(sl, &QLineEdit::editingFinished, context, [sl, &inlet, &ctx]() {
      if(sl->text() == valueText(inlet.value()))
        return;
      ossia::value v{score::relativizeFilePath(sl->text(), ctx).toStdString()};
      if(v != inlet.value())
        submitFile(ctx, inlet, std::move(v));
    });
    QObject::connect(&inlet, &T::valueChanged, sl, [sl](const ossia::value& val) {
      sl->setText(QString::fromStdString(ossia::convert<std::string>(val)));
    });
    return sl;
  }

  template <typename T, typename Control_T>
  static score::QGraphicsTextButton* make_item(
      const T& slider, Control_T& inlet, const score::DocumentContext& ctx,
      QGraphicsItem* parent, QObject* context)
  {
    auto bt = new score::QGraphicsTextButton{"Choose a file...", parent};
    initWidgetProperties(inlet, *bt);
    if constexpr(std::is_base_of_v<Process::FileChooserBase, Control_T>)
      Process::setAcceptedFiles(*bt, inlet);
    auto on_open = [&inlet, &ctx] {
      const auto current = QString::fromStdString(ossia::convert<std::string>(inlet.value()));
      openFileToImport(
          inlet.filters(), score::pickerStartFolder(current, ctx),
          [&inlet, &ctx](const QString& filename) {
        auto path = score::relativizeFilePath(filename, ctx);
        submitFile(ctx, inlet, path.toStdString());
      });
    };
    auto on_set = [&inlet, &ctx](const QString& filename) {
      if(filename.isEmpty())
        return;

      auto path = score::relativizeFilePath(filename, ctx);
      submitFile(ctx, inlet, path.toStdString());
    };
    QObject::connect(
        bt, &score::QGraphicsTextButton::pressed, &inlet, on_open, Qt::QueuedConnection);
    QObject::connect(
        bt, &score::QGraphicsTextButton::dropped, &inlet, on_set, Qt::QueuedConnection);
    auto set = [=](const ossia::value& val) {
      auto str = QString::fromStdString(ossia::convert<std::string>(val));
      if(str != bt->text())
      {
        if(!str.isEmpty())
        {
          auto no_colon = str.split(":").back();
          auto no_slash = no_colon.split("/").back();
          bt->setText(no_slash);
        }
        else
          bt->setText("Choose a file...");
      }
    };

    set(slider.value());

    QObject::connect(&inlet, &Control_T::valueChanged, bt, set);
    QObject::connect(&inlet, &Control_T::executionValueChanged, bt, set);
    QObject::connect(
        &inlet, &Control_T::executionReset, bt, [set, &inlet] { set(inlet.value()); });

    QObject::connect(
        bt, &score::QGraphicsTextButton::dropUnhandled, &inlet, [=](const QMimeData* m) {
      auto d = m->data(score::mime::processdata());
      if(!d.isEmpty())
      {
        auto res = ::MimeWriter<Process::ProcessData>{*m}.deserialize();
        if(QFile::exists(res.customData))
        {
          on_set(res.customData);
        }
      }
    }, Qt::DirectConnection);

    return bt;
  }
};

struct FolderChooser
{
  static Process::PortItemLayout layout() noexcept
  {
    // As a combobox: the label above, the port beside the button
    return Process::DefaultControlLayouts::combo();
  }
  template <typename T>
  static auto make_widget(
      T& inlet, const score::DocumentContext& ctx, QWidget* parent, QObject* context)
  {
    auto sl = new QLineEdit{parent};
    auto act = new QAction{sl};

    score::setHelp(act, QObject::tr("Opening a folder"));
    act->setIcon(QIcon(":/icons/search.png"));
    sl->setPlaceholderText(QObject::tr("Open Folder"));
    auto on_open = [=, &ctx, &inlet] {
      openFolderToImport(
          "Open Folder",
          score::pickerStartFolder(
              QString::fromStdString(ossia::convert<std::string>(inlet.value())), ctx),
          [=, &ctx](const QString& filename) {
        sl->setText(score::relativizeFilePath(filename, ctx));
      });
    };

    QObject::connect(sl, &QLineEdit::returnPressed, on_open);
    QObject::connect(act, &QAction::triggered, on_open);
    sl->addAction(act, QLineEdit::TrailingPosition);

    sl->setText(QString::fromStdString(ossia::convert<std::string>(inlet.value())));
    sl->setContentsMargins(0, 0, 0, 0);
    //sl->setMaximumWidth(70);

    // Also emitted when the field loses the focus unchanged
    QObject::connect(sl, &QLineEdit::editingFinished, context, [sl, &inlet, &ctx]() {
      if(sl->text() == valueText(inlet.value()))
        return;
      ossia::value v{score::relativizeFilePath(sl->text(), ctx).toStdString()};
      if(v != inlet.value())
        submitFile(ctx, inlet, std::move(v));
    });
    QObject::connect(&inlet, &T::valueChanged, sl, [sl](const ossia::value& val) {
      sl->setText(QString::fromStdString(ossia::convert<std::string>(val)));
    });
    return sl;
  }

  template <typename T, typename Control_T>
  static score::QGraphicsTextButton* make_item(
      const T& slider, Control_T& inlet, const score::DocumentContext& ctx,
      QGraphicsItem* parent, QObject* context)
  {
    auto bt = new score::QGraphicsTextButton{"Choose a folder...", parent};
    initWidgetProperties(inlet, *bt);
    auto on_open = [&inlet, &ctx] {
      openFolderToImport(
          "Open Folder",
          score::pickerStartFolder(
              QString::fromStdString(ossia::convert<std::string>(inlet.value())), ctx),
          [&inlet, &ctx](const QString& filename) {
        CommandDispatcher<>{ctx.commandStack}.submit<SetControlValue<Control_T>>(
            inlet, score::relativizeFilePath(filename, ctx).toStdString());
      });
    };
    auto on_set = [&inlet, &ctx](const QString& filename) {
      if(filename.isEmpty())
        return;

      auto path = score::relativizeFilePath(filename, ctx);
      submitFile(ctx, inlet, path.toStdString());
    };
    QObject::connect(
        bt, &score::QGraphicsTextButton::pressed, &inlet, on_open, Qt::QueuedConnection);
    QObject::connect(
        bt, &score::QGraphicsTextButton::dropped, &inlet, on_set, Qt::QueuedConnection);
    auto set = [=](const ossia::value& val) {
      auto str = QString::fromStdString(ossia::convert<std::string>(val));
      if(str != bt->text())
      {
        if(!str.isEmpty())
        {
          auto no_colon = str.split(":").back();
          auto no_slash = no_colon.split("/").back();
#if defined(_WIN32)
          no_slash = no_slash.split("\\").back();
#endif
          bt->setText(no_slash);
        }
        else
          bt->setText("Choose a folder...");
      }
    };

    set(slider.value());

    QObject::connect(&inlet, &Control_T::valueChanged, bt, set);

    QObject::connect(
        bt, &score::QGraphicsTextButton::dropUnhandled, &inlet, [=](const QMimeData* m) {
      auto d = m->data(score::mime::processdata());
      if(!d.isEmpty())
      {
        auto res = ::MimeWriter<Process::ProcessData>{*m}.deserialize();
        if(QFile::exists(res.customData))
        {
          on_set(res.customData);
        }
      }
    }, Qt::DirectConnection);

    return bt;
  }
};

struct Enum
{
  static Process::PortItemLayout layout() noexcept
  {
    return Process::DefaultControlLayouts::list();
  }

  template <typename T>
  static auto make_widget(
      T& inlet, const score::DocumentContext& ctx, QWidget* parent, QObject* context)
  {
    auto sl = new QComboBox{parent};
    for(const auto& e : inlet.getValues())
    {
      sl->addItem(e);
    }

    auto set_index = [&inlet, sl](const ossia::value& val) {
      if(const int idx = inlet.indexOfValue(val); idx >= 0)
      {
        // currentIndexChanged submits a command: unblocked, a value arriving
        // from the network rewrites the port and grows the undo stack.
        const QSignalBlocker _{sl};
        sl->setCurrentIndex(idx);
      }
    };
    set_index(inlet.value());

    QObject::connect(
        sl, SignalUtils::QComboBox_currentIndexChanged_int(), context,
        [&inlet, &ctx](int idx) {
      if(auto v = inlet.valueAtIndex(idx); v.valid())
        CommandDispatcher<>{ctx.commandStack}.submit<SetControlValue<T>>(
            inlet, std::move(v));
    });

    QObject::connect(
        &inlet, &T::valueChanged, sl, [=](const ossia::value& val) { set_index(val); });

    return sl;
  }

  //! Beyond this many values, a grid of buttons takes more room than the rest of
  //! the process: the enum is drawn as a drop-down instead.
  static constexpr std::size_t max_values_as_buttons = 8;

  template <typename T, typename Control_T>
  static QGraphicsItem* make_combo_item(
      const T& slider, Control_T& inlet, const score::DocumentContext& ctx,
      QObject* context)
  {
    const auto& values = slider.getValues();
    auto sl = new score::QGraphicsCombo{QStringList(values.begin(), values.end()), nullptr};
    initWidgetProperties(inlet, *sl);

    auto set_index = [&slider, sl](const ossia::value& val) {
      if(const int idx = slider.indexOfValue(val); idx >= 0)
        sl->setValue(idx);
    };
    set_index(inlet.value());

    QObject::connect(
        sl, &score::QGraphicsCombo::sliderMoved, context, [&slider, sl, &inlet, &ctx] {
      sl->moving = true;
      if(auto v = slider.valueAtIndex(sl->value()); v.valid())
        ctx.dispatcher.submit<SetControlValue<Control_T>>(inlet, std::move(v));
    });
    QObject::connect(sl, &score::QGraphicsCombo::sliderReleased, context, [sl, &ctx] {
      ctx.dispatcher.commit();
      sl->moving = false;
    });
    QObject::connect(&inlet, &Control_T::valueChanged, sl, [=](const ossia::value& val) {
      if(!sl->moving)
        set_index(val);
    });
    return sl;
  }

  template <typename T, typename Control_T>
  static QGraphicsItem* make_item(
      const T& slider, Control_T& inlet, const score::DocumentContext& ctx,
      QGraphicsItem* parent, QObject* context)
  {
    const auto& values = slider.getValues();
    const bool has_pixmaps = !slider.pixmaps.empty() && slider.pixmaps[0] != nullptr;
    if(!has_pixmaps && std::size_t(values.size()) > max_values_as_buttons)
      return make_combo_item(slider, inlet, ctx, context);

    auto sl = slider.pixmaps.empty() || slider.pixmaps[0] == nullptr
                  ? new score::QGraphicsEnum{values, nullptr}
                  : (score::QGraphicsEnum*)new score::QGraphicsPixmapEnum{
                      values, slider.pixmaps, nullptr};

    initWidgetProperties(inlet, *sl);

    auto set_index = [&slider, sl](const ossia::value& val) {
      if(const int idx = slider.indexOfValue(val); idx >= 0)
        sl->setValue(idx);
    };

    set_index(inlet.value());

    QObject::connect(
        sl, &score::QGraphicsEnum::currentIndexChanged, context,
        [&slider, &inlet, &ctx](int idx) {
      if(auto v = slider.valueAtIndex(idx); v.valid())
      {
        ctx.dispatcher.submit<SetControlValue<Control_T>>(inlet, std::move(v));
        ctx.dispatcher.commit();
      }
        });

    QObject::connect(&inlet, &Control_T::valueChanged, sl, [=](const ossia::value& val) {
      set_index(val);
    });

    return sl;
  }
};

struct ComboBox
{
  static Process::PortItemLayout layout() noexcept
  {
    return Process::DefaultControlLayouts::combo();
  }

  template <typename T>
  static auto make_widget(
      T& inlet, const score::DocumentContext& ctx, QWidget* parent, QObject* context)
  {
    auto sl = new score::ComboBox{parent};
    for(auto& e : inlet.getValues())
    {
      sl->addItem(e.first);
    }
    sl->setContentsMargins(0, 0, 0, 0);

    auto set_index = [&inlet, sl](const ossia::value& val) {
      if(const int idx = inlet.indexOfValue(val); idx >= 0)
      {
        // currentIndexChanged submits a command: unblocked, a value arriving
        // from the network rewrites the port and grows the undo stack.
        const QSignalBlocker _{sl};
        sl->setCurrentIndex(idx);
      }
    };
    set_index(inlet.value());

    QObject::connect(
        sl, SignalUtils::QComboBox_currentIndexChanged_int(), context,
        [&inlet, &ctx](int idx) {
      if(auto v = inlet.valueAtIndex(idx); v.valid())
        CommandDispatcher<>{ctx.commandStack}.submit<SetControlValue<T>>(
            inlet, std::move(v));
    });

    QObject::connect(
        &inlet, &T::valueChanged, sl, [=](const ossia::value& val) { set_index(val); });

    if constexpr(requires { &T::alternativesChanged; })
    {
      QObject::connect(
          &inlet, &T::alternativesChanged, sl, [&inlet, sl, set_index] {
        QSignalBlocker b{sl};
        sl->clear();
        for(auto& e : inlet.getValues())
          sl->addItem(e.first);
        set_index(inlet.value());
      });
    }

    return sl;
  }

  template <typename U, typename Control_T>
  static QGraphicsItem* make_item(
      const U& slider, Control_T& inlet, const score::DocumentContext& ctx,
      QGraphicsItem* parent, QObject* context)
  {
    const auto N = slider.count();

    const auto& values = slider.getValues();
    QStringList arr;
    arr.reserve(N);
    for(std::size_t i = 0; i < N; i++)
      arr.push_back(values[i].first);

    auto sl = new score::QGraphicsCombo{arr, nullptr};
    initWidgetProperties(inlet, *sl);

    auto set_index = [&slider, sl](const ossia::value& val) {
      if(const int idx = slider.indexOfValue(val); idx >= 0)
        sl->setValue(idx);
    };
    set_index(inlet.value());

    QObject::connect(
        sl, &score::QGraphicsCombo::sliderMoved, context, [&slider, sl, &inlet, &ctx] {
          sl->moving = true;
          if(auto v = slider.valueAtIndex(sl->value()); v.valid())
            ctx.dispatcher.submit<SetControlValue<Control_T>>(inlet, std::move(v));
        });
    QObject::connect(sl, &score::QGraphicsCombo::sliderReleased, context, [sl, &ctx] {
      ctx.dispatcher.commit();
      sl->moving = false;
    });

    QObject::connect(
        sl, &score::QGraphicsCombo::valueEdited, context,
        [values, &inlet, &ctx](const QString& text) {
      if(auto v = parseFreeValue(text, values))
      {
        CommandDispatcher<>{ctx.commandStack}.submit<SetControlValue<Control_T>>(
            inlet, *v);
      }
        });

    QObject::connect(&inlet, &Control_T::valueChanged, sl, [=](const ossia::value& val) {
      if(sl->moving)
        return;

      set_index(val);
    });

    if constexpr(requires { &Control_T::alternativesChanged; })
    {
      QObject::connect(
          &inlet, &Control_T::alternativesChanged, sl, [&slider, sl, set_index, &inlet] {
        sl->array.clear();
        for(auto& e : slider.getValues())
          sl->array.push_back(e.first);
        set_index(inlet.value());
        sl->update();
      });
    }

    return sl;
  }

  //! Read free-form text as a value of the enumeration's own type.
  static std::optional<ossia::value> parseFreeValue(
      const QString& text,
      const std::vector<std::pair<QString, ossia::value>>& values) noexcept
  {
    const auto type = (!values.empty() && values.front().second.valid())
                          ? values.front().second.get_type()
                          : ossia::val_type::STRING;

    switch(type)
    {
      case ossia::val_type::STRING:
        return ossia::value{text.toStdString()};
      case ossia::val_type::INT: {
        bool ok = false;
        const int v = text.toInt(&ok);
        return ok ? std::optional<ossia::value>{v} : std::nullopt;
      }
      case ossia::val_type::FLOAT: {
        bool ok = false;
        const float v = text.toFloat(&ok);
        return ok ? std::optional<ossia::value>{v} : std::nullopt;
      }
      default:
        break;
    }

    if(auto parsed = State::parseValue(text.toStdString()))
      return *parsed;
    return std::nullopt;
  }
};

struct TimeSignatureValidator final : public QValidator
{
  static constexpr Process::PortItemLayout layout() noexcept
  {
    using namespace Process;
    return PortItemLayout{};
  }

  using QValidator::QValidator;
  State validate(QString& str, int&) const override
  {
    auto p = ossia::get_time_signature(str.toStdString());
    if(!p)
      return State::Invalid;

    return State::Acceptable;
  }
};

struct HSVSlider
{
  static Process::PortItemLayout layout() noexcept
  {
    return Process::DefaultControlLayouts::pad();
  }

  template <typename T>
  static auto make_widget(
      T& inlet, const score::DocumentContext& ctx, QWidget* parent, QObject* context)
  {
    SCORE_TODO;
    return nullptr; // TODO
  }

  template <typename T, typename Control_T>
  static QGraphicsItem* make_item(
      const T& slider, Control_T& inlet, const score::DocumentContext& ctx,
      QGraphicsItem* parent, QObject* context)
  {
    auto sl = new score::QGraphicsHSVChooser{nullptr};
    initWidgetProperties(inlet, *sl);
    sl->setRgbaValue(ossia::convert<ossia::vec4f>(inlet.value()));

    QObject::connect(
        sl, &score::QGraphicsHSVChooser::sliderMoved, context, [=, &inlet, &ctx] {
          sl->moving = true;
          ctx.dispatcher.submit<SetControlValue<Control_T>>(inlet, sl->rgbaValue());
        });
    QObject::connect(
        sl, &score::QGraphicsHSVChooser::sliderReleased, context, [&ctx, sl]() {
          ctx.dispatcher.commit();
          sl->moving = false;
        });

    QObject::connect(&inlet, &Control_T::valueChanged, sl, [=](const ossia::value& val) {
      if(!sl->moving)
        sl->setRgbaValue(ossia::convert<ossia::vec4f>(val));
    });

    return sl;
  }
};

struct XYSlider
{
  static constexpr Process::PortItemLayout layout() noexcept
  {
    using namespace Process;
    return PortItemLayout{};
  }

  template <typename T>
  static auto make_widget(
      T& inlet, const score::DocumentContext& ctx, QWidget* parent, QObject* context)
  {
    SCORE_TODO;
    return nullptr; // TODO
  }

  template <typename T, typename Control_T>
  static QGraphicsItem* make_item(
      const T& slider, Control_T& inlet, const score::DocumentContext& ctx,
      QGraphicsItem* parent, QObject* context)
  {
    auto sl = new score::QGraphicsXYChooser{nullptr};
    initWidgetProperties(inlet, *sl);
    sl->setValue(ossia::convert<ossia::vec2f>(inlet.value()));
    bindVec2Domain(slider, inlet, *sl);

    QObject::connect(
        sl, &score::QGraphicsXYChooser::sliderMoved, context, [=, &inlet, &ctx] {
          sl->moving = true;
          ctx.dispatcher.submit<SetControlValue<Control_T>>(inlet, sl->value());
        });
    QObject::connect(
        sl, &score::QGraphicsXYChooser::sliderReleased, context, [&ctx, sl]() {
          ctx.dispatcher.commit();
          sl->moving = false;
        });

    QObject::connect(&inlet, &Control_T::valueChanged, sl, [=](const ossia::value& val) {
      if(!sl->moving)
        sl->setValue(ossia::convert<ossia::vec2f>(val));
    });

    return sl;
  }
};

struct XYZSlider
{
  static Process::PortItemLayout layout() noexcept
  {
    return Process::DefaultControlLayouts::pad();
  }

  template <typename T>
  static auto make_widget(
      T& inlet, const score::DocumentContext& ctx, QWidget* parent, QObject* context)
  {
    SCORE_TODO;
    return nullptr; // TODO
  }

  template <typename T, typename Control_T>
  static QGraphicsItem* make_item(
      const T& slider, Control_T& inlet, const score::DocumentContext& ctx,
      QGraphicsItem* parent, QObject* context)
  {
    auto sl = new score::QGraphicsXYZChooser{nullptr};
    initWidgetProperties(inlet, *sl);
    sl->setValue(ossia::convert<ossia::vec3f>(inlet.value()));
    bindVec3Domain(slider, inlet, *sl);

    QObject::connect(
        sl, &score::QGraphicsXYZChooser::sliderMoved, context, [=, &inlet, &ctx] {
          sl->moving = true;
          ctx.dispatcher.submit<SetControlValue<Control_T>>(inlet, sl->value());
        });
    QObject::connect(
        sl, &score::QGraphicsXYZChooser::sliderReleased, context, [&ctx, sl]() {
          ctx.dispatcher.commit();
          sl->moving = false;
        });

    QObject::connect(&inlet, &Control_T::valueChanged, sl, [=](const ossia::value& val) {
      if(!sl->moving)
        sl->setValue(ossia::convert<ossia::vec3f>(val));
    });

    return sl;
  }
};

struct XYSpinboxes
{
  static Process::PortItemLayout layout() noexcept
  {
    return Process::DefaultControlLayouts::pad();
  }

  template <typename T>
  static auto make_widget(
      T& inlet, const score::DocumentContext& ctx, QWidget* parent, QObject* context)
  {
    SCORE_TODO;
    return nullptr; // TODO
  }

  static QGraphicsItem* make_item(
      const Process::XYSpinboxes& slider, Process::XYSpinboxes& inlet,
      const score::DocumentContext& ctx, QGraphicsItem* parent, QObject* context)
  {
    using Control_T = Process::XYSpinboxes;
    if(slider.integral)
    {
      auto sl = new score::QGraphicsIntXYSpinboxChooser{false, nullptr};
      initWidgetProperties(inlet, *sl);
      bindVec2Domain(slider, inlet, *sl);
      sl->setValue(ossia::convert<ossia::vec2f>(inlet.value()));

      QObject::connect(
          sl, &score::QGraphicsIntXYSpinboxChooser::sliderMoved, context,
          [=, &inlet, &ctx] {
        sl->moving = true;
        auto [x, y] = sl->value();
        ctx.dispatcher.submit<SetControlValue<Control_T>>(inlet, ossia::make_vec(x, y));
      });
      QObject::connect(
          sl, &score::QGraphicsIntXYSpinboxChooser::sliderReleased, context,
          [&ctx, sl]() {
        ctx.dispatcher.commit();
        sl->moving = false;
      });

      QObject::connect(
          &inlet, &Control_T::valueChanged, sl, [=](const ossia::value& val) {
        if(!sl->moving)
          sl->setValue(ossia::convert<ossia::vec2f>(val));
      });

      return sl;
    }
    else
    {
      auto sl = new score::QGraphicsXYSpinboxChooser{false, nullptr};
      initWidgetProperties(inlet, *sl);
      bindVec2Domain(slider, inlet, *sl);
      sl->setValue(
          LinearNormalizer::to01(*sl, ossia::convert<ossia::vec2f>(inlet.value())));

      QObject::connect(
          sl, &score::QGraphicsXYSpinboxChooser::sliderMoved, context,
          [=, &inlet, &ctx] {
        sl->moving = true;
        ctx.dispatcher.submit<SetControlValue<Control_T>>(
            inlet, LinearNormalizer::from01(*sl, sl->value()));
      });
      QObject::connect(
          sl, &score::QGraphicsXYSpinboxChooser::sliderReleased, context, [&ctx, sl]() {
        ctx.dispatcher.commit();
        sl->moving = false;
      });

      QObject::connect(
          &inlet, &Control_T::valueChanged, sl, [=](const ossia::value& val) {
        if(!sl->moving)
          sl->setValue(LinearNormalizer::to01(*sl, ossia::convert<ossia::vec2f>(val)));
      });

      return sl;
    }
  }
};

struct XYZSpinboxes
{
  static Process::PortItemLayout layout() noexcept
  {
    return Process::DefaultControlLayouts::pad();
  }

  template <typename T>
  static auto make_widget(
      T& inlet, const score::DocumentContext& ctx, QWidget* parent, QObject* context)
  {
    SCORE_TODO;
    return nullptr; // TODO
  }

  template <typename T, typename Control_T>
  static QGraphicsItem* make_item(
      const T& slider, Control_T& inlet, const score::DocumentContext& ctx,
      QGraphicsItem* parent, QObject* context)
  {
    auto sl = new score::QGraphicsXYZSpinboxChooser{nullptr};
    initWidgetProperties(inlet, *sl);
    bindVec3Domain(slider, inlet, *sl);
    sl->setValue(
        LinearNormalizer::to01(*sl, ossia::convert<ossia::vec3f>(inlet.value())));

    QObject::connect(
        sl, &score::QGraphicsXYZSpinboxChooser::sliderMoved, context, [=, &inlet, &ctx] {
          sl->moving = true;
          ctx.dispatcher.submit<SetControlValue<Control_T>>(
              inlet, LinearNormalizer::from01(*sl, sl->value()));
        });
    QObject::connect(
        sl, &score::QGraphicsXYZSpinboxChooser::sliderReleased, context, [&ctx, sl]() {
          ctx.dispatcher.commit();
          sl->moving = false;
        });

    QObject::connect(&inlet, &Control_T::valueChanged, sl, [=](const ossia::value& val) {
      if(!sl->moving)
        sl->setValue(LinearNormalizer::to01(*sl, ossia::convert<ossia::vec3f>(val)));
    });

    return sl;
  }
};

struct MultiSlider
{
  static Process::PortItemLayout layout() noexcept
  {
    return Process::DefaultControlLayouts::slider();
  }

  template <typename T>
  static auto make_widget(
      T& inlet, const score::DocumentContext& ctx, QWidget* parent, QObject* context)
  {
    SCORE_TODO;
    return nullptr; // TODO
  }

  template <typename T, typename Control_T>
  static QGraphicsItem* make_item(
      const T& slider, Control_T& inlet, const score::DocumentContext& ctx,
      QGraphicsItem* parent, QObject* context)
  {
    auto sl = new score::QGraphicsMultiSlider{nullptr};
    initWidgetProperties(inlet, *sl);
    sl->setValue(inlet.value());
    sl->setRange(inlet.domain());
    QObject::connect(&inlet, &Control_T::domainChanged, sl, [sl, &inlet] {
      sl->setRange(inlet.domain());
    });

    QObject::connect(
        sl, &score::QGraphicsMultiSlider::sliderMoved, context, [=, &inlet, &ctx] {
          sl->moving = true;
          ctx.dispatcher.submit<SetControlValue<Control_T>>(inlet, sl->value());
        });
    QObject::connect(
        sl, &score::QGraphicsMultiSlider::sliderReleased, context, [&ctx, sl]() {
          ctx.dispatcher.commit();
          sl->moving = false;
        });

    QObject::connect(&inlet, &Control_T::valueChanged, sl, [=](const ossia::value& val) {
      if(!sl->moving)
        sl->setValue(std::move(val));
    });

    return sl;
  }
};

//! Rows of numbers. Config::configure(score::QGraphicsValueList&) sets the
//! columns and the count range.
template <typename Config>
struct ValueList
{
  static Process::PortItemLayout layout() noexcept
  {
    return Process::DefaultControlLayouts::list();
  }

  template <typename T>
  static QWidget* make_widget(
      T& inlet, const score::DocumentContext& ctx, QWidget* parent, QObject* context)
  {
    // The inspector shows the same item as the process
    return nullptr;
  }

  template <typename T, typename Control_T>
  static QGraphicsItem* make_item(
      const T&, Control_T& inlet, const score::DocumentContext& ctx,
      QGraphicsItem* parent, QObject* context)
  {
    auto sl = new score::QGraphicsValueList{nullptr};
    Config::configure(*sl);
    sl->setValue(inlet.value());

    QObject::connect(
        sl, &score::QGraphicsValueList::sliderMoved, context, [=, &inlet, &ctx] {
          sl->moving = true;
          ctx.dispatcher.submit<SetControlValue<Control_T>>(inlet, sl->value());
        });
    QObject::connect(
        sl, &score::QGraphicsValueList::sliderReleased, context, [&ctx, sl] {
          ctx.dispatcher.commit();
          sl->moving = false;
        });
    QObject::connect(
        sl, &score::QGraphicsValueList::edited, context, [sl, &inlet, &ctx] {
          CommandDispatcher<>{ctx.commandStack}.submit<SetControlValue<Control_T>>(
              inlet, sl->value());
        });
    QObject::connect(&inlet, &Control_T::valueChanged, sl, [sl](const ossia::value& val) {
      if(!sl->moving)
        sl->setValue(val);
    });

    QObject::connect(sl, &score::QGraphicsValueList::sizeChanged, sl, [sl, context] {
      score::GraphicsLayout::relayoutAround(sl);
      if(auto obj = dynamic_cast<score::ResizeableItem*>(context))
        obj->childrenSizeChanged();
    });

    return sl;
  }
};

//! A graphics item editing a whole list value at once, with the signals of
//! the sliders: score::QGraphicsNoteMatrix, score::QGraphicsChannelMask,
//! score::QGraphicsToggleGrid. Config::configure(Item_T&), when given, sets the
//! item up before it takes the value.
template <typename Item_T, typename Config = void>
struct GraphicsListControl
{
  static Process::PortItemLayout layout() noexcept
  {
    return Process::DefaultControlLayouts::list();
  }

  template <typename T>
  static QWidget* make_widget(
      T& inlet, const score::DocumentContext& ctx, QWidget* parent, QObject* context)
  {
    return nullptr;
  }

  template <typename T, typename Control_T>
  static QGraphicsItem* make_item(
      const T&, Control_T& inlet, const score::DocumentContext& ctx,
      QGraphicsItem* parent, QObject* context)
  {
    auto sl = new Item_T{nullptr};
    if constexpr(!std::is_void_v<Config>)
      Config::configure(*sl);
    sl->setValue(inlet.value());

    QObject::connect(sl, &Item_T::sliderMoved, context, [=, &inlet, &ctx] {
      sl->moving = true;
      ctx.dispatcher.submit<SetControlValue<Control_T>>(inlet, sl->value());
    });
    QObject::connect(sl, &Item_T::sliderReleased, context, [&ctx, sl] {
      ctx.dispatcher.commit();
      sl->moving = false;
    });
    QObject::connect(&inlet, &Control_T::valueChanged, sl, [sl](const ossia::value& val) {
      if(!sl->moving)
        sl->setValue(val);
    });
    return sl;
  }
};

struct MultiSliderXY
{
  static Process::PortItemLayout layout() noexcept
  {
    return Process::DefaultControlLayouts::slider();
  }

  template <typename T>
  static auto make_widget(
      T& inlet, const score::DocumentContext& ctx, QWidget* parent, QObject* context)
  {
    SCORE_TODO;
    return nullptr; // TODO
  }

  template <typename T, typename Control_T>
  static QGraphicsItem* make_item(
      const T& slider, Control_T& inlet, const score::DocumentContext& ctx,
      QGraphicsItem* parent, QObject* context)
  {
    auto sl = new score::QGraphicsMultiSliderXY{nullptr};
    initWidgetProperties(inlet, *sl);
    sl->setValue(inlet.value());
    sl->setRange(inlet.domain());

    QObject::connect(
        sl, &score::QGraphicsMultiSliderXY::sliderMoved, context, [=, &inlet, &ctx] {
      sl->moving = true;
      ctx.dispatcher.submit<SetControlValue<Control_T>>(inlet, sl->value());
    });
    QObject::connect(
        sl, &score::QGraphicsMultiSliderXY::sliderReleased, context, [&ctx, sl]() {
      ctx.dispatcher.commit();
      sl->moving = false;
    });

    QObject::connect(&inlet, &Control_T::valueChanged, sl, [=](const ossia::value& val) {
      if(!sl->moving)
        sl->setValue(std::move(val));
    });

    return sl;
  }
};

struct PathGeneratorXY
{
  static Process::PortItemLayout layout() noexcept
  {
    return Process::DefaultControlLayouts::slider();
  }

  template <typename T>
  static auto make_widget(
      T& inlet, const score::DocumentContext& ctx, QWidget* parent, QObject* context)
  {
    SCORE_TODO;
    return nullptr; // TODO
  }

  //! The item only ever gets handed its own port, but it draws a trajectory
  //! that the sibling controls of the process describe: they are matched by
  //! name, which is all the port factory has to go on.
  static void bindSiblings(const Process::Port& port, score::QGraphicsPathGeneratorXY& sl)
  {
    auto* proc = Process::parentProcess(&port);
    if(!proc)
      return;

    auto findInlet = [&](QLatin1StringView name) -> Process::ControlInlet* {
      for(auto* p : proc->inlets())
        if(p->name() == name)
          return qobject_cast<Process::ControlInlet*>(p);
      return nullptr;
    };

    auto bindInlet = [&](QLatin1StringView name, auto&& apply) {
      for(auto* p : proc->inlets())
      {
        if(p->name() != name)
          continue;
        if(auto* c = qobject_cast<Process::ControlInlet*>(p))
        {
          apply(c->value());
          QObject::connect(c, &Process::ControlInlet::valueChanged, &sl, apply);
          QObject::connect(c, &Process::ControlInlet::executionValueChanged, &sl, apply);
        }
        return;
      }
    };

    // The Path port is a Process::Enum, which carries the enumerator *name*:
    // convert<int> on "Circle" is 0, i.e. Linear. indexOfValue resolves both the
    // name the editor stores and the int execution pushes.
    if(auto* path = findInlet(QLatin1StringView("Path")))
    {
      auto* e = dynamic_cast<Process::Enum*>(path);
      auto apply = [&sl, e](const ossia::value& v) {
        const int idx = e ? e->indexOfValue(v) : ossia::convert<int>(v);
        if(idx >= 0)
          sl.setPathMode(idx);
      };
      apply(path->value());
      QObject::connect(path, &Process::ControlInlet::valueChanged, &sl, apply);
      QObject::connect(path, &Process::ControlInlet::executionValueChanged, &sl, apply);
    }
    bindInlet(QLatin1StringView("Radius"), [&sl](const ossia::value& v) {
      auto xy = ossia::convert<ossia::vec2f>(v);
      sl.setRadii(xy[0], xy[1]);
    });
    bindInlet(QLatin1StringView("Ratio X"), [&sl](const ossia::value& v) {
      sl.setRatioX(ossia::convert<int>(v));
    });
    bindInlet(QLatin1StringView("Ratio Y"), [&sl](const ossia::value& v) {
      sl.setRatioY(ossia::convert<int>(v));
    });
    bindInlet(QLatin1StringView("Phase"), [&sl](const ossia::value& v) {
      sl.setPhase(ossia::convert<float>(v));
    });
    bindInlet(QLatin1StringView("Speed"), [&sl](const ossia::value& v) {
      sl.setSpeed(ossia::convert<float>(v));
    });
    bindInlet(QLatin1StringView("Ping Pong"), [&sl](const ossia::value& v) {
      sl.setPingPong(ossia::convert<bool>(v));
    });

    // The trajectory is walked with the parent interval: the playing position
    // is the interval's playhead, which the execution already pushes to the
    // process, rather than a value the process has to output.
    QObject::connect(
        proc, &Process::ProcessModel::executionPosition, &sl,
        [&sl](double pos) { sl.setExecutionPosition(pos); });
  }

  template <typename T, typename Control_T>
  static QGraphicsItem* make_item(
      const T& slider, Control_T& inlet, const score::DocumentContext& ctx,
      QGraphicsItem* parent, QObject* context)
  {
    auto sl = new score::QGraphicsPathGeneratorXY{nullptr};
    initWidgetProperties(inlet, *sl);
    sl->setValue(inlet.value());
    sl->setRange(inlet.domain());

    bindSiblings(inlet, *sl);

    QObject::connect(
        sl, &score::QGraphicsPathGeneratorXY::sliderMoved, context, [=, &inlet, &ctx] {
      sl->moving = true;
      ctx.dispatcher.submit<SetControlValue<Control_T>>(inlet, sl->value());
    });
    QObject::connect(
        sl, &score::QGraphicsPathGeneratorXY::sliderReleased, context, [&ctx, sl]() {
      ctx.dispatcher.commit();
      sl->moving = false;
    });

    QObject::connect(&inlet, &Control_T::valueChanged, sl, [=](const ossia::value& val) {
      if(!sl->moving)
        sl->setValue(std::move(val));
    });

    QObject::connect(
        &inlet, &Control_T::executionValueChanged, sl,
        [=](const ossia::value& val) { sl->setExecutionValue(val); });
    QObject::connect(
        &inlet, &Control_T::executionReset, sl, [=] { sl->resetExecution(); });

    return sl;
  }
};


/// Outlets
using Bargraph = FloatDisplay;

struct ValueDisplay
{
  static Process::PortItemLayout layout() noexcept
  {
    return Process::DefaultControlLayouts::lineedit();
  }

  static QString text(const Process::ControlOutlet& outlet)
  {
    const auto& v = outlet.value();
    if(!v.valid())
      return {};
    if(auto* s = v.target<std::string>())
      return QString::fromStdString(*s);
    if(auto* f = v.target<float>())
      return QString::number(*f) + outlet.valueSuffix();
    return QString::fromStdString(ossia::convert<std::string>(v)) + outlet.valueSuffix();
  }

  template <typename T>
  static auto make_widget(
      T& outlet, const score::DocumentContext& ctx, QWidget* parent, QObject* context)
  {
    auto label = new QLabel{parent};
    label->setTextFormat(Qt::PlainText);
    label->setTextInteractionFlags(Qt::TextSelectableByMouse);
    label->setWordWrap(true);
    const auto show = [label, &outlet] { label->setText(text(outlet)); };
    show();
    QObject::connect(&outlet, &T::valueChanged, label, show);
    return label;
  }

  template <typename T, typename Control_T>
  static QGraphicsItem* make_item(
      const T&, Control_T& outlet, const score::DocumentContext& ctx,
      QGraphicsItem* parent, QObject* context)
  {
    // The node keeps its size, whatever the text is
    constexpr qreal width = 180., height = 20.;
    constexpr int longest = 200;
    auto item = new score::EmptyRectItem{parent};
    item->setRect({0., 0., width, height});
    auto label = new score::SimpleTextItem{score::Skin::instance().Base4.main, item};
    // As the text of a LineEdit
    label->setPos(4., 3.);
    label->setMaximumWidth(width - 4.);
    const auto show = [label, &outlet] {
      label->setText(text(outlet).left(longest).simplified());
    };
    show();
    QObject::connect(&outlet, &Control_T::valueChanged, label, show);
    return item;
  }
};
}
