// The window's surfaces, from a skin's palette: chrome, header bands, panes in
// that order of depth, and lines that stand out from the panes, whether the
// skin is dark or light. A checked flat tool button that picks one of several
// sits on a tile of the skin's accent, a toggle that is on on a quieter one,
// and the mouse gets a neutral tile; splitter handles are thin. The fields
// show the accent only with the focus, check boxes are filled with it, the
// keyboard's focus shows, and the icons drawn in score's colours take the
// skin's. In every skin the selections, the edges and the accent's glyphs
// read. A combo box's list drops below its field, menus keep their edge
// and tables' column names stand apart from their edges.

#include <score/widgets/ApplicationStyle.hpp>
#include <score/widgets/Pixmap.hpp>
#include <score/widgets/SetIcons.hpp>

#include <phantom/phantomstyle.h>

#include <QAction>
#include <QActionGroup>
#include <QAbstractItemView>
#include <QApplication>
#include <QComboBox>
#include <QScrollBar>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QListView>
#include <QFontMetrics>
#include <QImage>
#include <QPainter>
#include <QPalette>
#include <QPixmap>
#include <QPixmapCache>
#include <QStyleOption>
#include <QStyleOptionButton>
#include <QStyleOptionFrame>
#include <QStyleOptionHeader>
#include <QStyleOptionSlider>
#include <QStyleOptionToolButton>
#include <QStyledItemDelegate>
#include <QToolButton>

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <functional>
#include <limits>
#include <tuple>

namespace
{
QPalette paletteWith(QColor window, QColor accent)
{
  QPalette p;
  p.setColor(QPalette::Window, window);
#if QT_VERSION >= QT_VERSION_CHECK(6, 6, 0)
  p.setColor(QPalette::Accent, accent);
#endif
  // As the skins store it: translucent, for the selections
  accent.setAlpha(144);
  p.setColor(QPalette::Highlight, accent);
  return p;
}

//! A light skin, with a teal accent
QPalette lightSkin()
{
  QPalette p = paletteWith(QColor{"#eff1f5"}, QColor{"#179299"});
  p.setColor(QPalette::Base, QColor{"#ffffff"});
  p.setColor(QPalette::Text, QColor{"#4c4f69"});
  p.setColor(QPalette::ButtonText, QColor{"#4c4f69"});
  return p;
}

bool near(QColor a, QColor b, int tolerance = 12)
{
  return std::abs(a.red() - b.red()) <= tolerance
         && std::abs(a.green() - b.green()) <= tolerance
         && std::abs(a.blue() - b.blue()) <= tolerance;
}

//! A skin's palette, as its file names it
QPalette skinPalette(const QString& file)
{
  QFile f{file};
  REQUIRE(f.open(QIODevice::ReadOnly));
  const auto spec = QJsonDocument::fromJson(f.readAll()).object()["palette"].toObject();
  QPalette p;
  const std::pair<const char*, QPalette::ColorRole> roles[]{
      {"Window", QPalette::Window},
      {"WindowText", QPalette::WindowText},
      {"Base", QPalette::Base},
      {"Text", QPalette::Text},
      {"Button", QPalette::Button},
      {"ButtonText", QPalette::ButtonText},
      {"Highlight", QPalette::Highlight},
      {"HighlightedText", QPalette::HighlightedText},
#if QT_VERSION >= QT_VERSION_CHECK(6, 6, 0)
      {"Accent", QPalette::Accent},
#endif
  };
  for(auto [key, role] : roles)
  {
    const auto a = spec[QLatin1String(key)].toArray();
    if(a.size() >= 3)
      p.setColor(role, QColor(a[0].toInt(), a[1].toInt(), a[2].toInt(), a.size() > 3 ? a[3].toInt() : 255));
  }
  return p;
}

struct App
{
  int argc = 1;
  char arg0[5] = "test";
  char* argv[2] = {arg0, nullptr};
  QApplication app{argc, argv};
};
}

