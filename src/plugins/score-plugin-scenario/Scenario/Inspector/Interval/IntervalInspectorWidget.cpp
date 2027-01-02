// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com

#include "IntervalInspectorWidget.hpp"

#include <QSignalBlocker>
#include <QSpinBox>

#include <Scenario/Application/ScenarioApplicationPlugin.hpp>
#include <Scenario/Commands/Cohesion/DoForSelectedIntervals.hpp>
#include <Scenario/Commands/Cohesion/InterpolateStates.hpp>
#include <Scenario/Commands/Interval/MakeBus.hpp>
#include <Scenario/Commands/Signature/SignatureCommands.hpp>

#include <LocalTree/ScriptableScenarioComponent.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentPresenter.hpp>
#include <Scenario/Inspector/Interval/IntervalInspectorParts.hpp>
#include <Scenario/Inspector/Interval/SpeedSlider.hpp>
#include <Scenario/Inspector/Interval/Widgets/DurationSectionWidget.hpp>
#include <Scenario/Inspector/Interval/Widgets/OtherOutletRows.hpp>
#include <Scenario/Inspector/MetadataWidget.hpp>
#include <Scenario/Inspector/Scene/SceneLevelWidget.hpp>
#include <Scenario/Process/ScenarioInterface.hpp>
#include <Scenario/Process/ScenarioModel.hpp>

#include <Process/Dataflow/Port.hpp>
#include <Process/Dataflow/PortListWidget.hpp>

#include <Inspector/InspectorHeader.hpp>
#include <Inspector/InspectorLayout.hpp>

#include <score/model/Skin.hpp>
#include <score/document/DocumentContext.hpp>
#include <score/tools/Bind.hpp>
#include <score/widgets/HelpInteraction.hpp>
#include <score/widgets/InspectorSection.hpp>
#include <score/widgets/LastEdit.hpp>
#include <score/widgets/MarginLess.hpp>
#include <score/widgets/QuantificationWidget.hpp>
#include <score/widgets/SelectionButton.hpp>
#include <score/widgets/Separator.hpp>
#include <score/widgets/SetIcons.hpp>
#include <score/widgets/StyleSheets.hpp>
#include <score/widgets/TextLabel.hpp>

#include <QLabel>
#include <QToolBar>

