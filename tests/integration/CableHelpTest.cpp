#include <Process/Dataflow/Cable.hpp>
#include <Process/Dataflow/Port.hpp>

#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>

#include <score/model/Skin.hpp>
#include <score/selection/SelectionDispatcher.hpp>
#include <score/selection/SelectionStack.hpp>

#include <core/command/CommandStack.hpp>
#include <core/view/HelperPanelDelegate.hpp>
#include <core/view/Window.hpp>

#include <QApplication>
#include <QComboBox>
#include <QFile>
#include <QHelpEvent>
#include <QImage>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QPointer>
#include <QRegion>
#include <QStringList>
#include <QTextDocumentFragment>
#include <QToolTip>

#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Events.hpp>
#include <score_test/Keyboard.hpp>
#include <score_test/Mouse.hpp>
#include <score_test/Process.hpp>

#include <array>

namespace
{
void hover(QPointer<QWidget> target)
{
  REQUIRE(target);
  auto& widget = *target;
  const QPoint pos = widget.rect().center();
  auto* window = widget.window();
  REQUIRE(window->windowHandle());
  REQUIRE(window->childAt(widget.mapTo(window, pos)) == &widget);
  score::test::mouseEvent(widget, QEvent::MouseMove, pos, Qt::NoButton, Qt::NoButton, {});
  score::test::settle();
  REQUIRE(target);
  REQUIRE(target->underMouse());
}

// Paint just the label, not the background behind it in the splitter.
QImage paint(QLabel& label)
{
  QImage image{label.size(), QImage::Format_ARGB32_Premultiplied};
  image.fill(Qt::transparent);
  label.render(&image, {}, {}, {});
  return image;
}

void checkHelp(QLabel& info, const QComboBox& type)
{
  REQUIRE(QRegion{info.rect()}.subtracted(info.visibleRegion()).isEmpty());
  REQUIRE_FALSE(info.font().bold());
  const auto actual = paint(info);
  QLabel reference;
  reference.setTextFormat(Qt::RichText);
  reference.setWordWrap(true);
  reference.setAlignment(Qt::AlignTop);
  reference.setContentsMargins(info.contentsMargins());
  reference.setFont(info.font());
  reference.setPalette(info.palette());
  reference.resize(info.size());

  // Keep the wording, but discard all emphasis before building the reference.
  const auto lines = type.statusTip().split('\n');
  REQUIRE(lines.size() == 5);
  const QStringList names{"Immediate Glutton", "Immediate Strict", "Delayed Glutton",
                          "Delayed Strict"};
  QStringList explanations;
  explanations.reserve(4);
  for(int i = 0; i < 4; ++i)
  {
    const auto& name = names.at(i);
    REQUIRE(type.itemText(i) == name);
    const auto line = QTextDocumentFragment::fromHtml(lines.at(i + 1)).toPlainText();
    REQUIRE(line.startsWith(name + ": "));
    REQUIRE(line.size() > name.size() + 2);
    explanations << line.mid(name.size() + 2).toHtmlEscaped();
  }
  const auto render = [&](int plainName, int boldExplanation) {
    QString text = QStringLiteral("<b>Type</b><br/>");
    for(int i = 0; i < 4; ++i)
    {
      text += "<br/>";
      text += i == plainName ? names.at(i) : "<b>" + names.at(i) + "</b>";
      text += ": ";
      text += i == boldExplanation ? "<b>" + explanations.at(i) + "</b>"
                                   : explanations.at(i);
    }
    reference.setText(text);
    return paint(reference);
  };
  const auto expected = render(-1, -1);
  const int needed = reference.heightForWidth(info.width());
  CAPTURE(info.width(), info.height(), needed);
  CHECK(needed > 0);
  CHECK(needed <= info.height());
  CHECK(actual == expected);
  for(int i = 0; i < 4; ++i)
  {
    INFO(type.itemText(i).toStdString());
    // Even the last row must make a visible difference, not just the title.
    CHECK(actual != render(i, -1));
    CHECK(actual != render(-1, i));
  }
}
}

