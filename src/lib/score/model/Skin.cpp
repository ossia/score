// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com
#include "Skin.hpp"


#include <score/application/ApplicationContext.hpp>
#include <score/widgets/ApplicationStyle.hpp>
#include <score/widgets/CursorTheme.hpp>
#include <score/widgets/Pixmap.hpp>

#include <core/application/ApplicationSettings.hpp>

#include <ossia/detail/flat_map.hpp>

// QHighDpiScaling is private API. setGlobalFactor() exists from 5.6 but only
// updates the screens from 6.5 and only emits the QScreen signals from 6.6,
// so below that it is a no-op as far as the UI is concerned.
#if __has_include(<QtGui/private/qhighdpiscaling_p.h>) \
    && QT_VERSION >= QT_VERSION_CHECK(6, 6, 0)
#include <QtGui/private/qhighdpiscaling_p.h>
#define SCORE_HAS_LIVE_SCALE_FACTOR 1
#else
#define SCORE_HAS_LIVE_SCALE_FACTOR 0
#endif

#include <QApplication>
#include <QBrush>
#include <QColor>
#include <QDirIterator>
#include <QFontDatabase>
#include <QFontInfo>
#include <QFontMetrics>
#include <QGuiApplication>
#include <QWidget>
#include <QJsonArray>
#include <QPalette>
#include <QJsonObject>
#include <QPointer>
#include <QTimer>

#include <algorithm>
#include <atomic>
#include <optional>

#include <wobjectimpl.h>
W_OBJECT_IMPL(score::Skin)

//! The colour roles, in one place: the colour map, load() and getColors()
//! must agree or a role silently stops being loaded, reset or saved.
#define SCORE_FOR_EACH_SKIN_COLOR(X) \
  X(Dark) X(HalfDark) X(DarkGray) X(Gray) X(LightGray) X(HalfLight) \
  X(Light) X(Emphasis1) X(Emphasis2) X(Emphasis3) X(Emphasis4) X(Emphasis5) \
  X(Base1) X(Base2) X(Base3) X(Base4) X(Base5) X(Warn1) \
  X(Warn2) X(Warn3) X(Background1) X(Background2) X(Transparent1) X(Transparent2) \
  X(Transparent3) X(Smooth1) X(Smooth2) X(Smooth3) X(Tender1) X(Tender2) \
  X(Tender3) X(Cable1) X(Cable2) X(Cable3) X(Cable4) X(Cable5) \
  X(SelectedCable1) X(SelectedCable2) X(SelectedCable3) X(SelectedCable4) X(SelectedCable5) X(Port1) \
  X(Port2) X(Port3) X(Port4) X(Port5) X(Pulse1) X(Pulse2) \
  X(Waveform1) X(Waveform2)

#define SCORE_INSERT_COLOR(Col) \
  {                             \
    #Col, &Col                  \
  }

#define SCORE_INSERT_COLOR_CUSTOM(Hex, Name) \
  Brush::Pair                                \
  {                                          \
    QStringLiteral(Name), QColor(Hex)        \
  }

