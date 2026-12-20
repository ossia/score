// The window's surfaces, from a skin's palette: chrome, header bands, panes in
// that order of depth, and lines that stand out from the panes, whether the
// skin is dark or light. A checked flat tool button that picks one of several
// sits on a tile, a toggle does not; splitter handles are thin.

#include <score/widgets/ApplicationStyle.hpp>

#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QImage>
#include <QPainter>
#include <QPalette>
#include <QStyleOptionToolButton>
#include <QToolButton>

#include <catch2/catch_test_macros.hpp>

#include <cmath>

namespace
{
QPalette paletteWith(QColor window, QColor orange)
{
  QPalette p;
  p.setColor(QPalette::Window, window);
  p.setColor(QPalette::Light, orange);
  return p;
}
}

TEST_CASE("Surfaces keep their order on dark and light skins", "[style]")
{
  for(QColor window : {QColor{"#222222"}, QColor{"#eff1f5"}})
  {
    INFO(window.name().toStdString());
    const auto s = score::surfaces(paletteWith(window, QColor{"#f6a019"}));
    const bool dark = window.lightnessF() < 0.5;
    CHECK(s.panel == window);
    // Further from the pane: the chrome, then the header bands
    CHECK(s.chrome.lightness() < s.header.lightness());
    CHECK(s.header.lightness() < s.panel.lightness());
    // The lines stand out against the pane, towards the text
    if(dark)
      CHECK(s.divider.lightness() > s.panel.lightness());
    else
      CHECK(s.divider.lightness() < s.panel.lightness());
  }
}

TEST_CASE("A checked choice sits on an orange tile, not a toggle", "[style]")
{
  int argc = 1;
  char arg0[] = "test";
  char* argv[] = {arg0, nullptr};
  QApplication app{argc, argv};
  score::ApplicationStyle style;

  // One of several tools, and a setting toggled on its own
  QActionGroup group{nullptr};
  group.setExclusive(true);
  QAction tool{"Tool"};
  tool.setCheckable(true);
  group.addAction(&tool);
  QToolButton choice;
  choice.setDefaultAction(&tool);
  QAction setting{"Setting"};
  setting.setCheckable(true);
  QToolButton toggle;
  toggle.setDefaultAction(&setting);

  QImage img{32, 32, QImage::Format_ARGB32};
  const auto draw = [&](QStyle::State extra, const QWidget* w) {
    img.fill(Qt::black);
    QPainter p{&img};
    QStyleOptionToolButton opt;
    opt.rect = img.rect();
    opt.palette = paletteWith(QColor{"#222222"}, QColor{"#f6a019"});
    opt.state = QStyle::State_Enabled | QStyle::State_AutoRaise | extra;
    style.drawPrimitive(QStyle::PE_PanelButtonTool, &opt, &p, w);
    return img.pixelColor(16, 16);
  };
  const auto orange = [](QColor c) { return c.red() > c.blue() + 20 && c.red() > 20; };

  CHECK(orange(draw(QStyle::State_On, &choice)));
  // Unchecked, or a toggle: not the orange tile, whatever the base style draws
  CHECK(!orange(draw(QStyle::State_Off, &choice)));
  CHECK(!orange(draw(QStyle::State_On, &toggle)));
}

TEST_CASE("Splitter handles are thin", "[style]")
{
  score::ApplicationStyle style;
  CHECK(style.pixelMetric(QStyle::PM_SplitterWidth) <= 3);
}
