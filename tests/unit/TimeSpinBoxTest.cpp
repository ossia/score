// The time spin box honours a minimum: 0 unless set, which is what every
// duration wants; a negative minimum lets it show and edit times before zero,
// e.g. a start offset delaying a process's content.
// In seconds it counts hours past a day: a start offset months into a data set.

#include <score/widgets/TimeMode.hpp>
#include <score/widgets/TimeSpinBox.hpp>

#include <ossia/detail/flicks.hpp>

#include <QApplication>
#include <QClipboard>
#include <QImage>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPointer>

#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>
#include <score_test/Events.hpp>
#include <score_test/Keyboard.hpp>

namespace
{
constexpr int64_t bar = 4 * ossia::quarter_duration<int64_t>;

constexpr int64_t ms = ossia::flicks_per_millisecond<int64_t>;
constexpr int64_t second = 1000 * ms;
constexpr int64_t minute = 60 * second;
constexpr int64_t hour = 60 * minute;

//! Drags vertically by `dy` pixels (down is negative) in the field at `x`:
//! bars or hours at 10, quarters or minutes at 80 in a 150 px box.
void drag_at(score::TimeSpinBox& box, double x, int dy)
{
  const QPointF at{x, 10.};
  const QPointF global = box.mapToGlobal(at);
  QMouseEvent press{QEvent::MouseButtonPress,
                    at,
                    global,
                    Qt::LeftButton,
                    Qt::LeftButton,
                    Qt::NoModifier};
  QApplication::sendEvent(&box, &press);
  QMouseEvent move{
      QEvent::MouseMove,
      at + QPointF{0., double(dy)},
      global + QPointF{0., double(dy)},
      Qt::NoButton,
      Qt::LeftButton,
      Qt::NoModifier};
  QApplication::sendEvent(&box, &move);
  QMouseEvent release{
      QEvent::MouseButtonRelease,
      at + QPointF{0., double(dy)},
      global + QPointF{0., double(dy)},
      Qt::LeftButton,
      Qt::NoButton,
      Qt::NoModifier};
  QApplication::sendEvent(&box, &release);
}

void drag_bars(score::TimeSpinBox& box, int dy)
{
  drag_at(box, 10., dy);
}

//! Types `text` as the double-click editor does, and answers what it showed.
QString type(score::TimeSpinBox& box, const QString& text)
{
  QMouseEvent dbl{
      QEvent::MouseButtonDblClick,
      QPointF{10., 10.},
      box.mapToGlobal(QPointF{10., 10.}),
      Qt::LeftButton,
      Qt::LeftButton,
      Qt::NoModifier};
  QApplication::sendEvent(&box, &dbl);
  auto* le = box.findChild<QLineEdit*>();
  REQUIRE(le);
  const QString shown = le->text();
  le->setText(text);
  score::test::keyClick(*le, Qt::Key_Return);
  delete le;
  return shown;
}

//! Opens the double-click editor
QLineEdit* open_editor(score::TimeSpinBox& box)
{
  QMouseEvent dbl{
      QEvent::MouseButtonDblClick,
      QPointF{10., 10.},
      box.mapToGlobal(QPointF{10., 10.}),
      Qt::LeftButton,
      Qt::LeftButton,
      Qt::NoModifier};
  QApplication::sendEvent(&box, &dbl);
  return box.findChild<QLineEdit*>();
}

//! What the double-click editor shows, left unchanged
std::string shown(score::TimeSpinBox& box)
{
  auto* le = open_editor(box);
  REQUIRE(le);
  const QString text = le->text();
  delete le;
  return text.toStdString();
}

//! Types `text` key by key over the selected text of the double-click editor,
//! then Return
void type_keys(score::TimeSpinBox& box, const QString& text)
{
  auto* le = open_editor(box);
  REQUIRE(le);
  REQUIRE(le->hasSelectedText());
  score::test::keyClicks(*le, text);
  score::test::keyClick(*le, Qt::Key_Return);
  delete le;
}

//! The application-wide time mode, put back to bars whatever happens
struct SecondsMode
{
  SecondsMode() { score::setGlobalTimeMode(score::TimeMode::Seconds); }
  ~SecondsMode() { score::setGlobalTimeMode(score::TimeMode::Bars); }
};
}