namespace score
{
int uiFontSize() noexcept
{
  // 13 px: the UI is proportioned against QFont("Ubuntu", 10), a *point*
  // size, which is 13 px at 96 DPI.
  if(qEnvironmentVariableIsSet("SCORE_SMOL_FONT"))
    return 11;
  return 13;
}

double fontScale() noexcept
{
  // qGuiApp's font, not Skin::ApplicationFont: the two are kept equal, and
  // this has to work before the application context exists.
  if(!qGuiApp)
    return 1.;

  // QFontInfo: pixelSize() is -1 on a point-sized font.
  const double px = QFontInfo{qGuiApp->font()}.pixelSize();
  if(px <= 0)
    return 1.;
  return px / double(referenceFontSize);
}

int scaledPixels(int px) noexcept
{
  return std::max(1, qRound(px * fontScale()));
}

QSize scaledIcon(int px) noexcept
{
  const int s = scaledPixels(px);
  return {s, s};
}

void onSkinChange(QObject* owner, std::function<void()> f)
{
  // Only if the Skin can be reached: a caller building the main window runs
  // before the application context it needs, and the deferred call below is
  // then the first one. Callers that read nothing but the application font
  // still get their immediate call, since the Skin is built by then in every
  // path that has one.
  if(Skin::exists())
    f();

  QTimer::singleShot(0, owner, [owner, f = std::move(f)] {
    QObject::connect(&Skin::instance(), &Skin::changed, owner, f);
    // A skin may have loaded in between, with nobody connected.
    f();
  });
}

QFont::HintingPreference uiFontHinting() noexcept
{
  return QFont::PreferFullHinting;
}

//! The fonts of the canvas, which zooms: horizontal hinting rounds each
//! advance at the font's size, and a zoomed layout scales those rounded
//! advances while the glyphs are hinted at the zoomed size, which opens gaps
//! inside words. Vertical hinting keeps the font's own advances.
static QFont::HintingPreference canvasFontHinting() noexcept
{
  return QFont::PreferVerticalHinting;
}

QFont::StyleStrategy uiFontStyleStrategy() noexcept
{
  if(qEnvironmentVariableIsSet("SCORE_SMOL_FONT"))
  {
    return (QFont::StyleStrategy)(QFont::NoAntialias | QFont::PreferBitmap
                                  | QFont::PreferNoShaping);
  }
  else
  {
#if defined(__APPLE__)
    return QFont::NoSubpixelAntialias;
#else
    return QFont::PreferDefault;
#endif
  }
}

int pixelFontGrid(const QString& family) noexcept
{
  // Measured from the outlines: every coordinate is a multiple of
  // unitsPerEm / grid. generate-font-skins.py mirrors this table.
  static const std::pair<QLatin1String, int> grids[]{
      {QLatin1String("Galmuri7"), 8},
      {QLatin1String("Galmuri9"), 10},
      {QLatin1String("Galmuri11"), 12},
      {QLatin1String("Galmuri14"), 15},
      {QLatin1String("GalmuriMono7"), 8},
      {QLatin1String("GalmuriMono9"), 10},
      {QLatin1String("GalmuriMono11"), 12},
      {QLatin1String("Departure Mono"), 11},
      // CozetteVector is a traced copy whose 2048-unit em does not divide by
      // 13, so adjacent glyphs occasionally lose their 1 px gap. Prefer the
      // bitmap below 13.
      {QLatin1String("Cozette"), 13},
      {QLatin1String("CozetteVector"), 13},
      {QLatin1String("Ark Pixel 10px Prop latin"), 10},
      {QLatin1String("Ark Pixel 12px Prop latin"), 12},
      {QLatin1String("Ark Pixel 16px Prop latin"), 16},
  };

  for(auto& [name, grid] : grids)
    if(family == name)
      return grid;
  return 0;
}

int snapToFontGrid(const QFont& f, int px) noexcept
{
  const auto& families = f.families();
  const int grid
      = pixelFontGrid(families.isEmpty() ? f.family() : families.constFirst());
  if(grid <= 0 || px <= 0)
    return px;

  // Down, so a label cannot grow out of a box measured for it -- except below
  // one step, where the font has no smaller size. A caller shrinking in a loop
  // must stop when the result comes back no smaller than it asked for.
  return std::max(1, px / grid) * grid;
}

void setSnappedPixelSize(QFont& f, int px) noexcept
{
  f.setPixelSize(snapToFontGrid(f, px));
}

void registerApplicationFonts()
{
  // A QPointer, not a raw one: the next QApplication may reuse the address.
  static QPointer<QCoreApplication> registeredFor;
  auto app = qobject_cast<QGuiApplication*>(QCoreApplication::instance());
  if(!app || registeredFor == app)
    return;
  registeredFor = app;

  QDirIterator it(":/fonts", QDirIterator::Subdirectories);
  while(it.hasNext())
  {
    const auto font = it.next();
    if(font.endsWith("ttf", Qt::CaseInsensitive)
       || font.endsWith("otf", Qt::CaseInsensitive)
       || font.endsWith("bdf", Qt::CaseInsensitive))
    {
      QFontDatabase::addApplicationFont(font);
    }
  }
}

QFont defaultApplicationFont() noexcept
{
  registerApplicationFonts();

  QFont f{qEnvironmentVariableIsSet("SCORE_SMOL_FONT") ? "Departure Mono" : "Ubuntu"};
  f.setPixelSize(uiFontSize());
  f.setHintingPreference(uiFontHinting());
  f.setStyleStrategy(uiFontStyleStrategy());
  return f;
}

bool canSetGlobalScaleFactorLive() noexcept
{
#if SCORE_HAS_LIVE_SCALE_FACTOR && QT_CONFIG(highdpiscaling)
  return true;
#else
  return false;
#endif
}

bool setGlobalScaleFactor(double factor)
{
  if(!qGuiApp)
    return false;

  // Same bounds Application.cpp applies when it reads Skin/Zoom at startup.
  if(!(factor >= minimumGlobalScaleFactor && factor <= 10.0))
    return false;

#if SCORE_HAS_LIVE_SCALE_FACTOR && QT_CONFIG(highdpiscaling)
  QHighDpiScaling::setGlobalFactor(factor);

  // An existing window keeps the ratio it was created with, both ways round,
  // and only picks up the new one across a hide/show.
  const auto windows = QApplication::topLevelWidgets();
  for(QWidget* w : windows)
  {
    // Windows only: hiding a QDialog exits its exec() loop, and the zoom
    // control that gets here lives in one.
    if(!w->isVisible() || w->windowType() != Qt::Window)
      continue;

    // Some WMs drop the maximised/fullscreen state across the cycle.
    const auto state = w->windowState();
    w->hide();
    w->show();
    if(w->windowState() != state)
      w->setWindowState(state);
  }

  // The cursors are drawn at the size the zoom gives them.
  CursorTheme::instance().setZoom(factor);

  // Every glyph image and pixmap was rasterised at the previous ratio, which
  // score::newImage() bakes in at creation.
  Skin& skin = Skin::instance();
  skin.loadCursors();
  skin.LoadIndex++;
  skin.changed();
  return true;
#else
  return false;
#endif
}

void setupApplicationFont(const QFont& f)
{
  if(!qGuiApp)
    return;

  qGuiApp->setFont(f);

  // The platform theme seeds per-class fonts which override the application
  // font; macOS provides most of this list, so set them explicitly.
  for(const char* widgetClass :
      {"QMenu", "QMenuBar", "QMenuItem", "QMessageBox", "QLabel", "QTipLabel",
       "QTitleBar", "QStatusBar", "QMdiSubWindowTitleBar", "QDockWidgetTitle",
       "QPushButton", "QCheckBox", "QRadioButton", "QToolButton", "QAbstractItemView",
       "QListView", "QHeaderView", "QListBox", "QComboMenuItem", "QComboLineEdit",
       "QSmallFont", "QMiniFont"})
  {
    QApplication::setFont(f, widgetClass);
  }
}

struct Skin::color_map
{
  explicit color_map(std::initializer_list<std::pair<QString, Brush*>> list)
      : left(list.begin(), list.end())
  {
    for(auto& pair : list)
    {
      right.insert({pair.second, pair.first});
    }
  }

