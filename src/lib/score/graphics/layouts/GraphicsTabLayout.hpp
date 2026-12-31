#pragma once

#include <score/graphics/GraphicsLayout.hpp>

#include <functional>

namespace score
{
class QGraphicsEnum;

class SCORE_LIB_BASE_EXPORT GraphicsTabLayout : public GraphicsLayout
{
public:
  using GraphicsLayout::GraphicsLayout;
  ~GraphicsTabLayout();

  void addTab(QString tab);
  int currentIndex() const noexcept { return m_currentIndex; }
  void setCurrentIndex(int index);
  void setFitCurrentPage(bool fit) noexcept { m_fitCurrent = fit; }
  void setTabBarVisible(bool visible) noexcept { m_showTabBar = visible; }
  std::function<void(int)> onCurrentIndexChanged;

  void layout() override;
  void centerContent() override;

private:
  QVariant itemChange(GraphicsItemChange change, const QVariant& value) override;

  int m_currentIndex{};
  bool m_showTabBar{true};
  bool m_fitCurrent{};
  QGraphicsEnum* m_tabBar{};
  std::vector<QGraphicsItem*> m_pages;
  std::vector<QString> m_tabs;
};

}