TEST_CASE("A time spin box stays at or above its minimum", "[widgets][time]")
{
  score::test::run_in_app([](const score::GUIApplicationContext&) {
    score::TimeSpinBox box;
    box.resize(150, 20);
    box.setTime(ossia::time_value{bar});

    // Dragged down ten bars: stops at 0
    drag_bars(box, 60);
    CHECK(box.time().impl == 0);

    // Typed negative, from a bar: 0
    box.setTime(ossia::time_value{bar});
    REQUIRE(box.time().impl == bar);
    type(box, "-2 . 0 . 0 . 00");
    CHECK(box.time().impl == 0);
  });
}

TEST_CASE("A negative minimum shows and edits times before zero", "[widgets][time]")
{
  score::test::run_in_app([](const score::GUIApplicationContext&) {
    score::TimeSpinBox box;
    box.resize(150, 20);
    box.setMinimumTime(ossia::time_value{-100 * bar});

    drag_bars(box, 60);
    CHECK(box.time().impl == -10 * bar);

    // Shown with its sign, and read back the same
    const QString shown = type(box, "-3 . 1 . 0 . 00");
    CHECK(shown.startsWith('-'));
    CHECK(box.time().impl == -(3 * bar + ossia::quarter_duration<int64_t>));

    // Below the minimum: the minimum
    type(box, "-500 . 0 . 0 . 00");
    CHECK(box.time().impl == -100 * bar);

    // A minimum above the time moves the time to it
    box.setMinimumTime(ossia::time_value{0});
    CHECK(box.time().impl == 0);
  });
}

TEST_CASE("In seconds, a time of a day or more is shown and typed", "[widgets][time]")
{
  score::test::run_in_app([](const score::GUIApplicationContext&) {
    SecondsMode seconds;
    score::TimeSpinBox box;
    box.resize(150, 20);
    box.show();

    // 18,015,200 s: 208 days 12 h 13 min 20 s, as hours
    const int64_t offset = 18'015'200 * second;
    box.setTime(ossia::time_value{offset});
    CHECK(shown(box) == "5004:13:20.000");
    CHECK(box.time().impl == offset);

    // Typed key by key
    box.setTime(ossia::time_value{0});
    type_keys(box, "5004:13:20.500");
    CHECK(box.time().impl == offset + 500 * ms);
    CHECK(shown(box) == "5004:13:20.500");

    type_keys(box, "24:00:00.000");
    CHECK(box.time().impl == 24 * hour);
    CHECK(shown(box) == "24:00:00.000");

    type_keys(box, "100:0:1");
    CHECK(box.time().impl == 100 * hour + second);

    // Under a day: as before
    box.setTime(ossia::time_value{hour + 2 * minute + 3 * second + 4 * ms});
    CHECK(shown(box) == "01:02:03.004");
    type_keys(box, "23:59:59.999");
    CHECK(box.time().impl == 24 * hour - ms);
    CHECK(shown(box) == "23:59:59.999");

    // Not a time: unchanged
    type_keys(box, "12:61:00.000");
    CHECK(box.time().impl == 24 * hour - ms);
    type_keys(box, "12:00");
    CHECK(box.time().impl == 24 * hour - ms);
    type_keys(box, "1x:00:00.000");
    CHECK(box.time().impl == 24 * hour - ms);

    // More hours than a time can hold: the maximum
    box.setMaximumTime(ossia::time_value{1000 * hour});
    type_keys(box, "999999999999999:00:00.000");
    CHECK(box.time().impl == 1000 * hour);
  });
}

TEST_CASE(
    "In seconds, the displayed text reads back as the same time", "[widgets][time]")
{
  score::test::run_in_app([](const score::GUIApplicationContext&) {
    SecondsMode seconds;
    score::TimeSpinBox box;
    box.resize(150, 20);
    box.setMinimumTime(ossia::time_value{-ossia::time_value::infinite_min});
    box.show();

    for(const int64_t t :
        {int64_t(0), 999 * ms, 59 * minute + 59 * second, 24 * hour - ms, 24 * hour,
         25 * hour + 30 * minute + 15 * second + 250 * ms, 18'015'200 * second,
         1000 * 24 * hour + 7 * ms, -30 * hour, -(5004 * hour + 13 * minute)})
    {
      box.setTime(ossia::time_value{t});
      const std::string text = shown(box);
      INFO(text);
      box.setTime(ossia::time_value{t == 0 ? hour : 0});
      type_keys(box, QString::fromStdString(text));
      CHECK(box.time().impl == t);
    }
  });
}

