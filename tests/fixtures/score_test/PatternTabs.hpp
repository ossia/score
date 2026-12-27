#pragma once
#include <Process/Style/GridStyle.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/Interval/PatternRow.hpp>
#include <Scenario/Document/Interval/Scenes.hpp>

#include <score/model/Skin.hpp>

#include <QFile>
#include <QImage>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPainter>
#include <QPointer>
#include <QScopeGuard>
#include <QToolButton>

#include <catch2/catch_test_macros.hpp>
#include <score_test/Mouse.hpp>

#include <utility>
#include <vector>

namespace score::test
{
//! Two nonempty patterns following two different scenes. At rest these are
//! toggles, not flags. Playing or queued without the scene is a different state.
inline void check_scene_tabs(
    const auto& model, Scenario::IntervalModel& itv, const auto& stack,
    auto render, auto select)
{
  REQUIRE(Scenario::followsScenes(*model.patternSelect));
  REQUIRE(itv.scenes());
  REQUIRE(itv.scenes()->scenes.size() == 2);
  REQUIRE(Scenario::scenePatterns(*model.patternSelect) == std::vector{0, 1});
  REQUIRE_FALSE(model.isPatternEmpty(0));
  REQUIRE_FALSE(model.isPatternEmpty(1));
  const int index = stack.currentIndex();
  auto& skin = score::Skin::instance();
  const auto saved = skin.toJson();
  const auto restore = qScopeGuard([&] { skin.load(saved, score::Skin::Colours); });
  for(const auto& [path, light] :
      {std::pair{":/skin/DefaultSkin.json", false},
       std::pair{":/skin/SolarizedLightSkin.json", true}})
  {
    CAPTURE(path);
    QFile file{QString::fromUtf8(path)};
    REQUIRE(file.open(QIODevice::ReadOnly));
    skin.load(QJsonDocument::fromJson(file.readAll()).object(), score::Skin::Colours);
    REQUIRE(skin.isLight() == light);
    const auto& style = Process::GridStyle::instance();
    REQUIRE(style.on.rgb() != style.cell[0].rgb());
    const auto tab = [&](int i, int shown) {
      const auto img = render(i);
      const int w = img.width(), h = img.height();
      CAPTURE(i, shown, w, h);
      REQUIRE(w > Scenario::scene_launch_width);
      REQUIRE(h >= 16);
      // Over a line in the color of the scene, as in the row of its interval
      const auto looks = Scenario::patternTabs(*model.patternSelect);
      REQUIRE(looks[i].color);
      const auto fill = looks[i].ground(i == shown, false).rgb();
      const auto line = looks[i].color->rgb();
      // Inside the fill, then both left columns and both bottom rows under
      // the launch sign, clear of the rounded corners and the label.
      CHECK(img.pixel(3, 3) == fill);
      bool left = true, bottom = true;
      for(int d : {0, 1})
      {
        for(int y = 3; y < h - 3; ++y)
          left &= img.pixel(d, y) == fill;
        for(int x = 3; x < Scenario::scene_launch_width - 2; ++x)
          bottom &= img.pixel(x, h - 1 - d) == line;
      }
      CHECK(left);
      CHECK(bottom);
      return img;
    };
    REQUIRE(model.shownPattern() == 0);
    const auto first = tab(0, 0), second = tab(1, 0);
    itv.setSceneStatus({.pending = itv.scenes()->scenes[1].id});
    CHECK(render(0) == first);
    const auto pending = tab(1, 0);
    // Filled and hollow phases both differ from the idle sign.
    const auto launch = Scenario::PatternTab::launchRect(second.rect()).toRect();
    const auto sign = launch.adjusted(3, 2, -3, -2);
    const auto label = second.rect().adjusted(launch.width(), 0, 0, 0);
    CHECK(pending.copy(sign) != second.copy(sign));
    CHECK(pending.copy(label) == second.copy(label));
    itv.setSceneStatus({});
    CHECK(render(0) == first);
    CHECK(render(1) == second);
    select(1);
    CHECK(model.shownPattern() == 1);
    CHECK(model.currentPattern() == 0);
    CHECK(stack.currentIndex() == index);
    CHECK(!itv.sceneStatus().pending);
    tab(0, 1);
    tab(1, 1);
    select(0);
    CHECK(model.shownPattern() == 0);
    CHECK(stack.currentIndex() == index);
  }
}

//! Patternist's advanced grid has no row. Its bank is made of real widgets.
inline void check_pattern_bank(
    QWidget& editor, const auto& model, Scenario::IntervalModel& itv, const auto& stack)
{
  const auto tabs = Scenario::patternTabs(*model.patternSelect);
  REQUIRE(tabs.size() == 2);
  const QPointer<QWidget> bank{&editor};
  const auto button = [&](int i) -> QToolButton& {
    REQUIRE(bank);
    for(auto b : bank->findChildren<QToolButton*>())
      if(b->text() == tabs[i].text && b->isVisible() && b->isEnabled())
        return *b;
    FAIL("no button for " << tabs[i].text.toStdString());
    throw;
  };
  const auto away = [&] {
    REQUIRE(bank);
    mouseEvent(
        editor, QEvent::MouseMove, editor.rect().bottomRight(), Qt::NoButton,
        Qt::NoButton, Qt::NoModifier);
  };
  away();
  const auto render = [&](int i) {
    auto& b = button(i);
    REQUIRE_FALSE(b.underMouse());
    QImage img{b.size(), QImage::Format_ARGB32_Premultiplied};
    img.fill(Qt::black);
    b.render(&img);
    // The unselected number uses the scene colour. Check it before a status
    // change has a chance to refresh the bank, not just against the next frame.
    if(i == 1 && !b.isChecked() && !itv.sceneStatus().pending)
    {
      const auto fresh = Scenario::patternTabs(*model.patternSelect);
      REQUIRE(fresh.size() == 2);
      QImage expected{img.size(), img.format()};
      expected.fill(Qt::black);
      // Compare two widget renders. A painter on the image itself can
      // rasterize the same text differently with subpixel antialiasing.
      struct Reference final : QWidget
      {
        explicit Reference(const Scenario::PatternTab& t) : tab{t} { }
        const Scenario::PatternTab& tab;
        void paintEvent(QPaintEvent*) override
        {
          QPainter p{this};
          p.setRenderHint(QPainter::Antialiasing);
          p.setFont(font());
          tab.paint(p, QRectF{rect()}, false, false, score::ButtonTile::None);
        }
      } reference{fresh[i]};
      reference.setFont(b.font());
      reference.resize(b.size());
      reference.render(&expected);
      const auto label = b.rect().adjusted(Scenario::scene_launch_width, 2, -3, -2);
      CHECK(img.copy(label) == expected.copy(label));
    }
    return img;
  };
  const int index = stack.currentIndex();
  int launches{};
  Process::SceneRequest request;
  QObject receiver;
  QObject::connect(
      &itv, &Scenario::IntervalModel::sceneRequested, &receiver,
      [&](const Process::SceneRequest& r) {
        ++launches;
        request = r;
      });
  check_scene_tabs(model, itv, stack, render, [&](int i) {
    auto& b = button(i);
    mouseClick(b, b.rect().center());
    away();
  });
  CHECK(launches == 0);

  // On the same tab, only the triangle launches the scene.
  itv.setSceneStatus({.current = itv.scenes()->scenes[0].id, .running = true});
  auto& b = button(1);
  mouseClick(b, Scenario::PatternTab::launchRect(b.rect()).center().toPoint());
  REQUIRE(bank);
  REQUIRE(launches == 1);
  CHECK(bool(request.kind == Process::SceneRequest::Launch));
  CHECK(request.scene == ossia::value{1});
  CHECK(model.shownPattern() == 0);
  CHECK(model.currentPattern() == 0);
  CHECK(stack.currentIndex() == index);
  itv.setSceneStatus({});
}
}
