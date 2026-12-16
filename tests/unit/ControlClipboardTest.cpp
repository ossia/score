// "Copy value" / "Paste value" on a control: the value goes through the
// clipboard as score data and as text, and a paste is an undoable command.

#include <State/ValueClipboard.hpp>

#include <Process/Dataflow/ControlClipboard.hpp>
#include <Process/Dataflow/Port.hpp>

#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Process.hpp>
#include <score_test/Project.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>

#include <QApplication>
#include <QClipboard>
#include <QMenu>
#include <QMimeData>

#include <memory>

#include <catch2/catch_test_macros.hpp>

namespace
{
const QString smooth_uuid = QStringLiteral("bf603921-5a48-4aa5-9bc1-48a762be6467");

std::unique_ptr<QMimeData> textMime(const QString& text)
{
  auto m = std::make_unique<QMimeData>();
  m->setText(text);
  return m;
}

QAction* action(QMenu& menu, const QString& text)
{
  for(auto* act : menu.actions())
    if(act->text() == text)
      return act;
  return nullptr;
}

void settle()
{
  for(int i = 0; i < 4; i++)
    QApplication::processEvents();
}
}

TEST_CASE("pasting a value on a control is one undoable command", "[clipboard][undo]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    auto proc = score::test::add_process(*doc, smooth_uuid, {});
    REQUIRE(proc);
    auto& amount = score::test::control_named(*proc, QStringLiteral("Amount"));
    const auto before = amount.value();
    REQUIRE(before == ossia::value{0.1f});
    auto& stack = doc->commandStack();
    const auto commands = stack.size();

    QMimeData copied;
    State::setValueMimeData(copied, 0.75f);
    REQUIRE(Process::pasteControlValue(amount, &copied, doc->context()));
    CHECK(amount.value() == ossia::value{0.75f});
    CHECK(stack.size() == commands + 1);

    stack.undo();
    CHECK(amount.value() == before);
    stack.redo();
    CHECK(amount.value() == ossia::value{0.75f});

    SECTION("pasting the value it already has adds no step")
    {
      REQUIRE(Process::pasteControlValue(amount, &copied, doc->context()));
      CHECK(stack.size() == commands + 1);
    }
  });
}

TEST_CASE("a pasted value is fitted to the control", "[clipboard]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    auto proc = score::test::add_process(*doc, smooth_uuid, {});
    REQUIRE(proc);
    auto& amount = score::test::control_named(*proc, QStringLiteral("Amount"));
    auto& toggle = score::test::control_named(*proc, QStringLiteral("Continuous"));
    const auto& dctx = doc->context();
    const auto commands = doc->commandStack().size();

    auto big = textMime("12");
    REQUIRE(Process::pasteControlValue(amount, big.get(), dctx));
    CHECK(amount.value() == ossia::value{1.f});

    auto words = textMime("not a number");
    CHECK_FALSE(Process::pastableControlValue(amount, words.get()));
    CHECK_FALSE(Process::pasteControlValue(amount, words.get(), dctx));
    CHECK(amount.value() == ossia::value{1.f});

    const bool was = *toggle.value().target<bool>();
    auto flipped = textMime(was ? "false" : "true");
    REQUIRE(Process::pasteControlValue(toggle, flipped.get(), dctx));
    CHECK(toggle.value() == ossia::value{!was});

    QMimeData vec;
    State::setValueMimeData(vec, ossia::vec2f{0.3f, 0.9f});
    REQUIRE(Process::pasteControlValue(amount, &vec, dctx));
    CHECK(amount.value().get_type() == ossia::val_type::FLOAT);

    CHECK(doc->commandStack().size() == commands + 3);
  });
}

TEST_CASE("a control's menu copies its value and pastes the clipboard's", "[clipboard]")
{
  score::test::run_in_app([](const score::GUIApplicationContext& ctx) {
    auto doc = score::test::new_document(ctx);
    auto proc = score::test::add_process(*doc, smooth_uuid, {});
    REQUIRE(proc);
    auto& amount = score::test::control_named(*proc, QStringLiteral("Amount"));
    auto* cb = QApplication::clipboard();

    {
      cb->setText("nothing to paste");
      QMenu menu;
      Process::addControlValueActions(menu, amount, doc->context());
      auto* copy = action(menu, QObject::tr("Copy value"));
      auto* paste = action(menu, QObject::tr("Paste value"));
      REQUIRE(copy);
      REQUIRE(paste);
      CHECK(copy->isEnabled());
      CHECK_FALSE(paste->isEnabled());

      copy->trigger();
      settle();
      CHECK(cb->text() == "0.1");
      CHECK(cb->mimeData()->hasFormat(score::mime::value()));
    }

    {
      cb->setText("0.5");
      QMenu menu;
      Process::addControlValueActions(menu, amount, doc->context());
      auto* paste = action(menu, QObject::tr("Paste value"));
      REQUIRE(paste);
      REQUIRE(paste->isEnabled());
      paste->trigger();
      settle();
      CHECK(amount.value() == ossia::value{0.5f});
      doc->commandStack().undo();
      CHECK(amount.value() == ossia::value{0.1f});
    }

    {
      QMenu menu;
      for(auto* inlet : proc->inlets())
        if(!qobject_cast<Process::ControlInlet*>(inlet))
          Process::addControlValueActions(menu, *inlet, doc->context());
      CHECK(menu.actions().isEmpty());
    }
  });
}
