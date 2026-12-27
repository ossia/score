// A name that is typed in an item is drawn by the item, in the place of the name: the
// same letters on the same pixels, and nothing over them.

#include <Process/TextEditor.hpp>

#include <score/graphics/TextInBox.hpp>
#include <score/model/Skin.hpp>

#include <QFontMetricsF>
#include <QGraphicsScene>
#include <QGraphicsSceneMouseEvent>
#include <QGraphicsView>
#include <QImage>
#include <QInputMethodEvent>
#include <QKeyEvent>
#include <QLineEdit>
#include <QPainter>
#include <QPointer>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <score_test/App.hpp>
#include <score_test/Events.hpp>

namespace
{
const QColor ground{40, 60, 30}, ink{230, 230, 230};

struct Header final : QGraphicsItem
{
  QRectF where{21., 4., 90., 14.};
  QString name{"Scene 2"};
  QPointer<Process::TextEditor> editor;

  Header() { setFlag(ItemIsFocusable); }
  QRectF boundingRect() const override { return {0., 0., 200., 22.}; }
  void paint(QPainter* p, const QStyleOptionGraphicsItem*, QWidget*) override
  {
    p->fillRect(boundingRect(), ground);
    p->setFont(score::Skin::instance().Medium8Pt);
    p->setPen(ink);
    if(editor && editor->isVisible())
      editor->draw(*p, where, ink);
    else
      score::drawTextIn(*p, where, Qt::AlignLeft, name);
  }
};

struct Fixture
{
  QGraphicsScene scene;
  QGraphicsView view{&scene};
  Header* header = new Header;
  std::optional<QString> done;

  Fixture()
  {
    scene.addItem(header);
    view.show();
    QEvent activate{QEvent::WindowActivate};
    QCoreApplication::sendEvent(&scene, &activate);
  }
  Process::TextEditor& edit()
  {
    Process::EditedText look;
    look.drawnByItem = true;
    header->editor = Process::editText(
        *header, header->where, header->name, [this](QString t) { done = t; }, look);
    return *header->editor;
  }
  QImage draw(double scale)
  {
    QImage img{
        (header->boundingRect().size() * scale).toSize(),
        QImage::Format_ARGB32_Premultiplied};
    QPainter p{&img};
    scene.render(&p, img.rect(), header->boundingRect());
    return img;
  }
  void key(int k, const QString& text = {}, Qt::KeyboardModifiers mods = {})
  {
    QKeyEvent ev{QEvent::KeyPress, k, mods, text};
    scene.sendEvent(header->editor, &ev);
  }
  void press(double x)
  {
    QGraphicsSceneMouseEvent ev{QEvent::GraphicsSceneMousePress};
    ev.setButton(Qt::LeftButton);
    ev.setButtons(Qt::LeftButton);
    ev.setPos({x, 10.});
    scene.sendEvent(header->editor, &ev);
  }
};
}

TEST_CASE("A name that is typed is drawn once, where it is", "[text][paint]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext&) {
    const double scale = GENERATE(1., 1.25, 2.);
    CAPTURE(scale);
    Fixture f;
    const auto before = f.draw(scale);
    auto& editor = f.edit();
    CHECK(editor.line().selectedText() == "Scene 2");
    CHECK(f.draw(scale) != before);
    // Without the caret and the selection, the picture is the same one
    editor.line().deselect();
    editor.line().setReadOnly(true);
    CHECK(f.draw(scale) == before);
    editor.line().setReadOnly(false);
    editor.line().end(false);
    const auto caret = f.draw(scale);
    const auto end = (f.header->where.x()
                      + QFontMetricsF{score::Skin::instance().Medium8Pt}.horizontalAdvance(
                          f.header->name))
                     * scale;
    int different = 0;
    for(int y = 0; y < caret.height(); y++)
      for(int x = 0; x < caret.width(); x++)
        if(caret.pixel(x, y) != before.pixel(x, y))
        {
          different++;
          CHECK(std::abs(x - end) <= 2. * scale);
        }
    CHECK(different > 8);
  });
}

TEST_CASE("A name that is typed ends with what is said", "[text]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext&) {
    Fixture f;
    f.edit();
    // All is selected at first
    f.key(Qt::Key_A, "a");
    f.key(Qt::Key_B, "b");
    CHECK(f.header->editor->line().text() == "ab");
    SECTION("Return")
    {
      f.key(Qt::Key_Return);
      score::test::run_events_for(30);
      CHECK(f.done == "ab");
    }
    SECTION("Escape")
    {
      f.key(Qt::Key_Escape);
      score::test::run_events_for(30);
      CHECK_FALSE(f.done);
    }
    SECTION("elsewhere")
    {
      f.header->setFocus();
      score::test::run_events_for(30);
      CHECK(f.done == "ab");
    }
    CHECK_FALSE(f.header->editor);
    CHECK(f.header->hasFocus());
  });
}

TEST_CASE("The caret goes where the mouse is, and stays in sight", "[text]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext&) {
    const auto& font = score::Skin::instance().Medium8Pt;
    Fixture f;
    auto& editor = f.edit();
    const double x = f.header->where.x();
    f.press(x + QFontMetricsF{font}.horizontalAdvance("Sce") + 1.);
    CHECK(editor.line().cursorPosition() == 3);
    CHECK_FALSE(editor.line().hasSelectedText());
    f.press(x - 5.);
    CHECK(editor.line().cursorPosition() == 0);

    // A long one goes to the left, and nothing of it leaves its place
    editor.line().setText(QString{60, 'W'});
    editor.line().end(false);
    const auto img = f.draw(1.);
    const auto& r = f.header->where;
    for(int px = 0; px < img.width(); px++)
      if(px < int(r.left()) - 1 || px >= int(r.right()))
        for(int py = 0; py < img.height(); py++)
          CHECK(img.pixel(px, py) == ground.rgb());
    f.press(r.right() - 1.);
    CHECK(editor.line().cursorPosition() >= 59);
    f.press(r.left() + 1.);
    CHECK(editor.line().cursorPosition() > 40);
  });
}

TEST_CASE("What an input method composes is seen in the name", "[text]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext&) {
    Fixture f;
    auto& editor = f.edit();
    editor.line().end(false);
    const auto before = f.draw(1.);
    QInputMethodEvent compose{"xx", {}};
    f.scene.sendEvent(&editor, &compose);
    CHECK(editor.line().text() == "Scene 2");
    CHECK(f.draw(1.) != before);
    QInputMethodEvent commit;
    commit.setCommitString("yz");
    f.scene.sendEvent(&editor, &commit);
    CHECK(editor.line().text() == "Scene 2yz");
  });
}