TEST_CASE("In seconds, a drag steps past a day", "[widgets][time]")
{
  score::test::run_in_app([](const score::GUIApplicationContext&) {
    SecondsMode seconds;
    score::TimeSpinBox box;
    box.resize(150, 20);
    box.show();

    // Two hours up from 23 h
    box.setTime(ossia::time_value{23 * hour});
    drag_at(box, 10., -12);
    CHECK(box.time().impl == 25 * hour);
    CHECK(shown(box) == "25:00:00.000");

    // Two minutes up from 47:59
    box.setTime(ossia::time_value{47 * hour + 59 * minute});
    drag_at(box, 80., -12);
    CHECK(box.time().impl == 48 * hour + minute);
    CHECK(shown(box) == "48:01:00.000");

    // And back under a day
    box.setTime(ossia::time_value{25 * hour});
    drag_at(box, 10., 12);
    CHECK(box.time().impl == 23 * hour);
    CHECK(shown(box) == "23:00:00.000");
  });
}

TEST_CASE("In seconds, a time past a day is copied and pasted", "[widgets][time]")
{
  score::test::run_in_app([](const score::GUIApplicationContext&) {
    SecondsMode seconds;
    score::TimeSpinBox from, to;
    from.resize(150, 20);
    to.resize(150, 20);
    from.show();
    to.show();

    const int64_t offset = 18'015'200 * second + 125 * ms;
    from.setTime(ossia::time_value{offset});
    {
      auto* le = open_editor(from);
      REQUIRE(le);
      score::test::keyClick(*le, Qt::Key_C, Qt::ControlModifier);
      delete le;
    }
    CHECK(QGuiApplication::clipboard()->text().toStdString() == "5004:13:20.125");

    {
      auto* le = open_editor(to);
      REQUIRE(le);
      score::test::keyClick(*le, Qt::Key_V, Qt::ControlModifier);
      score::test::keyClick(*le, Qt::Key_Return);
      delete le;
    }
    CHECK(to.time().impl == offset);
    CHECK(from.time().impl == offset);
  });
}

TEST_CASE("The editor of a time has the keyboard", "[widgets][time]")
{
  score::test::run_in_app([](const score::GUIApplicationContext&) {
    score::TimeSpinBox box;
    box.resize(150, 20);
    box.show();
    box.activateWindow();
    QApplication::processEvents();
    auto* le = open_editor(box);
    REQUIRE(le);
    CHECK(box.focusWidget() == le);
    delete le;
  });
}

