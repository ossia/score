#pragma once
#include <Library/RecursiveFilterProxy.hpp>

#include <score/widgets/SearchLineEdit.hpp>

#include <QSortFilterProxyModel>
#include <QTreeView>

#include <functional>

namespace Library
{
class RecursiveFilterProxy;
struct ItemModelFilterLineEdit final : public score::SearchLineEdit
{
public:
  ItemModelFilterLineEdit(RecursiveFilterProxy& proxy, QTreeView& tv, QWidget* p)
      : score::SearchLineEdit{p}
      , m_proxy{proxy}
      , m_view{tv}
  {
    // Any change of the text, typed or not, so that what is listed always
    // matches what the field shows
    connect(this, &QLineEdit::textChanged, this, [this] { search(); });
  }

  void search() override
  {
    if(text() != m_proxy.pattern())
    {
      // Filtering again resets the model, and with it the root of the view
      const QPersistentModelIndex root = m_proxy.mapToSource(m_view.rootIndex());
      m_proxy.setPattern(text());
      m_view.setRootIndex(m_proxy.mapFromSource(root));

      // No model: a document without a folder
      if(!text().isEmpty() && m_view.model())
      {
        m_view.expandAll();

        if(m_proxy.hasChildren(m_view.rootIndex()))
        {
          auto item_to_select = m_view.rootIndex();
          while(m_proxy.hasChildren(item_to_select))
          {
            // A folder not read yet says that it has something, without giving it
            const auto first = m_proxy.index(0, 0, item_to_select);
            if(!first.isValid())
              break;
            item_to_select = first;
          }
          m_view.setCurrentIndex(item_to_select);
        }
      }
    }

    if(text().isEmpty())
    {
      m_proxy.invalidate();
      m_view.collapseAll();
    }
    if(reset)
    {
      reset();
    }
  }

  std::function<void()> reset;
  RecursiveFilterProxy& m_proxy;
  QTreeView& m_view;
};

}
