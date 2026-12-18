#include <Library/DiscoverNavigation.hpp>
#include <Library/Panel/LibraryPanelDelegate.hpp>
#include <Library/SystemLibraryWidget.hpp>
#include <score/application/GUIApplicationContext.hpp>
#include <core/view/FixedTabWidget.hpp>
#include <core/view/Window.hpp>

namespace Library
{
void openDiscover(const score::GUIApplicationContext& ctx, const QString& factory, const QString& effect)
{
  score::PanelDelegate* panel = ctx.findPanel<UserPanel>();
  if(!panel) return;
  auto* user = static_cast<SystemLibraryWidget*>(panel->widget());
  if(auto* view = qobject_cast<score::View*>(ctx.mainWindow))
    for(auto* tabs : {view->leftTabs, view->rightTabs, view->bottomTabs})
      if(tabs) tabs->showTab(user);
  user->openDiscover(factory, effect);
}
}