namespace Scenario
{
IntervalInspectorWidget::IntervalInspectorWidget(
    const Inspector::InspectorWidgetList& widg,
    const IntervalModel& object,
    const score::DocumentContext& ctx,
    QWidget* parent)
    : InspectorWidgetBase{object,
                          ctx,
                          parent,
                          (object.graphal() ? tr("Direct transition") : tr("Interval"))}
    , m_model{object}
{
  using namespace score;
  using namespace score::IDocument;
  setObjectName("Interval");
  header().setIcon(QIcon{QStringLiteral(":/icons/interval.png")});
  if(object.graphal())
    return;

  // The one of a clip has both its fields and those of its interval
  const auto extension
      = ctx.app.interfaces<IntervalInspectorExtensionList>().find(m_model);
  if(extension)
    header().setKind(extension->kind());

  std::vector<QWidget*> parts;
  ////// HEADER
  // metadata
  auto meta = new MetadataWidget{m_model.metadata(), ctx.commandStack, &m_model, this};

  meta->setupConnections(m_model);
  addHeader(meta);

  ////// BUTTONS
  auto btnLayout = header().buttons();

  // Full View
  {
    auto fullview = new QToolButton;
    fullview->setIcon(makeIcons(
        QStringLiteral(":/icons/fullview_on.png"),
        QStringLiteral(":/icons/fullview_hover.png"),
        QStringLiteral(":/icons/fullview_off.png"),
        QStringLiteral(":/icons/fullview_off.png")));
    score::setHelp(
        fullview, tr("Full view"),
        tr("Display the content of the selected interval in full view\n"
           "Same effect as double clicking on its name"));
    fullview->setAutoRaise(true);
    score::setSkinIconSize(fullview, 28);

    connect(fullview, &QToolButton::clicked, this, [this] {
      auto base = get<ScenarioDocumentPresenter>(*documentFromObject(m_model));
      if(base)
        base->setDisplayedInterval(&model());
    });
    btnLayout->addWidget(fullview);
  }

  // Audio
  {
    ScenarioDocumentModel& doc
        = get<ScenarioDocumentModel>(*documentFromObject(m_model));
    auto busWidg = new QToolButton{this};

    busWidg->setIcon(makeIcons(
        QStringLiteral(":/icons/audio_bus_on.png"),
        QStringLiteral(":/icons/audio_bus_hover.png"),
        QStringLiteral(":/icons/audio_bus_off.png"),
        QStringLiteral(":/icons/audio_bus_off.png")));
    score::setHelp(
        busWidg, tr("Audio group"),
        tr("Add audio output controls to the groups section of the audio mixer"));

    busWidg->setCheckable(true);
    busWidg->setChecked(ossia::contains(doc.busIntervals, &m_model));
    busWidg->setAutoRaise(true);
    score::setSkinIconSize(busWidg, 28);

    connect(busWidg, &QToolButton::toggled, this, [this, &ctx, &doc](bool b) {
      bool is_bus = ossia::contains(doc.busIntervals, &m_model);
      if((b && !is_bus) || (!b && is_bus))
      {
        CommandDispatcher<> disp{ctx.commandStack};
        disp.submit<Command::SetBus>(doc, m_model, b);
      }
    });
    con(doc, &ScenarioDocumentModel::busesChanged, busWidg, [this, busWidg, &doc] {
      busWidg->setChecked(ossia::contains(doc.busIntervals, &m_model));
    });

    connect(
        &m_model, &IntervalModel::busChanged, busWidg, &QToolButton::setChecked);

    btnLayout->addWidget(busWidg);
  }

  // Time signature
  {
    auto sigWidg = new QToolButton{this};

    sigWidg->setIcon(makeIcons(
        QStringLiteral(":/icons/time_signature_on.png"),
        QStringLiteral(":/icons/time_signature_hover.png"),
        QStringLiteral(":/icons/time_signature_off.png"),
        QStringLiteral(":/icons/time_signature_off.png")));
    score::setHelp(
        sigWidg, tr("Time signature"),
        tr("Specify a different time signature from the parent interval"));

    sigWidg->setCheckable(true);
    sigWidg->setAutoRaise(true);
    sigWidg->setChecked(this->m_model.hasTimeSignature());
    score::setSkinIconSize(sigWidg, 28);

    connect(sigWidg, &QToolButton::toggled, this, [this](bool b) {
      if(b != this->m_model.hasTimeSignature())
      {
        this->commandDispatcher()->submit<Command::SetHasTimeSignature>(m_model, b);
      }
    });
    con(m_model, &IntervalModel::hasTimeSignatureChanged, sigWidg, [sigWidg](bool b) {
      sigWidg->setChecked(b);
    });
    btnLayout->addWidget(sigWidg);
  }
  {
    auto interp = new QToolButton{this};
    score::setHelp(
        interp, tr("Interpolate states (Ctrl+K)"),
        tr("Interpolate states (Ctrl+K)\n"
           "Create automations between values contained in the start and end states"));

    interp->setShortcut(QKeySequence(tr("Ctrl+K")));
    interp->setIcon(makeIcons(
        QStringLiteral(":/icons/interpolate_on.png"),
        QStringLiteral(":/icons/interpolate_hover.png"),
        QStringLiteral(":/icons/interpolate_off.png"),
        QStringLiteral(":/icons/interpolate_disabled.png")));
    score::setSkinIconSize(interp, 28);
    interp->setAutoRaise(true);

    connect(interp, &QToolButton::clicked, this, [this, extension] {
      // What is selected can be the clip
      if(extension)
        Command::InterpolateStates({&m_model}, this->context().commandStack);
      else
        DoForSelectedIntervals(this->context(), Command::InterpolateStates);
    });

    btnLayout->addWidget(interp);
  }

  // Scriptable
  {
    auto scriptable = Inspector::Header::makeScriptableButton();
    scriptable->setObjectName(QStringLiteral("IntervalScriptable"));
    scriptable->setChecked(m_model.scriptable());
    score::setHelp(
        scriptable, tr("Scriptable"),
        tr("Scriptable\nPublish this interval in the local device, under "
           "score:/intervals, so that scripts and remote controllers play and stop it "
           "by name."));
    auto showAddress = [scriptable, &object] {
      scriptable->setToolTip(
          tr("Scriptable") + QLatin1Char('\n')
          + LocalTree::scriptableAddress(object).toString());
    };
    showAddress();
    btnLayout->addWidget(scriptable);
    connect(scriptable, &QToolButton::toggled, this, [&ctx, &object](bool b) {
      if(b != object.scriptable())
        CommandDispatcher<>{ctx.commandStack}
            .submit<Scenario::Command::SetIntervalScriptable>(object, b);
    });
    con(object, &IntervalModel::scriptableChanged, this,
        [scriptable, showAddress](bool b) {
      if(b != scriptable->isChecked())
        scriptable->setChecked(b);
      showAddress();
    });
    con(object.metadata(), &score::ModelMetadata::NameChanged, this,
        [showAddress](const QString&) { showAddress(); });
  }

  ////// BODY
  // Always in view: the control of a performance
  auto speed = extension ? nullptr : new Inspector::Form{this};
  if(speed)
  {
    speed->setDivider(true);
    parts.push_back(speed);
  }
  auto timing = new Inspector::Section{tr("Timing"), this};
  timing->setObjectName(QStringLiteral("Timing"));
  parts.push_back(timing);
  auto lay = &timing->rows();

  const auto addIntervalRows = [&, speedRows = speed ? &speed->rows() : lay] {
    // Speed
    auto speedWidg = new SpeedWidget{true, true, this};
    speedWidg->setInterval(m_model);
    speedRows->addRow(tr("Speed"), speedWidg);

    // Durations
    auto& ctrl = ctx.app.guiApplicationPlugin<ScenarioApplicationPlugin>();
    // Its rows are in the form; it only holds what connects them
    new DurationWidget{ctrl.editionSettings(), *lay, this, bool(extension)};

    // Quantization
    auto quantiz = new score::QuantificationWidget{this};
    quantiz->setQuantification(m_model.quantizationRate());
    score::setHelp(quantiz, tr("Set quantification to synchronize the interval start"));

    QObject::connect(
        quantiz, &score::QuantificationWidget::quantificationChanged, this,
        [&ctx, &object](double v) {
      if(v == object.quantizationRate())
        return;
      CommandDispatcher<>{ctx.commandStack}
          .submit<Scenario::Command::SetIntervalQuantizationRate>(object, v);
        });

    connect(
        &m_model, &IntervalModel::quantizationRateChanged, quantiz,
        &score::QuantificationWidget::setQuantification);
    if(extension)
      score::setHelp(quantiz, tr("What is inside waits for this grid when it starts"));
    lay->addRow(tr("Quantization"), quantiz);
  };
  if(!extension)
    addIntervalRows();

  // Exclusive group: only its scenario's groups mode reads it.
  if(auto sc = qobject_cast<Scenario::ProcessModel*>(m_model.parent()))
  {
    auto group = new QSpinBox{this};
    group->setObjectName(QStringLiteral("ExclusiveGroup"));
    group->setRange(-1, IntervalModel::maxExclusiveGroup);
    group->setSpecialValueText(tr("None"));
    group->setValue(m_model.exclusiveGroup());
    // Typing "12" is one change, not 1 then 12.
    group->setKeyboardTracking(false);
    score::setHelp(
        group, tr("In a scenario playing its exclusive groups, starting this interval "
                  "stops the running intervals of the same group. Turn on Exclusive "
                  "groups in the scenario to use it."));
    auto last = new score::LastEdit{*group, *this, ctx};
    QObject::connect(group, &QSpinBox::valueChanged, this, [&ctx, &object, last](int g) {
      last->set(object, [&ctx, &object, g] {
        if(g != object.exclusiveGroup())
          CommandDispatcher<>{ctx.commandStack}
              .submit<Scenario::Command::SetIntervalExclusiveGroup>(object, g);
      });
    });
    connect(&m_model, &IntervalModel::exclusiveGroupChanged, group, [group](int g) {
      const QSignalBlocker block{group};
      group->setValue(g);
    });
    lay->addRow(tr("Exclusive group"), group);
    const auto show = [group, label = lay->labelForField(group)](bool b) {
      group->setVisible(b);
      label->setVisible(b);
    };
    show(sc->exclusiveGroups());
    connect(sc, &Scenario::ProcessModel::exclusiveGroupsChanged, group, show);
  }

  // The audio output of the interval, laid out as a process inspector lays out
  // its outlets: address, cables, propagation and gain
  if(m_model.outlet || extension)
  {
    auto output = new Inspector::Section{tr("Output"), this};
    output->setObjectName(QStringLiteral("Output"));
    if(extension)
      extension->setup(
          m_model, {ctx, *this, *timing, parts, *output, addIntervalRows});
    parts.push_back(output);
    if(m_model.outlet)
      Process::PortWidgetSetup::setupInInspector(
          *m_model.outlet, ctx, output->rows(), output->form());
    new OtherOutletRows{m_model, ctx, output->rows(), output->form()};
  }

  auto scenes = new Inspector::Section{tr("Scenes"), this};
  scenes->setObjectName(QStringLiteral("ScenesSection"));
  scenes->addWidget(new SceneLevelWidget{m_model, ctx, this});
  parts.push_back(scenes);

  // Display data
  updateAreaLayout(parts);
}

IntervalInspectorWidget::~IntervalInspectorWidget() = default;

IntervalModel& IntervalInspectorWidget::model() const
{
  return const_cast<IntervalModel&>(m_model);
}
}