  ossia::flat_map<QString, Brush*> left;
  ossia::flat_map<Brush*, QString> right;
};
Skin::~Skin()
{
  delete m_colorMap;
}
Skin::Skin() noexcept
    : TransparentPen{Qt::transparent}
    , TransparentBrush{Qt::transparent}
    , NoPen{Qt::NoPen}
    , NoBrush{Qt::NoBrush}
    , TextBrush{QColor("#1f2a30")}
    , m_colorMap{initColorMap()}
    , m_defaultPalette{
          SCORE_INSERT_COLOR_CUSTOM("#3F51B5", "Indigo"),
          SCORE_INSERT_COLOR_CUSTOM("#2196F3", "Blue"),
          SCORE_INSERT_COLOR_CUSTOM("#03A9F4", "LightBlue"),
          SCORE_INSERT_COLOR_CUSTOM("#00BCD4", "Cyan"),
          SCORE_INSERT_COLOR_CUSTOM("#009688", "Teal"),
          SCORE_INSERT_COLOR_CUSTOM("#4CAF50", "Green"),
          SCORE_INSERT_COLOR_CUSTOM("#8BC34A", "LightGreen"),
          SCORE_INSERT_COLOR_CUSTOM("#CDDC39", "Lime"),
          SCORE_INSERT_COLOR_CUSTOM("#FFEB3B", "Yellow"),
          SCORE_INSERT_COLOR_CUSTOM("#FFC107", "Amber"),
          SCORE_INSERT_COLOR_CUSTOM("#FF9800", "Orange"),
          SCORE_INSERT_COLOR_CUSTOM("#FF5722", "DeepOrange"),
          SCORE_INSERT_COLOR_CUSTOM("#F44336", "Red"),
          SCORE_INSERT_COLOR_CUSTOM("#E91E63", "Pink"),
          SCORE_INSERT_COLOR_CUSTOM("#9C27B0", "Purple"),
          SCORE_INSERT_COLOR_CUSTOM("#673AB7", "DeepPurple"),
          SCORE_INSERT_COLOR_CUSTOM("#455A64", "BlueGrey"),
          SCORE_INSERT_COLOR_CUSTOM("#9E9E9E", "Grey"),
          SCORE_INSERT_COLOR_CUSTOM("#FFFFFF", "White"),
          SCORE_INSERT_COLOR_CUSTOM("#000000", "Black")}
{
  setupColors();

  setupFonts();
  m_basePalette = qApp ? qApp->palette() : QPalette{};
  setupPalette();

  // Owned here rather than by the application: the early font setup runs
  // before the application context Skin::instance() needs.
  connect(this, &Skin::changed, this, [this] {
    if(qGuiApp && qGuiApp->font() != ApplicationFont)
      score::setupApplicationFont(ApplicationFont);
    if(qGuiApp && qGuiApp->palette() != WidgetPalette)
      qGuiApp->setPalette(WidgetPalette);
  });

  for(auto& c : m_defaultPalette)
  {
    m_colorMap->left.insert({c.first, &c.second});
    m_colorMap->right.insert({&c.second, c.first});
  }

  m_builtinColours = getColors();

  // make the "lighter" of black more light.
  {
    Brush& blackBrush = m_defaultPalette.back().second;
    blackBrush.lighter = Gray.main;
    blackBrush.lighter180 = HalfLight.main;
  }

  this->startTimer(32, Qt::CoarseTimer);

  setupWidgetColours();

  loadCursors();
}

void Skin::loadCursors()
{
  if(!score::AppContext().applicationSettings.gui)
    return;

  const auto& theme = CursorTheme::instance();
  CursorPointer = theme.cursor(CursorArtwork::Pointer);
  CursorOpenHand = theme.cursor(CursorArtwork::OpenHand);
  CursorClosedHand = theme.cursor(CursorArtwork::ClosedHand);
  CursorPointingHand = theme.cursor(CursorArtwork::PointingHand);
  CursorMagnifier = theme.cursor(CursorArtwork::Magnifier);
  CursorMove = theme.cursor(CursorArtwork::Move);
  CursorScaleH = theme.cursor(CursorArtwork::ScaleH);
  CursorScaleV = theme.cursor(CursorArtwork::ScaleV);
  CursorScaleFDiag = theme.cursor(CursorArtwork::ScaleFDiag);
  CursorSpin = theme.cursor(CursorArtwork::Spin);
  CursorPlayFromHere = theme.cursor(CursorArtwork::PlayFromHere);
  CursorCreationMode = theme.cursor(CursorArtwork::CreationMode);
  CursorFadeIn = theme.cursor(CursorArtwork::FadeIn);
  CursorFadeOut = theme.cursor(CursorArtwork::FadeOut);
}

QCursor Skin::cursor(Qt::CursorShape shape) const noexcept
{
  return CursorTheme::instance().cursor(shape);
}

const std::vector<std::pair<const char*, QPalette::ColorRole>>&
Skin::paletteRoles() noexcept
{
  // Every role Qt offers, so a skin can name any of them. The keys are Qt's
  // own names; a skin that leaves one out gets whatever the style computed
  // for it, which is what keeps the Disabled group sane without spelling it
  // out role by role.
  static const std::vector<std::pair<const char*, QPalette::ColorRole>> roles{
      {"Window", QPalette::Window},
      {"WindowText", QPalette::WindowText},
      {"Base", QPalette::Base},
      {"AlternateBase", QPalette::AlternateBase},
      {"Text", QPalette::Text},
      {"PlaceholderText", QPalette::PlaceholderText},
      {"Button", QPalette::Button},
      {"ButtonText", QPalette::ButtonText},
      {"BrightText", QPalette::BrightText},
      {"Highlight", QPalette::Highlight},
      {"HighlightedText", QPalette::HighlightedText},
      {"ToolTipBase", QPalette::ToolTipBase},
      {"ToolTipText", QPalette::ToolTipText},
      {"Light", QPalette::Light},
      {"Midlight", QPalette::Midlight},
      {"Mid", QPalette::Mid},
      {"Dark", QPalette::Dark},
      {"Shadow", QPalette::Shadow},
      {"Link", QPalette::Link},
      {"LinkVisited", QPalette::LinkVisited},
#if QT_VERSION >= QT_VERSION_CHECK(6, 6, 0)
      {"Accent", QPalette::Accent},
#endif
  };
  return roles;
}

// Mirrors DefaultSkin's "palette" block, for skins that name none of it and
// for the window that exists before any skin has loaded.
void applyDefaultPalette(QPalette& p)
{
  p.setBrush(QPalette::Window, QColor("#222222"));
  p.setBrush(QPalette::Base, QColor("#161514"));
  p.setBrush(QPalette::AlternateBase, QColor("#1e1d1c"));
  p.setBrush(QPalette::Highlight, QColor("#9062400a"));
  p.setBrush(QPalette::HighlightedText, QColor("#FDFDFD"));
  p.setBrush(QPalette::WindowText, QColor("silver"));
  p.setBrush(QPalette::Text, QColor("#d0d0d0"));
  p.setBrush(QPalette::Button, QColor("#1d1c1a"));
  p.setBrush(QPalette::ButtonText, QColor("#f0f0f0"));
  p.setBrush(QPalette::Disabled, QPalette::ButtonText, QColor("#909090"));
  p.setBrush(QPalette::PlaceholderText, QColor("#80d0d0d0"));
  p.setBrush(QPalette::ToolTipBase, QColor("#161514"));
  p.setBrush(QPalette::ToolTipText, QColor("silver"));
  p.setBrush(QPalette::Midlight, QColor("#62400a"));
  p.setBrush(QPalette::Light, QColor("#c58014"));
#if QT_VERSION >= QT_VERSION_CHECK(6, 6, 0)
  p.setBrush(QPalette::Accent, QColor("#c58014"));
#endif
  p.setBrush(QPalette::Mid, QColor("#252930"));
  // Links in labels ("Explore the documentation", "Update"...): Qt's own
  // dark blue is unreadable on the dark grounds. The palette's orange instead;
  // a skin names its own Link / LinkVisited if it wants another.
  p.setBrush(QPalette::Link, p.color(QPalette::Light));
  p.setBrush(QPalette::LinkVisited, p.color(QPalette::Light));
}

namespace
{
QColor blend(const QColor& a, const QColor& b, double t)
{
  // In 8-bit RGB, as the colours a skin names
  return QColor::fromRgba(
      QColor::fromRgbF(
          a.redF() + (b.redF() - a.redF()) * t, a.greenF() + (b.greenF() - a.greenF()) * t,
          a.blueF() + (b.blueF() - a.blueF()) * t)
          .rgba());
}

//! The disabled group from the skin's own colours: its text faded halfway
//! into what it is drawn on, its fields into the window. Setting a role sets
//! every group, so without this a disabled control looks enabled.
void deriveDisabled(QPalette& p)
{
  const QColor window = p.color(QPalette::Active, QPalette::Window);
  const QColor base = p.color(QPalette::Active, QPalette::Base);
  const QColor button = p.color(QPalette::Active, QPalette::Button);
  p.setColor(
      QPalette::Disabled, QPalette::WindowText,
      blend(window, p.color(QPalette::Active, QPalette::WindowText), 0.45));
  p.setColor(
      QPalette::Disabled, QPalette::Text,
      blend(blend(base, window, 0.5), p.color(QPalette::Active, QPalette::Text), 0.45));
  p.setColor(
      QPalette::Disabled, QPalette::ButtonText,
      blend(button, p.color(QPalette::Active, QPalette::ButtonText), 0.45));
  p.setColor(QPalette::Disabled, QPalette::Base, blend(base, window, 0.5));
  p.setColor(QPalette::Disabled, QPalette::Button, blend(button, window, 0.5));
}

//! A placeholder that still reads as text, if a faint one
void floorPlaceholder(QPalette& p)
{
  const QColor base = p.color(QPalette::Active, QPalette::Base);
  const QColor ph = p.color(QPalette::Active, QPalette::PlaceholderText);
  const QColor flat = blend(base, ph, ph.alphaF());
  if(score::contrast(flat, base) < 3.0)
    p.setBrush(QPalette::All, QPalette::PlaceholderText, score::readable(flat, base, 3.0));
}
}

void Skin::setupPalette()
{
  WidgetPalette = m_basePalette;
  score::applyDefaultPalette(WidgetPalette);
  deriveDisabled(WidgetPalette);
  floorPlaceholder(WidgetPalette);
}

void Skin::setupWidgetColours()
{
  // From the widget palette, so that every skin gets sliders of its own:
  // the groove of its fields, filled with its accent faded into it.
  const QColor base = WidgetPalette.color(QPalette::Base);
  const QColor acc = score::accent(WidgetPalette);
  const auto fade = [](const QColor& a, const QColor& b, double t) {
    return QColor::fromRgbF(
        a.redF() + (b.redF() - a.redF()) * t, a.greenF() + (b.greenF() - a.greenF()) * t,
        a.blueF() + (b.blueF() - a.blueF()) * t);
  };
  SliderBrush = base;
  // The edge of the fields
  SliderPen = QPen{score::quietEdge(WidgetPalette), 1};
  // A fill that shows against the field, and a mark that shows against both
  QColor fill = fade(base, acc, 0.35);
  for(double t = 0.35; t < 0.7 && score::contrast(fill, base) < 1.35; t += 0.05)
    fill = fade(base, acc, t);
  SliderInteriorBrush = fill;
  SliderLine = QPen{
      score::readable(score::readable(acc, fill, 2.6), base, 2.6), 1, Qt::SolidLine,
      Qt::FlatCap};
  SliderTextPen = score::inkOn(WidgetPalette, fill);
}

// Mirrors DefaultSkin's colour block, for skins that name only part of it and
// for the runs that never load one.
void Skin::setupColors()
{
  Dark = QColor{0, 0, 0};
  HalfDark = QColor{55, 55, 55};
  DarkGray = QColor{61, 61, 61};
  Gray = QColor{127, 127, 127};
  LightGray = QColor{163, 163, 163};
  HalfLight = QColor{200, 200, 200};
  Light = QColor{255, 255, 255};

  Emphasis1 = QColor{0, 255, 255};
  Emphasis2 = QColor{54, 54, 54};
  Emphasis3 = QColor{179, 90, 209};
  Emphasis4 = QColor{255, 255, 255};
  Emphasis5 = QColor{47, 47, 47};

  Base1 = QColor{103, 171, 172};
  Base2 = QColor{3, 150, 250};
  Base3 = QColor{148, 255, 0};
  Base4 = QColor{224, 176, 30};
  Base5 = QColor{24, 24, 24};

  Warn1 = QColor{255, 255, 0};
  Warn2 = QColor{200, 150, 0};
  Warn3 = QColor{255, 0, 0};

  Background1 = QColor{31, 31, 32};
  Background2 = QColor{36, 37, 38};

  Transparent1 = QColor{19, 19, 19};
  Transparent2 = QColor{170, 170, 170};
  Transparent3 = QColor{37, 41, 48};

  Smooth1 = QColor{222, 0, 0};
  Smooth2 = QColor{109, 222, 0};
  Smooth3 = QColor{240, 220, 0};

  Tender1 = QColor{199, 31, 44};
  Tender2 = QColor{216, 178, 24};
  Tender3 = QColor{56, 51, 40};

  Cable1 = QColor{153, 102, 102, 136};
  Cable2 = QColor{102, 153, 102, 136};
  Cable3 = QColor{153, 102, 221, 136};
  Cable4 = QColor{163, 163, 163, 136};
  Cable5 = QColor{179, 90, 209, 136};

  SelectedCable1 = QColor{153, 102, 102, 204};
  SelectedCable2 = QColor{102, 153, 102, 204};
  SelectedCable3 = QColor{153, 102, 221, 204};
  SelectedCable4 = QColor{163, 163, 163, 204};
  SelectedCable5 = QColor{179, 90, 209, 204};

  Port1 = QColor{219, 36, 31};
  Port2 = QColor{167, 221, 13};
  Port3 = QColor{0, 147, 255};
  Port4 = QColor{163, 163, 163};
  Port5 = QColor{179, 90, 209};

  Pulse1 = QColor{34, 224, 0};
  Pulse2 = QColor{3, 150, 250};

  Waveform1 = QColor{250, 180, 15};
  Waveform2 = QColor{20, 81, 120};

  fixupColors();
}

bool Skin::isLight() const noexcept
{
  return Background1.color().lightness() >= 128;
}

void Skin::setColor(Brush& brush, const QColor& color)
{
  brush.reload(color);
  fixupColors();
}

void Skin::fixupColors()
{
  // make the "lighter" of black more light.
  Transparent1.reload(Transparent1.color());
  Transparent1.darker = Transparent1.lighter180;
  Transparent1.darker300 = Transparent1.lighter;
  Transparent1.lighter = Gray.main;
  Transparent1.lighter180 = HalfLight.main;

  // The values under the controls are read on the background.
  const bool onLight = isLight();
  for(auto brush : {&Base1, &Base4})
  {
    const auto color = brush->color();
    brush->lighter180
        = BrushSet{QBrush{onLight ? color.darker(180) : color.lighter(180)}};
  }

  BeatPen = DarkGray.darker300.pen_cosmetic;
  if(onLight)
  {
    auto color = DarkGray.color();
    color.setAlphaF(color.alphaF() / 2.);
    BeatPen.setColor(color);
  }
}

void Skin::loadPalette(const QJsonObject& spec)
{
  if(spec.isEmpty())
    return;

  auto colour = [](const QJsonValue& v) -> std::optional<QColor> {
    if(v.isString())
    {
      QColor c{v.toString()};
      return c.isValid() ? std::optional{c} : std::nullopt;
    }
    const auto arr = v.toArray();
    if(arr.size() == 3)
      return QColor(arr[0].toInt(), arr[1].toInt(), arr[2].toInt());
    if(arr.size() == 4)
      return QColor(arr[0].toInt(), arr[1].toInt(), arr[2].toInt(), arr[3].toInt());
    return std::nullopt;
  };

  // An "inactive" or "disabled" object sets the same roles for that group;
  // anything they leave out keeps the value Qt derived.
  const QJsonObject inactive = spec["inactive"].toObject();
  const QJsonObject disabled = spec["disabled"].toObject();
  for(auto& [key, role] : paletteRoles())
  {
    auto c = colour(spec[QLatin1String(key)]);
    // Settings saved by older versions hold every role, Qt's own blue links
    // included, which would win over the default ones.
    if(c && role == QPalette::Link && *c == QColor(0, 0, 255))
      c = std::nullopt;
    if(c && role == QPalette::LinkVisited && *c == QColor(255, 0, 255))
      c = std::nullopt;
    if(c)
      WidgetPalette.setBrush(QPalette::All, role, *c);
    if(auto c = colour(inactive[QLatin1String(key)]))
      WidgetPalette.setBrush(QPalette::Inactive, role, *c);
  }
  // From this skin's colours, unless it names its own
  deriveDisabled(WidgetPalette);
  floorPlaceholder(WidgetPalette);
  for(auto& [key, role] : paletteRoles())
    if(auto c = colour(disabled[QLatin1String(key)]))
      WidgetPalette.setBrush(QPalette::Disabled, role, *c);
}

QJsonObject Skin::savePalette() const
{
  // Only what differs from the built-in palette: loading resets to it first,
  // and a role saved as it is today would stay when the built-in one changes.
  QPalette builtin = m_basePalette;
  score::applyDefaultPalette(builtin);
  deriveDisabled(builtin);
  floorPlaceholder(builtin);
  // What loading derives needs no saving
  QPalette derived = WidgetPalette;
  for(auto& [key, role] : paletteRoles())
    derived.setBrush(QPalette::Disabled, role, derived.brush(QPalette::Active, role));
  deriveDisabled(derived);
  auto same = [&](QPalette::ColorGroup g, QPalette::ColorRole role) {
    return WidgetPalette.brush(g, role).color() == builtin.brush(g, role).color();
  };

  QJsonObject out, inactive, disabled;
  for(auto& [key, role] : paletteRoles())
  {
    if(same(QPalette::Active, role) && same(QPalette::Inactive, role)
       && same(QPalette::Disabled, role))
      continue;
    auto write = [&](QPalette::ColorGroup g, QJsonObject& dst) {
      const QColor c = WidgetPalette.brush(g, role).color();
      QJsonArray a{c.red(), c.green(), c.blue()};
      if(c.alpha() != 255)
        a.push_back(c.alpha());
      dst[QLatin1String(key)] = a;
    };
    write(QPalette::Active, out);
    // loadPalette writes the top-level value to every group, so a group that
    // differs has to be spelled out or the round-trip flattens it.
    if(WidgetPalette.brush(QPalette::Inactive, role)
       != WidgetPalette.brush(QPalette::Active, role))
      write(QPalette::Inactive, inactive);
    if(WidgetPalette.brush(QPalette::Disabled, role)
       != derived.brush(QPalette::Disabled, role))
      write(QPalette::Disabled, disabled);
  }
  if(!inactive.isEmpty())
    out["inactive"] = inactive;
  if(!disabled.isEmpty())
    out["disabled"] = disabled;
  return out;
}

std::vector<std::pair<const char*, QFont*>> Skin::fonts() noexcept
{
  return {
      {"application", &ApplicationFont},
      {"sans", &SansFont},
      {"sansSmall", &SansFontSmall},
      {"mono", &MonoFont},
      {"monoSmall", &MonoFontSmall},
      {"bold10", &Bold10Pt},
      {"bold12", &Bold12Pt},
      {"medium7", &Medium7Pt},
      {"medium8", &Medium8Pt},
      {"medium10", &Medium10Pt},
      {"medium12", &Medium12Pt},
      {"title", &TitleFont},
      {"sectionTitle", &SectionTitleFont},
      {"slider", &SliderFont},
      {"ruler", &RulerFont},
      {"code", &CodeFont},
      {"timecode", &TimecodeFont}};
}

void Skin::setupFonts()
{
  registerApplicationFonts();

  // Pixels throughout: a point size resolves against the logical DPI, 72 on
  // macOS and 96 elsewhere.
  SansFont = QFont{"Ubuntu"};
  SansFont.setPixelSize(16);

  SansFontSmall = QFont{"Ubuntu"};
  SansFontSmall.setPixelSize(9);

  MonoFont = QFont{"Courier Prime"};
  MonoFont.setPixelSize(13);
  MonoFont.setWeight(QFont::Black);
  MonoFont.setFamilies({"Courier Prime"});
  MonoFont.setFixedPitch(true);

  MonoFontSmall = QFont{"Ubuntu"};
  MonoFontSmall.setPixelSize(9);
  MonoFontSmall.setWeight(QFont::Normal);
  MonoFontSmall.setFamilies({"Ubuntu"});

  for(QFont* font : {&SansFont, &SansFontSmall, &MonoFont, &MonoFontSmall})
  {
    font->setStyleStrategy(
        QFont::StyleStrategy(QFont::ForceOutline | uiFontStyleStrategy()));
    font->setHintingPreference(canvasFontHinting());
  }

  Bold10Pt = SansFont;
  Bold10Pt.setPixelSize(13);
  Bold10Pt.setBold(true);

  Bold12Pt = Bold10Pt;
  Bold12Pt.setPixelSize(16);

  Medium7Pt = SansFont;
  Medium7Pt.setPixelSize(9);

  Medium8Pt = SansFont;
  Medium8Pt.setPixelSize(10);

  Medium10Pt = SansFont;
  Medium10Pt.setPixelSize(13);

  Medium12Pt = SansFont;
  Medium12Pt.setPixelSize(16);

  TitleFont = SansFont;
  TitleFont.setPixelSize(14);
  TitleFont.setBold(true);

  SectionTitleFont = SansFont;
  SectionTitleFont.setPixelSize(12);
  SectionTitleFont.setBold(true);

  SliderFont = SansFont;
  SliderFont.setPixelSize(13);
  SliderFont.setWeight(QFont::DemiBold);

  RulerFont = MonoFont;
  RulerFont.setPixelSize(10);
  RulerFont.setWeight(QFont::Normal);
  RulerFont.setBold(false);

  // 18 pt at 96 DPI.
  TimecodeFont = QFont{"Ubuntu"};
  TimecodeFont.setPixelSize(24);
  TimecodeFont.setWeight(QFont::DemiBold);

  // Vertical hinting: code is read in columns, full hinting shifts glyphs off
  // them.
  CodeFont = QFont{"IBM Plex Mono"};
  CodeFont.setPixelSize(13);
  CodeFont.setFixedPitch(true);
  CodeFont.setHintingPreference(QFont::PreferVerticalHinting);

  ApplicationFont = defaultApplicationFont();

  std::initializer_list<QFont*> mono_fonts = {&MonoFont, &MonoFontSmall, &RulerFont};
  std::initializer_list<QFont*> fonts = {
      &SansFont,  &MonoFont,  &MonoFontSmall, &SansFontSmall, &Bold10Pt,   &Bold12Pt,
      &Medium7Pt, &Medium8Pt, &Medium10Pt,    &Medium12Pt,    &SliderFont, &TitleFont,
      &SectionTitleFont, &RulerFont};
  for(QFont* font : fonts)
  {
    font->setHintingPreference(canvasFontHinting());
    font->setStyleHint(QFont::StyleHint::SansSerif);
    font->setStyleStrategy(QFont::StyleStrategy(
        QFont::StyleStrategy::PreferQuality | QFont::StyleStrategy::PreferMatch
        | QFont::StyleStrategy::NoFontMerging | uiFontStyleStrategy()));
  }
  for(QFont* font : mono_fonts)
  {
    font->setStyleHint(QFont::StyleHint::Monospace);
  }
}

Skin::Skin(Skin::NoGUI)
    : m_colorMap{initColorMap()}
{
  setupColors();

  m_builtinColours = getColors();
}

Skin::color_map* Skin::initColorMap() noexcept
{
#define X(Col) SCORE_INSERT_COLOR(Col),
  return new Skin::color_map{SCORE_FOR_EACH_SKIN_COLOR(X)};
#undef X
}


//! instance() is also reached from worker threads (waveform computers), and
//! every call sets this.
static std::atomic_bool& skinBuilt() noexcept
{
  static std::atomic_bool built = false;
  return built;
}

bool score::Skin::exists() noexcept
{
  return skinBuilt();
}

Skin& score::Skin::instance() noexcept
{
  static const auto s = score::AppContext().applicationSettings.gui
                            ? std::unique_ptr<Skin>(new Skin())
                            : std::unique_ptr<Skin>(new Skin(Skin::NoGUI{}));
  skinBuilt() = true;
  return *s;
}

void Skin::load(const QJsonObject& obj, int parts)
{
  if(parts & Fonts)
  {
    // Reset first: a skin naming no fonts gets the built-in ones, not the
    // previous skin's.
    setupFonts();
    loadFonts(obj["fonts"].toObject());
  }

  if(!(parts & Colours))
  {
    LoadIndex++;
    changed();
    return;
  }

  // Same reset-then-overlay as the fonts, so a skin that names no widget
  // colours gets the built-in ones rather than the previous skin's.
  setupPalette();
  loadPalette(obj["palette"].toObject());
  setupWidgetColours();

  // Reset first, as the fonts and the palette do: a skin names only what it
  // changes, and anything it leaves out must come back to the built-in value
  // rather than stay on the previous skin's.
  for(const auto& [colour, name] : m_builtinColours)
    if(Brush* b = fromString(name))
      *b = colour;

  auto fromColor = [&](const QString& key, Brush& col) {
    auto arr = obj[key].toArray();
    if(arr.size() == 3)
      col = QColor(arr[0].toInt(), arr[1].toInt(), arr[2].toInt());
    else if(arr.size() == 4)
      col = QColor(arr[0].toInt(), arr[1].toInt(), arr[2].toInt(), arr[3].toInt());
  };

#define X(Col) fromColor(#Col, Col);
  SCORE_FOR_EACH_SKIN_COLOR(X)
#undef X

  fixupColors();

  LoadIndex++;
  changed();
}

static QFont::HintingPreference hintingFromString(
    const QString& v, QFont::HintingPreference fallback) noexcept
{
  if(v == "None")
    return QFont::PreferNoHinting;
  if(v == "Vertical")
    return QFont::PreferVerticalHinting;
  if(v == "Full")
    return QFont::PreferFullHinting;
  if(v == "Default")
    return QFont::PreferDefaultHinting;
  return fallback;
}

static QString hintingToString(QFont::HintingPreference h) noexcept
{
  switch(h)
  {
    case QFont::PreferNoHinting:
      return QStringLiteral("None");
    case QFont::PreferVerticalHinting:
      return QStringLiteral("Vertical");
    case QFont::PreferFullHinting:
      return QStringLiteral("Full");
    default:
      return QStringLiteral("Default");
  }
}

void Skin::loadFonts(const QJsonObject& spec_obj)
{
  if(spec_obj.isEmpty())
    return;

  // "defaults" applies to every role the skin does not mention.
  const QJsonObject defaults = spec_obj["defaults"].toObject();

  auto apply = [](QFont& font, const QJsonObject& spec) {
    if(spec.isEmpty())
      return;

    if(const auto fam = spec["families"].toArray(); !fam.isEmpty())
    {
      QStringList families;
      for(const auto& f : fam)
        families.push_back(f.toString());
      font.setFamilies(families);
    }
    else if(const auto f = spec["family"].toString(); !f.isEmpty())
    {
      font.setFamilies({f});
    }

    // Pixels preferred: a point size goes through the DPI, and a pixel font
    // is only sharp at a multiple of its grid.
    if(const auto px = spec["pixelSize"].toInt(); px > 0)
      font.setPixelSize(px);
    else if(const auto pt = spec["pointSize"].toInt(); pt > 0)
      font.setPointSize(pt);

    if(const auto s = spec["styleName"].toString(); !s.isEmpty())
      font.setStyleName(s);

    if(spec.contains("bold"))
      font.setBold(spec["bold"].toBool());
    if(spec.contains("fixedPitch"))
      font.setFixedPitch(spec["fixedPitch"].toBool());

    // Absolute: these fonts are drawn on a fixed cell.
    if(spec.contains("letterSpacing"))
      font.setLetterSpacing(
          QFont::AbsoluteSpacing, spec["letterSpacing"].toDouble());
    if(spec.contains("italic"))
      font.setItalic(spec["italic"].toBool());
    if(const auto w = spec["weight"].toInt(); w > 0)
      font.setWeight(QFont::Weight(w));

    if(spec.contains("hinting"))
      font.setHintingPreference(
          hintingFromString(spec["hinting"].toString(), font.hintingPreference()));

    // Flip the bit rather than replace the strategy, which would lose
    // ForceOutline / NoFontMerging.
    if(spec.contains("antialias"))
    {
      auto strategy = int(font.styleStrategy());
      if(spec["antialias"].toBool())
        strategy &= ~int(QFont::NoAntialias);
      else
        strategy |= int(QFont::NoAntialias);
      font.setStyleStrategy(QFont::StyleStrategy(strategy));
    }
  };

  for(auto& [key, font] : fonts())
  {
    apply(*font, defaults);
    apply(*font, spec_obj[QLatin1String(key)].toObject());
  }
}

QJsonObject Skin::saveFonts() const
{
  QJsonObject fonts;
  for(auto& [key, font] : const_cast<Skin*>(this)->fonts())
  {
    QJsonObject spec;
    const auto families = font->families();
    if(families.size() > 1)
    {
      // Written back as a chain, or saving collapses it to its first entry.
      QJsonArray arr;
      for(const auto& f : families)
        arr.push_back(f);
      spec["families"] = arr;
    }
    else
    {
      spec["family"] = families.empty() ? font->family() : families.front();
    }
    // Only an explicit size is written back: computing one would pin a font
    // deliberately left unsized, and save/load would stop being a no-op.
    if(font->pixelSize() > 0)
      spec["pixelSize"] = font->pixelSize();
    else if(font->pointSize() > 0)
      spec["pointSize"] = font->pointSize();
    spec["bold"] = font->bold();
    spec["italic"] = font->italic();
    // Written either way: load() runs setupFonts() first, which sets the flag
    // on mono and code, so omitting the key would restore it rather than
    // clear it.
    spec["fixedPitch"] = font->fixedPitch();
    if(font->letterSpacingType() == QFont::AbsoluteSpacing
       && font->letterSpacing() != 0.)
      spec["letterSpacing"] = font->letterSpacing();
    spec["weight"] = int(font->weight());
    spec["hinting"] = hintingToString(font->hintingPreference());
    spec["antialias"] = !(int(font->styleStrategy()) & int(QFont::NoAntialias));
    if(const auto s = font->styleName(); !s.isEmpty())
      spec["styleName"] = s;
    fonts[QLatin1String(key)] = spec;
  }
  return fonts;
}

QJsonObject Skin::toJson() const
{
  QJsonObject obj;
  for(auto& col : getColors())
  {
    const QColor& c = col.first;
    QJsonArray a{c.red(), c.green(), c.blue()};
    if(c.alpha() != 255)
      a.push_back(c.alpha());
    obj.insert(col.second, a);
  }
  obj["fonts"] = saveFonts();
  obj["palette"] = savePalette();
  return obj;
}

QJsonObject Skin::merged(const QJsonObject& base, const QJsonObject& over)
{
  QJsonObject res = base;
  for(auto it = over.begin(); it != over.end(); ++it)
  {
    const QString key = it.key();
    if(it->isObject() && res[key].isObject())
      res[key] = merged(res[key].toObject(), it->toObject());
    else
      res[key] = *it;
  }
  return res;
}

QVector<QPair<QColor, QString>> Skin::getColors() const
{
  QVector<QPair<QColor, QString>> vec;
  vec.reserve(50);

#define X(Col) vec.push_back(qMakePair(Col.color(), QStringLiteral(#Col)));
  SCORE_FOR_EACH_SKIN_COLOR(X)
#undef X

  return vec;
}
QVector<QPair<QColor, QString>> Skin::getDefaultPaletteColors() const
{
  QVector<QPair<QColor, QString>> vec_color;
  vec_color.reserve(18);

  for(auto& c : m_defaultPalette)
    vec_color.push_back({c.second.color(), c.first});

  return vec_color;
}

static bool pulse(QBrush& ref, bool pulse, int& idx)
{
  bool invert = false;
  auto col = ref.color();
  auto alpha = col.alphaF();
  if(pulse)
  {
    alpha += 0.02f;
    idx++;
    if(alpha >= 1.0f || idx > 24)
    {
      invert = true;
      alpha = 1;
      idx = 24;
    }
    col.setAlphaF(alpha);
  }
  else
  {
    alpha -= 0.02f;
    idx--;
    if(alpha <= 0.5f || idx < 0)
    {
      invert = true;
      alpha = 0.5f;
      idx = 0;
    }
    col.setAlphaF(alpha);
  }
  ref.setColor(col);
  return invert;
}

void Skin::timerEvent(QTimerEvent* event)
{
  int tmp{12};
  pulse(Pulse1.main.brush, m_pulseDirection, this->PulseIndex);
  auto invert = pulse(Pulse2.main.brush, m_pulseDirection, tmp);
  if(invert)
    m_pulseDirection = !m_pulseDirection;
}

const Brush* Skin::fromString(const QString& s) const
{
  auto it = m_colorMap->left.find(s);
  return it != m_colorMap->left.end() ? it->second : nullptr;
}

Brush* Skin::fromString(const QString& s)
{
  auto it = m_colorMap->left.find(s);
  return it != m_colorMap->left.end() ? it->second : nullptr;
}

QString Skin::toString(const Brush* c) const
{
  auto it = m_colorMap->right.find(const_cast<Brush*>(c));
  return it != m_colorMap->right.end() ? it->second : nullptr;
}

void Brush::reload(QColor color) noexcept
{
  *this = Brush{QBrush{color}};
}

Brush::Brush() noexcept { }
Brush::Brush(const Brush& other) noexcept
    : main{other.main}
    , darker{other.darker}
    , darker300{other.darker300}
    , lighter{other.lighter}
    , lighter180{other.lighter180}
{
}
Brush::Brush(Brush&& other) noexcept
    : main{other.main}
    , darker{other.darker}
    , darker300{other.darker300}
    , lighter{other.lighter}
    , lighter180{other.lighter180}
{
}
Brush& Brush::operator=(const Brush& other) noexcept
{
  main = other.main;
  darker = other.darker;
  darker300 = other.darker300;
  lighter = other.lighter;
  lighter180 = other.lighter180;

  return *this;
}
Brush& Brush::operator=(Brush&& other) noexcept
{
  main = other.main;
  darker = other.darker;
  darker300 = other.darker300;
  lighter = other.lighter;
  lighter180 = other.lighter180;
  return *this;
}
Brush::~Brush() = default;

Brush::Brush(const QBrush& b) noexcept
    : main{b}
    , darker{b.color().darker()}
    , darker300{b.color().darker(150)}
    , lighter{b.color().lighter()}
    , lighter180{b.color().lighter(180)}
{
}

Brush& Brush::operator=(const QBrush& b) noexcept
{
  main = b;
  darker = b.color().darker();
  darker300 = b.color().darker(150);
  lighter = b.color().lighter();
  lighter180 = b.color().lighter(180);
  return *this;
}

BrushSet::BrushSet() noexcept { }

BrushSet::BrushSet(const BrushSet& other) noexcept
    : brush{other.brush}
    , pen_cosmetic{other.pen_cosmetic}
    , pen0{other.pen0}
    , pen0_solid_round{other.pen0_solid_round}
    , pen1{other.pen1}
    , pen1_dotted{other.pen1_dotted}
    , pen1_solid_flat_miter{other.pen1_solid_flat_miter}
    , pen1_5{other.pen1_5}
    , pen2{other.pen2}
    , pen2_solid_round_round{other.pen2_solid_round_round}
    , pen2_solid_flat_miter{other.pen2_solid_flat_miter}
    , pen2_dashdot_square_miter{other.pen2_dashdot_square_miter}
    , pen2_dotted_square_miter{other.pen2_dotted_square_miter}
    , pen3{other.pen3}
    , pen3_solid_flat_miter{other.pen3_solid_flat_miter}
    , pen3_solid_round_round{other.pen3_solid_round_round}
    , pen3_dashed_flat_miter{other.pen3_dashed_flat_miter}
{
}

BrushSet::BrushSet(BrushSet&& other) noexcept
    : brush{other.brush}
    , pen_cosmetic{other.pen_cosmetic}
    , pen0{other.pen0}
    , pen0_solid_round{other.pen0_solid_round}
    , pen1{other.pen1}
    , pen1_dotted{other.pen1_dotted}
    , pen1_solid_flat_miter{other.pen1_solid_flat_miter}
    , pen1_5{other.pen1_5}
    , pen2{other.pen2}
    , pen2_solid_round_round{other.pen2_solid_round_round}
    , pen2_solid_flat_miter{other.pen2_solid_flat_miter}
    , pen2_dashdot_square_miter{other.pen2_dashdot_square_miter}
    , pen2_dotted_square_miter{other.pen2_dotted_square_miter}
    , pen3{other.pen3}
    , pen3_solid_flat_miter{other.pen3_solid_flat_miter}
    , pen3_solid_round_round{other.pen3_solid_round_round}
    , pen3_dashed_flat_miter{other.pen3_dashed_flat_miter}
{
}

BrushSet& BrushSet::operator=(const BrushSet& other) noexcept
{
  brush = other.brush;
  pen_cosmetic = other.pen_cosmetic;
  pen0 = other.pen0;
  pen0_solid_round = other.pen0_solid_round;
  pen1 = other.pen1;
  pen1_dotted = other.pen1_dotted;
  pen1_solid_flat_miter = other.pen1_solid_flat_miter;
  pen1_5 = other.pen1_5;
  pen2 = other.pen2;
  pen2_solid_round_round = other.pen2_solid_round_round;
  pen2_solid_flat_miter = other.pen2_solid_flat_miter;
  pen2_dashdot_square_miter = other.pen2_dashdot_square_miter;
  pen2_dotted_square_miter = other.pen2_dotted_square_miter;
  pen3 = other.pen3;
  pen3_solid_flat_miter = other.pen3_solid_flat_miter;
  pen3_solid_round_round = other.pen3_solid_round_round;
  pen3_dashed_flat_miter = other.pen3_dashed_flat_miter;
  return *this;
}

BrushSet& BrushSet::operator=(BrushSet&& other) noexcept
{
  brush = other.brush;
  pen_cosmetic = other.pen_cosmetic;
  pen0 = other.pen0;
  pen0_solid_round = other.pen0_solid_round;
  pen1 = other.pen1;
  pen1_dotted = other.pen1_dotted;
  pen1_solid_flat_miter = other.pen1_solid_flat_miter;
  pen1_5 = other.pen1_5;
  pen2 = other.pen2;
  pen2_solid_round_round = other.pen2_solid_round_round;
  pen2_solid_flat_miter = other.pen2_solid_flat_miter;
  pen2_dashdot_square_miter = other.pen2_dashdot_square_miter;
  pen2_dotted_square_miter = other.pen2_dotted_square_miter;
  pen3 = other.pen3;
  pen3_solid_flat_miter = other.pen3_solid_flat_miter;
  pen3_solid_round_round = other.pen3_solid_round_round;
  pen3_dashed_flat_miter = other.pen3_dashed_flat_miter;
  return *this;
}

BrushSet::~BrushSet() { }

BrushSet::BrushSet(const QBrush& b) noexcept
    : brush{b}
{
  setupPens();
}

BrushSet& BrushSet::operator=(const QBrush& b) noexcept
{
  brush = b;
  setupPens();
  return *this;
}

void BrushSet::setupPens()
{
  pen_cosmetic.setBrush(brush);
  pen_cosmetic.setCosmetic(true);

  pen0.setBrush(brush);
  pen0.setWidth(0);

  pen0_solid_round.setBrush(brush);
  pen0_solid_round.setWidth(0);
  pen0_solid_round.setCapStyle(Qt::RoundCap);
  pen0_solid_round.setJoinStyle(Qt::RoundJoin);

  pen1.setBrush(brush);
  pen1.setWidth(1);

  pen1_dotted.setBrush(brush);
  pen1_dotted.setWidthF(1.5);
  pen1_dotted.setStyle(Qt::DotLine);

  pen1_solid_flat_miter.setBrush(brush);
  pen1_solid_flat_miter.setWidth(1);
  pen1_solid_flat_miter.setCapStyle(Qt::FlatCap);
  pen1_solid_flat_miter.setJoinStyle(Qt::MiterJoin);

  pen1_5.setBrush(brush);
  pen1_5.setWidthF(1.5);

  pen2.setBrush(brush);
  pen2.setWidth(2);

  pen2_solid_round_round.setBrush(brush);
  pen2_solid_round_round.setWidth(2);
  pen2_solid_round_round.setCapStyle(Qt::RoundCap);
  pen2_solid_round_round.setJoinStyle(Qt::RoundJoin);

  pen2_solid_flat_miter.setBrush(brush);
  pen2_solid_flat_miter.setWidth(2);
  pen2_solid_flat_miter.setCapStyle(Qt::FlatCap);
  pen2_solid_flat_miter.setJoinStyle(Qt::MiterJoin);

  pen2_dashdot_square_miter.setBrush(brush);
  pen2_dashdot_square_miter.setWidth(2);
  pen2_dashdot_square_miter.setStyle(Qt::DashDotLine);
  pen2_dashdot_square_miter.setCapStyle(Qt::FlatCap);
  pen2_dashdot_square_miter.setJoinStyle(Qt::MiterJoin);

  pen2_dotted_square_miter.setBrush(brush);
  pen2_dotted_square_miter.setWidth(2);
  pen2_dotted_square_miter.setStyle(Qt::DotLine);
  pen2_dotted_square_miter.setCapStyle(Qt::SquareCap);
  pen2_dotted_square_miter.setJoinStyle(Qt::MiterJoin);

  pen3.setBrush(brush);
  pen3.setWidth(3);

  pen3_solid_round_round.setBrush(brush);
  pen3_solid_round_round.setWidth(3);
  pen3_solid_round_round.setCapStyle(Qt::RoundCap);
  pen3_solid_round_round.setJoinStyle(Qt::RoundJoin);

  pen3_solid_flat_miter.setBrush(brush);
  pen3_solid_flat_miter.setWidth(3);
  pen3_solid_flat_miter.setCapStyle(Qt::FlatCap);
  pen3_solid_flat_miter.setJoinStyle(Qt::MiterJoin);

  pen3_dashed_flat_miter.setBrush(brush);
  pen3_dashed_flat_miter.setWidth(3);
  pen3_dashed_flat_miter.setStyle(Qt::CustomDashLine);
  pen3_dashed_flat_miter.setDashPattern({2., 4.});
  pen3_dashed_flat_miter.setCapStyle(Qt::FlatCap);
  pen3_dashed_flat_miter.setJoinStyle(Qt::MiterJoin);
}

#undef SCORE_INSERT_COLOR
}