TEST_CASE("Leaving the editor of a time without typing changes nothing", "[widgets][time]")
{
  score::test::run_in_app([](const score::GUIApplicationContext&) {
    struct RestoreMode
    {
      ~RestoreMode() { score::setGlobalTimeMode(score::TimeMode::Bars); }
    } restore;

    QWidget window;
    auto* box = new score::TimeSpinBox{&window};
    box->setGeometry(0, 0, 150, 20);
    box->setMinimumTime(ossia::time_value{-ossia::time_value::infinite_min});
    auto* other = new QLineEdit{&window};
    other->setGeometry(0, 30, 150, 20);
    window.show();
    window.activateWindow();
    REQUIRE(score::test::wait_until([&] { return window.isActiveWindow(); }, 2000));

    int sent = 0;
    QObject::connect(box, &score::TimeSpinBox::timeChanged, &window, [&] { sent++; });
    QObject::connect(box, &score::TimeSpinBox::editingFinished, &window, [&] { sent++; });

    const auto closed = [&] {
      QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
      return box->findChild<QLineEdit*>() == nullptr;
    };

    for(const auto mode :
        {score::TimeMode::Bars, score::TimeMode::Seconds, score::TimeMode::Flicks})
    {
      score::setGlobalTimeMode(mode);
      for(const int64_t t :
          {1001 * ms, 1000 * ms + ms / 2, 7 * hour + 12'345'679, -(1001 * ms + 1),
           18'015'200 * second + 1, int64_t(1)})
      {
        INFO("mode " << int(mode) << ", " << t << " flicks");
        sent = 0;
        box->setTime(ossia::time_value{t});
        const auto unchanged = [&] { return box->time().impl == t && sent == 0; };

        // To another field, as a click there does
        QPointer le = open_editor(*box);
        REQUIRE(le);
        REQUIRE(QApplication::focusWidget() == le);
        other->setFocus(Qt::MouseFocusReason);
        CHECK(unchanged());
        CHECK(closed());

        for(const auto key : {Qt::Key_Tab, Qt::Key_Return, Qt::Key_Enter})
        {
          INFO("key " << int(key));
          le = open_editor(*box);
          REQUIRE(le);
          score::test::keyClick(*le, key);
          CHECK(unchanged());
          CHECK(closed());
        }

        // Escape, then a click elsewhere
        le = open_editor(*box);
        REQUIRE(le);
        score::test::keyClick(*le, Qt::Key_Escape);
        CHECK(unchanged());
        other->setFocus(Qt::MouseFocusReason);
        CHECK(unchanged());
        CHECK(closed());

        // To another window and back
        {
          le = open_editor(*box);
          REQUIRE(le);
          QWidget elsewhere;
          elsewhere.show();
          elsewhere.activateWindow();
          REQUIRE(score::test::wait_until(
              [&] { return elsewhere.isActiveWindow(); }, 2000));
          CHECK(unchanged());
        }
        window.activateWindow();
        REQUIRE(
            score::test::wait_until([&] { return window.isActiveWindow(); }, 2000));
        other->setFocus(Qt::MouseFocusReason);
        CHECK(unchanged());
        CHECK(closed());

        // Typed, then put back
        le = open_editor(*box);
        REQUIRE(le);
        const QString shown = le->text();
        score::test::keyClicks(*le, "1");
        le->selectAll();
        score::test::keyClicks(*le, shown);
        score::test::keyClick(*le, Qt::Key_Return);
        CHECK(unchanged());
        CHECK(closed());

        // The time or the mode changes meanwhile
        le = open_editor(*box);
        REQUIRE(le);
        box->setTime(ossia::time_value{t + 1});
        score::setGlobalTimeMode(
            mode == score::TimeMode::Bars ? score::TimeMode::Seconds
                                          : score::TimeMode::Bars);
        other->setFocus(Qt::MouseFocusReason);
        CHECK(box->time().impl == t + 1);
        CHECK(sent == 0);
        CHECK(closed());
        score::setGlobalTimeMode(mode);
      }
    }

    // The field deleted with its editor open
    REQUIRE(open_editor(*box));
    delete box;
    CHECK(sent == 0);
  });
}

TEST_CASE("A click on a time changes and sends nothing", "[widgets][time]")
{
  score::test::run_in_app([](const score::GUIApplicationContext&) {
    struct RestoreMode
    {
      ~RestoreMode() { score::setGlobalTimeMode(score::TimeMode::Bars); }
    } restore;
    score::TimeSpinBox box;
    box.resize(150, 20);
    box.show();
    int sent = 0;
    QObject::connect(&box, &score::TimeSpinBox::timeChanged, &box, [&] { sent++; });
    QObject::connect(&box, &score::TimeSpinBox::editingFinished, &box, [&] { sent++; });

    const auto mouse = [&](QEvent::Type type, double dy = 0.) {
      const bool move = type == QEvent::MouseMove;
      const QPointF at{80., 10. + dy};
      QMouseEvent ev{
          type,
          at,
          box.mapToGlobal(at),
          move ? Qt::NoButton : Qt::LeftButton,
          type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton,
          Qt::NoModifier};
      QApplication::sendEvent(&box, &ev);
    };

    // Past 2^53 flicks, where a double does not hold them all
    const int64_t t = 18'015'200 * second + 1;
    for(const auto mode :
        {score::TimeMode::Bars, score::TimeMode::Seconds, score::TimeMode::Flicks})
    {
      INFO("mode " << int(mode));
      score::setGlobalTimeMode(mode);
      box.setTime(ossia::time_value{t});
      sent = 0;

      mouse(QEvent::MouseButtonPress);
      mouse(QEvent::MouseButtonRelease);
      CHECK(box.time().impl == t);
      CHECK(sent == 0);

      // A double click whose second press moves
      mouse(QEvent::MouseButtonDblClick);
      mouse(QEvent::MouseMove, -30.);
      mouse(QEvent::MouseButtonRelease, -30.);
      CHECK(box.time().impl == t);
      CHECK(sent == 0);
      delete box.findChild<QLineEdit*>();
    }

    // A drag back to where it began still ends its edit
    score::setGlobalTimeMode(score::TimeMode::Seconds);
    box.setTime(ossia::time_value{hour});
    int finished = 0;
    QObject::connect(
        &box, &score::TimeSpinBox::editingFinished, &box, [&] { finished++; });
    mouse(QEvent::MouseButtonPress);
    mouse(QEvent::MouseMove, -12.);
    CHECK(box.time().impl == hour + 2 * minute);
    mouse(QEvent::MouseMove, 0.);
    mouse(QEvent::MouseButtonRelease, 0.);
    CHECK(box.time().impl == hour);
    CHECK(finished == 1);
  });
}

