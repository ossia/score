#include "GraphicsTabLayout.hpp"

#include <score/graphics/layouts/GraphicsBoxLayout.hpp>
#include <score/graphics/widgets/QGraphicsEnum.hpp>
#include <score/tools/Debug.hpp>
namespace score
{

GraphicsTabLayout::~GraphicsTabLayout() { }

void GraphicsTabLayout::addTab(QString tab)
{
  m_tabs.push_back(tab);
}

void GraphicsTabLayout::setCurrentIndex(int index)
{
  if(index < 0 || index >= std::ssize(m_tabs))
    return;
  const bool changed = index != m_currentIndex;
  if(m_currentIndex < std::ssize(m_pages))
    m_pages[m_currentIndex]->setVisible(false);
  m_currentIndex = index;
  if(m_fitCurrent && index < std::ssize(m_pages))
  {
    for(int i = 0; i < std::ssize(m_pages); ++i)
      setLayoutExcluded(*m_pages[i], i != index);
    // The selection can also change before the pages are registered. During
    // layout() itself we just reapply it, without starting another layout.
    if(changed)
      GraphicsLayout::relayoutAround(m_pages[index]);
  }
  if(index < std::ssize(m_pages))
    m_pages[index]->setVisible(!isLayoutExcluded(*m_pages[index]));
  if(m_tabBar)
    m_tabBar->setValue(index);
}

// A UI rebuilt in place deletes every child of its root layout, the tab bar
// included, before building the pages again.
QVariant GraphicsTabLayout::itemChange(GraphicsItemChange change, const QVariant& value)
{
  if(change == ItemChildRemovedChange)
  {
    auto child = value.value<QGraphicsItem*>();
    if(child == m_tabBar)
      m_tabBar = nullptr;
    std::erase(m_pages, child);
  }
  return GraphicsLayout::itemChange(change, value);
}

void GraphicsTabLayout::centerContent()
{
  // The enclosing column assigns our final width after measuring the pages.
  // Give filling controls the same width even on a currently hidden page.
  for(auto* page : m_pages)
  {
    if(auto* column = dynamic_cast<GraphicsVBoxLayout*>(page))
    {
      auto r = column->rect();
      // relayoutAround() measures the page and adds the fit margin back.
      // Including it here would grow the panel on every tab switch.
      const auto right = std::max(m_padding, m_fitRight);
      r.setWidth(std::max(0., rect().width() - m_padding - right));
      column->setRect(r);
      column->centerContent();
      // A labelled editor lives in a column inside the page. Allocate the
      // same inset on both sides, independently of the page's title height.
      for(auto* item : layoutItems(*column))
      {
        if(auto* row = dynamic_cast<GraphicsVBoxLayout*>(item))
        {
          auto bounds = row->rect();
          bounds.setWidth(std::max(0., r.width() - 2. * row->x()));
          row->setRect(bounds);
          row->centerContent();
        }
      }
    }
  }
}

void GraphicsTabLayout::layout()
{
  auto items = this->childItems();
  if(m_tabBar)
    items.removeOne(m_tabBar);
  updateChildrenRects(items);
  m_pages.assign(items.begin(), items.end());

  SCORE_ASSERT(items.size() == std::ssize(m_tabs));
  const int N = items.size();

  if(m_showTabBar && !m_tabBar)
  {
    m_tabBar = new score::QGraphicsEnum{m_tabs, this};
    connect(m_tabBar, &score::QGraphicsEnum::currentIndexChanged, this, [this](int idx) {
      setCurrentIndex(idx);
      if(onCurrentIndexChanged)
        onCurrentIndexChanged(idx);
    });
  }
  double y = m_padding;
  if(m_tabBar)
  {
    m_tabBar->setVisible(m_showTabBar);
    if(m_showTabBar)
    {
      m_tabBar->setPos(m_padding, m_padding);
      m_tabBar->columns = m_tabs.size();
      m_tabBar->updateRect();
      y += m_tabBar->boundingRect().height();
    }
  }
  // Layout the pages
  for(int i = 0; i < N; i++)
  {
    auto page = items[i];
    page->setPos(m_padding, y);
    page->setVisible(false);
  }

  setCurrentIndex(m_currentIndex);
}

}