TEST_CASE(
    "Hovering the cable type emphasizes only the names in Info",
    "[integration][gui][inspector][help]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    auto* view = qobject_cast<score::View*>(ctx.mainWindow);
    REQUIRE(view);
    view->show();
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& scenario = score::test::base_scenario(*doc);
    Scenario::Command::Macro m{
        new Scenario::Command::AddProcessInNewBoxMacro, doc->context()};
    auto& box = m.createBox(scenario, TimeVal::zero(), TimeVal::fromMsecs(4000), 0.4);
    auto& cable = m.createCable(
        doc->context().model<Scenario::ScenarioDocumentModel>(), *box.outlet,
        *scenario.inlet, Process::CableType::ImmediateGlutton);
    m.commit();
    score::test::run_events_for(150); // The window sets its splitter sizes after 100 ms.
    auto& selection = doc->context().selectionStack;
    score::SelectionDispatcher{selection}.select(cable);

    REQUIRE(view->infoPanel);
    const QPointer<QLabel> info = qobject_cast<QLabel*>(view->infoPanel->widget());
    REQUIRE(info);
    auto& stack = doc->commandStack();
    const auto checkSkin = [&](bool light) {
      CAPTURE(light);
      QFile file{light ? QStringLiteral(":/skin/SolarizedLightSkin.json")
                       : QStringLiteral(":/skin/DefaultSkin.json")};
      REQUIRE(file.open(QFile::ReadOnly));
      auto& skin = score::Skin::instance();
      const auto spec = QJsonDocument::fromJson(file.readAll()).object();
      REQUIRE_FALSE(spec.isEmpty());
      skin.load(spec);
      score::test::settle();
      REQUIRE(skin.isLight() == light);
      REQUIRE(info);
      REQUIRE(info->isVisible());
      CHECK(info->palette().color(QPalette::WindowText)
            == skin.WidgetPalette.color(QPalette::WindowText));
      REQUIRE(selection.currentSelection().contains(&cable));
      auto* inspector = view->findChild<QWidget*>("CableInspector");
      REQUIRE(inspector);
      REQUIRE(inspector->isVisible());
      QPointer<QComboBox> type = inspector->findChild<QComboBox*>();
      REQUIRE(type);
      REQUIRE(type->count() == 4);
      QPointer<QLabel> label;
      for(auto* candidate : inspector->findChildren<QLabel*>())
        if(candidate->buddy() == type.data())
          label = candidate;
      REQUIRE(label);
      REQUIRE(label->text() == "Type");
      const int before = stack.currentIndex();
      const auto idle = score::HelperPanelDelegate::defaultText();
      hover(info.data());
      REQUIRE(info);
      REQUIRE(info->text() == idle);
      for(const auto& source : std::array<QPointer<QWidget>, 2>{label.data(), type.data()})
      {
        REQUIRE(source);
        INFO(source->metaObject()->className());
        hover(source);
        REQUIRE(info);
        REQUIRE(info->text() != idle);
        REQUIRE(type);
        checkHelp(*info, *type);

        // Ask the hovered widget for its actual popup, not just its property.
        REQUIRE(source);
        const auto pos = source->rect().center();
        QHelpEvent tip{QEvent::ToolTip, pos, source->mapToGlobal(pos)};
        QApplication::sendEvent(source, &tip);
        REQUIRE(QToolTip::isVisible());
        REQUIRE(type);
        const auto text = type->statusTip().replace(QLatin1Char('\n'), QStringLiteral("<br/>"));
        CHECK(QToolTip::text() == text);
        QToolTip::hideText();
        REQUIRE(score::test::wait_until([] { return !QToolTip::isVisible(); }));
        hover(info.data());
        REQUIRE(info);
        REQUIRE(info->text() == idle);
      }
      CHECK(stack.currentIndex() == before);
      REQUIRE(type);
      CHECK(type->currentIndex() == int(cable.type()));
      return type;
    };

    const auto type = checkSkin(false);
    const int steps = stack.currentIndex();
    score::test::keyClick(*type, Qt::Key_End);
    REQUIRE(cable.type() == Process::CableType::DelayedStrict);
    REQUIRE(stack.currentIndex() == steps + 1);
    stack.undo();
    REQUIRE(cable.type() == Process::CableType::ImmediateGlutton);
    REQUIRE(stack.currentIndex() == steps);
    REQUIRE(type);
    CHECK(type->currentIndex() == int(cable.type()));
    stack.redo();
    REQUIRE(cable.type() == Process::CableType::DelayedStrict);
    REQUIRE(stack.currentIndex() == steps + 1);
    const auto lightType = checkSkin(true);
    score::test::keyClick(*lightType, Qt::Key_Home);
    REQUIRE(cable.type() == Process::CableType::ImmediateGlutton);
    REQUIRE(stack.currentIndex() == steps + 2);
    stack.undo();
    REQUIRE(cable.type() == Process::CableType::DelayedStrict);
    REQUIRE(stack.currentIndex() == steps + 1);
    REQUIRE(lightType);
    CHECK(lightType->currentIndex() == int(cable.type()));
    stack.redo();
    REQUIRE(cable.type() == Process::CableType::ImmediateGlutton);
    REQUIRE(stack.currentIndex() == steps + 2);
    REQUIRE(lightType);
    CHECK(lightType->currentIndex() == int(cable.type()));
  });
}