TEST_CASE("A box for several times only takes what is typed", "[widgets][time]")
{
  score::test::run_in_app([](const score::GUIApplicationContext&) {
    score::TimeSpinBox box;
    box.resize(150, 20);
    box.show();
    box.setTime(ossia::time_value{bar});
    box.setPlaceholder("Mixed");
    int edited = 0;
    QObject::connect(&box, &score::TimeSpinBox::timeChanged, &box, [&] { edited++; });
    CHECK(shown(box) == "");
    type(box, "");
    CHECK(edited == 0);
    CHECK(box.hasPlaceholder());
    type(box, "1.0.0.00");
    CHECK(edited == 1);
    CHECK(box.time().impl == bar);
    CHECK_FALSE(box.hasPlaceholder());
    box.setPlaceholder("Mixed");
    drag_bars(box, -20);
    CHECK_FALSE(box.hasPlaceholder());
  });
}

TEST_CASE("The time spin box's digits are in the middle of its field", "[widgets]")
{
  score::test::run_in_app([](const score::GUIApplicationContext&) {
    for(int px : {11, 13, 16})
    {
      INFO(px << " px");
      score::TimeSpinBox box;
      QFont f = box.font();
      f.setPixelSize(px);
      box.setFont(f);
      box.resize(150, std::max(20, px + 9));
      box.setTime(ossia::time_value{8 * bar});
      const QImage img = box.grab().toImage();
      // The rows the digits cover, in the right half where they are
      const QRgb bg = img.pixel(4, img.height() / 2);
      int top = -1, bottom = -1;
      for(int y = 3; y < img.height() - 3; y++)
        for(int x = img.width() / 2; x < img.width() - 6; x++)
          if(qGray(img.pixel(x, y)) > qGray(bg) + 60)
          {
            if(top < 0)
              top = y;
            bottom = y;
            break;
          }
      REQUIRE(top >= 0);
      // As much room above them as below, to a pixel
      const int above = top, below = img.height() - 1 - bottom;
      CHECK(std::abs(above - below) <= 1);
    }
  });
}

TEST_CASE("The time spin box's fields are evenly spaced in any font", "[widgets]")
{
  score::test::run_in_app([](const score::GUIApplicationContext&) {
    for(int px : {11, 13})
    {
      INFO(px << " px");
      score::TimeSpinBox box;
      QFont f = box.font();
      f.setPixelSize(px);
      box.setFont(f);
      box.resize(150, 22);
      box.setTime(ossia::time_value{8 * bar});
      const QImage img = box.grab().toImage();
      const QRgb bg = img.pixel(4, img.height() / 2);
      // Columns with ink, right of the middle where the time is
      std::vector<bool> ink(img.width());
      for(int x = img.width() / 3; x < img.width() - 3; x++)
        for(int y = 3; y < img.height() - 3; y++)
          if(qGray(img.pixel(x, y)) > qGray(bg) + 60)
            ink[x] = true;
      // Runs of ink apart by at least three columns: fields and dots, not
      // the digits of one field
      std::vector<int> gaps;
      int runs = 0, last = -1;
      for(int x = 0; x < int(ink.size()); x++)
        if(ink[x])
        {
          if(last < 0 || x - last > 3)
          {
            if(last >= 0)
              gaps.push_back(x - last - 1);
            runs++;
          }
          last = x;
        }
      {
        std::string g;
        for(int v : gaps)
          g += std::to_string(v) + " ";
        INFO("gaps " << g);
        // 8 . 0 . 0 . 00: each dot apart from the fields on both sides
        CHECK(runs == 7);
      }
      REQUIRE(!gaps.empty());
      const auto [lo, hi] = std::minmax_element(gaps.begin(), gaps.end());
      CHECK(*hi - *lo <= 2);
    }
  });
}