TEST_CASE("The accent is the skin's, opaque", "[style]")
{
  const QPalette p = lightSkin();
  const QColor acc = score::accent(p);
  CHECK(acc.alpha() == 255);
  CHECK(near(acc, QColor{"#179299"}, 1));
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

TEST_CASE("What is on sits on one tile, a choice as a setting", "[style]")
{
  int argc = 1;
  char arg0[] = "test";
  char* argv[] = {arg0, nullptr};
  QApplication app{argc, argv};
  score::ApplicationStyle style{new PhantomStyle};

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

  const QColor chosen = draw(QStyle::State_On, &choice);
  CHECK(orange(chosen));
  // Unchecked: no tile, whatever the base style draws
  CHECK(!orange(draw(QStyle::State_Off, &choice)));
  CHECK(!orange(draw(QStyle::State_Off, &toggle)));
  CHECK(draw(QStyle::State_On, &toggle) == chosen);
  for(const auto* w : {&choice, &toggle})
  {
    CHECK(draw(QStyle::State_On | QStyle::State_MouseOver, w) == chosen);
    const auto pressed = draw(QStyle::State_On | QStyle::State_Sunken, w);
    CHECK(pressed == draw(QStyle::State_Sunken, w));
    CHECK(!orange(pressed));
  }
}

TEST_CASE("A field shows the accent only with the focus", "[style]")
{
  App app;
  score::ApplicationStyle style{new PhantomStyle};
  QImage img{60, 24, QImage::Format_ARGB32};
  const QPalette pal = lightSkin();
  const auto edgeOf = [&](QStyle::State extra) {
    img.fill(Qt::black);
    QPainter p{&img};
    QStyleOptionFrame opt;
    opt.rect = img.rect();
    opt.palette = pal;
    opt.lineWidth = 1;
    opt.state = QStyle::State_Enabled | extra;
    style.drawPrimitive(QStyle::PE_PanelLineEdit, &opt, &p, nullptr);
    // The middle of the top edge
    return img.pixelColor(30, 0);
  };
  const QColor focused = edgeOf(QStyle::State_HasFocus);
  const QColor quiet = edgeOf({});
  CHECK(near(focused, score::accent(pal), 40));
  CHECK(!near(quiet, score::accent(pal), 40));
  // Unfocused, the edge is a neutral step from the field, not black or the text
  CHECK(quiet.lightness() < pal.color(QPalette::Base).lightness());
  CHECK(quiet.lightness() > pal.color(QPalette::Text).lightness());
}

TEST_CASE("A checked box is filled with the accent", "[style]")
{
  App app;
  score::ApplicationStyle style{new PhantomStyle};
  QImage img{16, 16, QImage::Format_ARGB32};
  const QPalette pal = lightSkin();
  const auto centreOf = [&](QStyle::State state) {
    img.fill(Qt::black);
    QPainter p{&img};
    QStyleOptionButton opt;
    opt.rect = img.rect();
    opt.palette = pal;
    opt.state = QStyle::State_Enabled | state;
    style.drawPrimitive(QStyle::PE_IndicatorCheckBox, &opt, &p, nullptr);
    // Beside the tick, inside the box
    return img.pixelColor(4, 11);
  };
  CHECK(near(centreOf(QStyle::State_On), score::accent(pal)));
  // Off: a step off the pane, not a hole of the field colour
  CHECK(!near(centreOf(QStyle::State_Off), score::accent(pal)));
  CHECK(near(centreOf(QStyle::State_Off), pal.color(QPalette::Window), 24));
}

TEST_CASE("The keyboard's focus shows, the mouse's does not", "[style]")
{
  App app;
  score::ApplicationStyle style{new PhantomStyle};
  QImage img{40, 20, QImage::Format_ARGB32};
  const QPalette pal = lightSkin();
  const auto drawn = [&](QStyle::State state) {
    img.fill(Qt::black);
    QPainter p{&img};
    QStyleOptionFocusRect opt;
    opt.rect = img.rect().adjusted(4, 4, -4, -4);
    opt.palette = pal;
    opt.state = QStyle::State_Enabled | QStyle::State_HasFocus | state;
    style.drawPrimitive(QStyle::PE_FrameFocusRect, &opt, &p, nullptr);
    p.end();
    // Anywhere on the contour
    for(int x = 0; x < img.width(); x++)
      for(int y = 0; y < img.height(); y++)
        if(near(img.pixelColor(x, y), score::accent(pal), 40))
          return true;
    return false;
  };
  CHECK(drawn(QStyle::State_KeyboardFocusChange));
  CHECK(!drawn({}));
}

TEST_CASE("The mouse's tile is quieter than the chosen one", "[style]")
{
  App app;
  score::ApplicationStyle style{new PhantomStyle};
  QActionGroup group{nullptr};
  group.setExclusive(true);
  QAction tool{"Tool"};
  tool.setCheckable(true);
  group.addAction(&tool);
  QToolButton choice;
  choice.setDefaultAction(&tool);
  QToolButton other;

  for(const QPalette& pal :
      {paletteWith(QColor{"#222222"}, QColor{"#c58014"}), lightSkin()})
  {
    const QColor bg = pal.color(QPalette::Window);
    QImage img{32, 32, QImage::Format_ARGB32};
    const auto tile = [&](QStyle::State extra, const QWidget* w) {
      img.fill(bg);
      QPainter p{&img};
      QStyleOptionToolButton opt;
      opt.rect = img.rect();
      opt.palette = pal;
      opt.state = QStyle::State_Enabled | QStyle::State_AutoRaise | extra;
      style.drawPrimitive(QStyle::PE_PanelButtonTool, &opt, &p, w);
      return img.pixelColor(16, 16);
    };
    const QColor chosen = tile(QStyle::State_On, &choice);
    const QColor hover = tile(QStyle::State_MouseOver, &other);
    // A tile, neutral, and closer to the pane than the chosen one
    CHECK(hover != bg);
    CHECK(std::abs(hover.hslSaturation() - bg.hslSaturation()) < 30);
    CHECK(score::contrast(hover, bg) < score::contrast(chosen, bg) + 0.05);
  }
}

TEST_CASE("Icons in score's colours take the skin's", "[style]")
{
  App app;
  // score's on orange and off grey, side by side
  QPixmap pm{2, 1};
  {
    QImage img{2, 1, QImage::Format_ARGB32};
    img.setPixelColor(0, 0, QColor{"#f6a019"});
    img.setPixelColor(1, 0, QColor{"#f0f0f0"});
    pm = QPixmap::fromImage(img);
  }
  QIcon base;
  base.addPixmap(pm);

  const QPalette pal = lightSkin();
  QApplication::setPalette(pal);
  const QImage out = tintedIcon(base).pixmap(QSize{2, 1}, 1.).toImage();
  // The orange becomes the accent, darkened until it reads on the window; the
  // off grey the text: dark on a light skin
  CHECK(near(out.pixelColor(0, 0), score::accentInk(pal), 2));
  CHECK(score::contrast(out.pixelColor(0, 0), pal.color(QPalette::Window)) >= 3.);
  CHECK(near(out.pixelColor(1, 0), pal.color(QPalette::ButtonText), 2));

  // Under the mouse, as at rest: not the hover raster's orange tile
  QIcon withHover;
  QImage hoverImg{2, 1, QImage::Format_ARGB32};
  hoverImg.fill(QColor{"#f6a019"});
  withHover.addPixmap(pm, QIcon::Normal);
  withHover.addPixmap(QPixmap::fromImage(hoverImg), QIcon::Active);
  const QImage hovered
      = tintedIcon(withHover).pixmap(QSize{2, 1}, QIcon::Active).toImage();
  CHECK(near(hovered.pixelColor(1, 0), pal.color(QPalette::ButtonText), 2));
}

TEST_CASE("Contrast and readable colours", "[style]")
{
  CHECK(std::abs(score::contrast(Qt::black, Qt::white) - 21.) < 0.01);
  CHECK(std::abs(score::contrast(QColor{"#777777"}, QColor{"#777777"}) - 1.) < 0.01);
  // Moved until it reads, in its own hue
  const QColor teal{"#2aa198"}, cream{"#fdf6e3"};
  const QColor r = score::readable(teal, cream, 4.5);
  CHECK(score::contrast(r, cream) >= 4.5);
  CHECK(std::abs(r.hslHue() - teal.hslHue()) <= 3);
  // Already readable: unchanged
  CHECK(score::readable(Qt::black, Qt::white, 4.5) == QColor{Qt::black});
}

TEST_CASE("Every skin's selections, edges and accent read", "[style]")
{
  const QDir dir{QStringLiteral(SCORE_TEST_SKIN_DIR)};
  const auto files = dir.entryList({QStringLiteral("*.json")}, QDir::Files);
  REQUIRE(files.size() > 10);
  for(const QString& file : files)
  {
    INFO(file.toStdString());
    const QPalette pal = skinPalette(dir.filePath(file));
    const QColor base = pal.color(QPalette::Base);
    const QColor window = pal.color(QPalette::Window);

    // Selected rows, in lists and in menus
    const auto rows = score::selection(pal, base);
    CHECK(score::contrast(rows.ink, rows.fill) >= 4.5);
    CHECK(rows.fill != base);
    const auto s = score::surfaces(pal);
    const auto items = score::selection(pal, s.popup);
    CHECK(score::contrast(items.ink, items.fill) >= 4.5);
    // A menu stands out from the pane it opens over
    CHECK(score::contrast(s.popupEdge, window) >= 1.4);
    // The panes, their header bands and the chrome: apart on a near-black
    // skin too
    if(window.lightnessF() < 0.5)
    {
      // As far apart as the default skin's: #1e1e1e, #151515, #0f0f0f
      CHECK(score::contrast(s.panel, s.header) >= 1.09);
      CHECK(score::contrast(s.header, s.chrome) >= 1.04);
    }

    // The resting edge of the fields: seen against the field and the pane
    const QColor edge = score::quietEdge(pal);
    CHECK(score::contrast(edge, base) >= 1.3);
    CHECK(score::contrast(edge, window) >= 1.3);

    // A glyph in the accent reads on the window
    CHECK(score::contrast(score::accentInk(pal), window) >= 3.);
  }
}

TEST_CASE("An icon is reduced once for each scale of the screen", "[style]")
{
  App app;
  const auto icon = [](QColor c) {
    QPixmap pix{32, 32};
    pix.fill(Qt::transparent);
    pix.setDevicePixelRatio(2.);
    QPainter p{&pix};
    p.setPen(QPen{c, 1.5});
    p.drawEllipse(QRectF{2., 2., 11., 11.});
    return pix;
  };
  const auto painted = [](const QPixmap& pix, double ratio) {
    QImage img{QSize{16, 16} * ratio, QImage::Format_ARGB32_Premultiplied};
    img.setDevicePixelRatio(ratio);
    img.fill(Qt::black);
    QPainter p{&img};
    score::drawIcon(p, {}, pix);
    return img;
  };
  const auto expected = [](const QPixmap& pix) {
    auto small = pix.scaled(16, 16, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    small.setDevicePixelRatio(1.);
    QImage img{16, 16, QImage::Format_ARGB32_Premultiplied};
    img.fill(Qt::black);
    QPainter p{&img};
    p.drawPixmap(0, 0, small);
    return img;
  };

  const auto red = icon(Qt::red), green = icon(Qt::green);
  REQUIRE(expected(red) != expected(green));
  for(int i = 0; i < 3; i++)
  {
    CHECK(painted(red, 1.) == expected(red));
    CHECK(painted(green, 1.) == expected(green));
    CHECK(painted(red, 2.) != painted(green, 2.));
    if(i == 1)
      QPixmapCache::clear();
  }

  auto changed = red;
  changed.fill(Qt::blue);
  CHECK(painted(changed, 1.) == expected(changed));
  CHECK(painted(red, 1.) == expected(red));
}

TEST_CASE("The default skin's icons stay as drawn", "[style]")
{
  App app;
  // Its on orange, off grey, disabled grey and hover black
  const QColor drawn[] = {QColor{"#f6a019"}, QColor{"#f0f0f0"}, QColor{"#808080"}, QColor{"#000000"}};
  QImage img{4, 1, QImage::Format_ARGB32};
  for(int i = 0; i < 4; i++)
    img.setPixelColor(i, 0, drawn[i]);
  QIcon base;
  base.addPixmap(QPixmap::fromImage(img));

  // The default skin: its accent is its orange, its button text the off grey
  QPalette pal = paletteWith(QColor{"#222222"}, QColor{"#c58014"});
  pal.setColor(QPalette::ButtonText, QColor{"#f0f0f0"});
  QApplication::setPalette(pal);
  const QImage out = tintedIcon(base).pixmap(QSize{4, 1}, 1.).toImage();
  CHECK(near(out.pixelColor(0, 0), QColor{"#c58014"}, 2));
  for(int i = 1; i < 4; i++)
    CHECK(near(out.pixelColor(i, 0), drawn[i], 3));
}

TEST_CASE("A combo box's list drops below its field, in a menu's rows", "[style]")
{
  App app;
  // The widgets take the application's style: QApplication owns it
  QApplication::setStyle(new score::ApplicationStyle{new PhantomStyle});
  QWidget window;
  window.resize(300, 400);
  QComboBox combo{&window};
  combo.addItems({"Never", "Always", "Contains", "Pulse"});
  combo.setCurrentIndex(1);
  combo.setGeometry(10, 40, 80, combo.sizeHint().height());
  window.show();
  QApplication::processEvents();
  // A custom delegate is kept; Qt's own is replaced by one drawing menu rows
  CHECK(QByteArrayView{combo.itemDelegate()->metaObject()->className()}
        != QByteArrayView{"QComboBoxDelegate"});
  CHECK(QByteArrayView{combo.itemDelegate()->metaObject()->className()}
        != QByteArrayView{"QComboMenuDelegate"});

  combo.showPopup();
  QApplication::processEvents();
  auto list = combo.view()->window();
  REQUIRE(list != &window);
  REQUIRE(list->isVisible());
  // Under the field, not over it, and wide enough for the rows' ticks
  CHECK(list->geometry().top() >= combo.mapToGlobal(QPoint{0, combo.height()}).y() - 1);
  CHECK(list->width() >= combo.width());
  CHECK(combo.view()->viewport()->width() >= combo.view()->sizeHintForColumn(0));
  CHECK(!combo.view()->horizontalScrollBar()->isVisible());
  // Rows as a menu's: a little apart
  const QFontMetrics fm{combo.font()};
  CHECK(combo.view()->visualRect(combo.model()->index(0, 0)).height() >= fm.height() + 4);
  combo.hidePopup();
  // A short list: one column
  CHECK(combo.maxVisibleItems() == combo.count());

  // Under a field wider than its texts: the rows go from side to side, on
  // the same colour as what is around them
  combo.resize(240, combo.height());
  // Not the first row, which is on its own tile when chosen
  combo.setCurrentIndex(1);
  combo.showPopup();
  QApplication::processEvents();
  {
    const auto viewport = combo.view()->viewport();
    const QRect row = combo.view()->visualRect(combo.model()->index(2, 0));
    CHECK(viewport->width() - row.width() <= 1);
    const QImage img = list->grab().toImage();
    // As many pixels as the screen has
    const auto at = [&](int x, int y) {
      const double dpr = img.devicePixelRatio();
      return img.pixelColor(int(x * dpr), int(y * dpr));
    };
    const int w = list->width(), h = list->height();
    const QPoint inRow
        = viewport->mapTo(list, QPoint{row.right() - 2, row.center().y()});
    const QColor surface = at(inRow.x(), inRow.y());
    // Above the first row, below the last and beside them
    CHECK(at(w / 2, 2) == surface);
    CHECK(at(w / 2, h - 3) == surface);
    CHECK(at(w - 3, inRow.y()) == surface);
    // In front of the window
    CHECK(surface != window.palette().color(QPalette::Window));
  }
  combo.hidePopup();

  // A long one, in the room it is given: in columns, all of it shown
  QComboBox longer{&window};
  for(int i = 0; i < 45; i++)
    longer.addItem(QStringLiteral("Waveshape %1").arg(i));
  longer.setProperty(score::comboListRoom, QSize{1500, 300});
  longer.setGeometry(10, 80, 120, longer.sizeHint().height());
  longer.show();
  QApplication::processEvents();
  longer.showPopup();
  QApplication::processEvents();
  auto longList = longer.view()->window();
  REQUIRE(longList->isVisible());
  CHECK(longList->height() <= 300);
  CHECK(longList->width() <= 1500);
  const int rows = longer.maxVisibleItems();
  CHECK(rows < 45);
  CHECK(longList->width() >= 2 * longer.view()->sizeHintForColumn(0));
  // Nothing past the edges: every entry is in view
  for(int i = 0; i < 45; i++)
  {
    const QRect r = longer.view()->visualRect(longer.model()->index(i, 0));
    INFO("entry " << i);
    CHECK(longer.view()->viewport()->rect().contains(r));
  }
  longer.hidePopup();

  // Under a wide field: as many rows as under a narrow one with the same
  // room, the columns widened to it, with no empty band at the right
  QComboBox wide{&window};
  for(int i = 0; i < 45; i++)
    wide.addItem(QStringLiteral("Waveshape %1").arg(i));
  wide.setProperty(score::comboListRoom, QSize{1500, 600});
  wide.setGeometry(10, 120, 900, wide.sizeHint().height());
  wide.show();
  QApplication::processEvents();
  wide.showPopup();
  QApplication::processEvents();
  auto wideList = wide.view()->window();
  REQUIRE(wideList->isVisible());
  // 45 entries, 20 to a column at most: 3 columns of 15
  CHECK(wide.maxVisibleItems() == 15);
  int right = 0;
  for(int i = 0; i < 45; i++)
  {
    const QRect r = wide.view()->visualRect(wide.model()->index(i, 0));
    INFO("entry " << i);
    CHECK(wide.view()->viewport()->rect().contains(r));
    right = std::max(right, r.right());
  }
  CHECK(wide.view()->viewport()->width() - right < wide.view()->sizeHintForColumn(0));
  wide.hidePopup();
  QApplication::setStyle(new PhantomStyle);
}

TEST_CASE("The list of every kind of combo box has one colour", "[style]")
{
  App app;
  QApplication::setStyle(new score::ApplicationStyle{new PhantomStyle});
  QPalette pal = paletteWith(QColor{"#222222"}, QColor{"#c58014"});
  pal.setColor(QPalette::Base, QColor{"#161514"});
  pal.setColor(QPalette::Text, Qt::white);
  pal.setColor(QPalette::WindowText, Qt::white);
  QApplication::setPalette(pal);

  using Setup = std::function<void(QComboBox&)>;
  const std::tuple<const char*, Setup> kinds[]{
      {"plain", [](QComboBox&) {}},
      {"editable", [](QComboBox& c) { c.setEditable(true); }},
      {"rows drawn by another delegate",
       [](QComboBox& c) { c.setItemDelegate(new QStyledItemDelegate{&c}); }},
      {"another view", [](QComboBox& c) { c.setView(new QListView); }},
      {"another view, once shown",
       [](QComboBox& c) {
         c.showPopup();
         QApplication::processEvents();
         c.hidePopup();
         c.setView(new QListView);
       }},
      {"in columns",
       [](QComboBox& c) {
         for(int i = 0; i < 100; i++)
           c.addItem(QString::number(i));
       }},
  };
  for(const auto& [name, setup] : kinds)
  {
    INFO(name);
    QWidget window;
    window.resize(300, 400);
    QComboBox combo{&window};
    combo.addItems({"Never", "Always", "Contains", "Pulse"});
    combo.setGeometry(10, 40, 240, combo.sizeHint().height());
    window.show();
    QApplication::processEvents();
    setup(combo);
    combo.showPopup();
    QApplication::processEvents();

    const QImage img = combo.view()->window()->grab().toImage();
    int others = 0;
    for(int y = 0; y < img.height(); y++)
      for(int x = 0; x < img.width(); x++)
        if(const QColor c = img.pixelColor(x, y);
           c == pal.color(QPalette::Base) || c == pal.color(QPalette::Window))
          others++;
    // The antialiasing of a letter may have one of them
    CHECK(others < img.width() * img.height() / 200);
    combo.hidePopup();
  }
}

TEST_CASE("Menus keep their edge beside their rows", "[style]")
{
  score::ApplicationStyle style{new PhantomStyle};
  // The rows are laid out inside the edge PE_PanelMenu draws, not over it
  CHECK(style.pixelMetric(QStyle::PM_MenuPanelWidth) >= 1);
  CHECK(style.pixelMetric(QStyle::PM_MenuVMargin) >= 2);
}

TEST_CASE("A table's column names stand apart from its edges", "[style]")
{
  App app;
  score::ApplicationStyle style{new PhantomStyle};
  PhantomStyle base;
  QStyleOptionHeader opt;
  opt.rect = {0, 0, 80, 20};
  opt.palette = paletteWith(QColor{"#222222"}, QColor{"#f6a019"});
  opt.palette.setColor(QPalette::WindowText, QColor{"#f0f0f0"});
  opt.text = "Address";
  opt.fontMetrics = QFontMetrics{QApplication::font()};
  opt.state = QStyle::State_Enabled;
  // Wider and taller than the wrapped style makes them
  const QSize plain = base.sizeFromContents(QStyle::CT_HeaderSection, &opt, {}, nullptr);
  const QSize ours = style.sizeFromContents(QStyle::CT_HeaderSection, &opt, {}, nullptr);
  CHECK(ours.width() > plain.width());
  CHECK(ours.height() > plain.height());

  // A line between two sections, none after the last
  QImage img{80, 20, QImage::Format_ARGB32};
  const auto rightEdge = [&](QStyleOptionHeader::SectionPosition pos) {
    img.fill(Qt::black);
    QPainter p{&img};
    opt.position = pos;
    style.drawControl(QStyle::CE_HeaderSection, &opt, &p, nullptr);
    p.end();
    return img.pixelColor(79, 10);
  };
  CHECK(rightEdge(QStyleOptionHeader::Middle) != rightEdge(QStyleOptionHeader::End));
  CHECK(rightEdge(QStyleOptionHeader::End) == QColor{"#222222"});

  // The name in from the left, in an ink quieter than the text
  img.fill(QColor{"#222222"});
  {
    QPainter p{&img};
    opt.textAlignment = Qt::AlignLeft | Qt::AlignVCenter;
    style.drawControl(QStyle::CE_HeaderLabel, &opt, &p, nullptr);
  }
  int first = img.width();
  int brightest = 0;
  for(int x = 0; x < img.width(); x++)
    for(int y = 0; y < img.height(); y++)
      if(img.pixelColor(x, y) != QColor{"#222222"})
      {
        first = std::min(first, x);
        brightest = std::max(brightest, img.pixelColor(x, y).lightness());
      }
  CHECK(first >= 4);
  CHECK(brightest < QColor{"#f0f0f0"}.lightness());
}

TEST_CASE("Splitter handles are thin", "[style]")
{
  score::ApplicationStyle style{new PhantomStyle};
  CHECK(style.pixelMetric(QStyle::PM_SplitterWidth) <= 3);
}

TEST_CASE("A list row's keyboard focus is drawn inside the row", "[style]")
{
  App app;
  QApplication::setPalette(paletteWith(QColor{"#222222"}, QColor{"#c58014"}));
  score::ApplicationStyle style{new PhantomStyle};
  // As a tree draws a row's focus over all its columns: without a widget
  QStyleOptionFocusRect opt;
  opt.palette = QApplication::palette();
  opt.state = QStyle::State_Enabled | QStyle::State_HasFocus
              | QStyle::State_KeyboardFocusChange;
  opt.rect = QRect{0, 0, 120, 18};
  QImage img{120, 18, QImage::Format_ARGB32_Premultiplied};
  img.fill(Qt::transparent);
  {
    QPainter p{&img};
    style.drawPrimitive(QStyle::PE_FrameFocusRect, &opt, &p, nullptr);
  }
  // The view shows only the row: its four edges are in it
  const auto inked = [&](int x, int y) { return qAlpha(img.pixel(x, y)) > 64; };
  CHECK(inked(60, 0));
  CHECK(inked(60, 17));
  CHECK(inked(0, 9));
  CHECK(inked(119, 9));
}

TEST_CASE("The default skin's surfaces are the mockup's greys", "[style]")
{
  const QDir dir{QStringLiteral(SCORE_TEST_SKIN_DIR)};
  for(const QString& file :
      {QStringLiteral("DefaultSkin.json"), QStringLiteral("Default11pxSkin.json"),
       QStringLiteral("Default12pxSkin.json")})
  {
    INFO(file.toStdString());
    const auto s = score::surfaces(skinPalette(dir.filePath(file)));
    INFO(s.panel.name().toStdString() << " " << s.header.name().toStdString() << " "
                                      << s.chrome.name().toStdString());
    // The panes, the header bands, the chrome around them
    CHECK(s.panel.rgb() == QColor{"#1e1e1e"}.rgb());
    CHECK(s.header.rgb() == QColor{"#151515"}.rgb());
    CHECK(s.chrome.rgb() == QColor{"#0f0f0f"}.rgb());
  }
}

TEST_CASE("A scroll bar's slider stays on its track", "[style]")
{
  App app;
  score::ApplicationStyle style{new PhantomStyle};
  QScrollBar bar{Qt::Horizontal};
  bar.setStyle(&style);
  const auto rects = [&] {
    QStyleOptionSlider opt;
    opt.initFrom(&bar);
    opt.orientation = bar.orientation();
    opt.minimum = bar.minimum();
    opt.maximum = bar.maximum();
    opt.sliderPosition = bar.sliderPosition();
    opt.sliderValue = bar.value();
    opt.pageStep = bar.pageStep();
    opt.singleStep = bar.singleStep();
    opt.upsideDown = bar.invertedAppearance();
    const auto r = [&](QStyle::SubControl sc) {
      return style.subControlRect(QStyle::CC_ScrollBar, &opt, sc, &bar);
    };
    return std::tuple{
        r(QStyle::SC_ScrollBarGroove), r(QStyle::SC_ScrollBarSlider),
        r(QStyle::SC_ScrollBarSubPage), r(QStyle::SC_ScrollBarAddPage)};
  };

  SECTION("Shorter than a slider's least length: all slider")
  {
    bar.resize(6, 12);
    bar.setRange(0, 100);
    bar.setPageStep(10);
    bar.setValue(50);
    const auto [groove, slider, sub, add] = rects();
    CHECK(groove.contains(slider));
    CHECK(slider.width() <= groove.width());
  }

  SECTION("The whole range of int")
  {
    bar.resize(200, 12);
    bar.setRange(std::numeric_limits<int>::min(), std::numeric_limits<int>::max());
    bar.setPageStep(std::numeric_limits<int>::max() / 4);
    for(int v : {std::numeric_limits<int>::min(), 0, std::numeric_limits<int>::max()})
    {
      CAPTURE(v);
      bar.setValue(v);
      const auto [groove, slider, sub, add] = rects();
      CHECK(groove.contains(slider));
      CHECK(slider.width() > 0);
      CHECK(slider.width() < groove.width());
    }
  }

  SECTION("Right to left, it starts at the right")
  {
    bar.resize(200, 12);
    bar.setRange(0, 100);
    bar.setPageStep(10);
    bar.setValue(0);
    bar.setLayoutDirection(Qt::RightToLeft);
    const auto [groove, slider, sub, add] = rects();
    CHECK(slider.right() == groove.right());
    // What lies before the slider, in reading order, is on its right
    CHECK(add.right() < slider.left());
    // And a drag goes the way the slider is drawn: Qt reads positions from
    // the slider's rectangle
    bar.setValue(100);
    const auto [g2, end, s2, a2] = rects();
    CHECK(end.left() == groove.left());
  }
}

TEST_CASE("A combo box's list is measured again when its text changes", "[style]")
{
  App app;
  QApplication::setStyle(new score::ApplicationStyle{new PhantomStyle});
  QWidget window;
  window.resize(600, 400);
  QComboBox combo{&window};
  combo.addItems({"A", "B"});
  combo.setGeometry(10, 40, 40, combo.sizeHint().height());
  window.show();
  QApplication::processEvents();
  combo.showPopup();
  QApplication::processEvents();
  const int narrow = combo.view()->window()->width();
  combo.hidePopup();

  combo.setItemText(1, QStringLiteral("A much longer entry than before"));
  combo.showPopup();
  QApplication::processEvents();
  CHECK(combo.view()->window()->width() > narrow);
  CHECK(
      combo.view()->viewport()->width()
      >= QFontMetrics{combo.view()->font()}.horizontalAdvance(
          QStringLiteral("A much longer entry than before")));
  combo.hidePopup();
}
