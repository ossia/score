#pragma once

#include <score/model/Identifier.hpp>
#include <score/widgets/MarginLess.hpp>

#include <core/document/Document.hpp>

#include <QActionGroup>
#include <QMainWindow>
#include <QPair>
#include <QStackedWidget>
#include <QString>
#include <QVBoxLayout>

#include <score_lib_base_export.h>

#include <vector>
#include <verdigris>

class QCloseEvent;
class QMenuBar;
class QDockWidget;
class QEvent;
class QSplitter;
class QObject;
class QTabWidget;
class QLabel;
namespace score
{
struct PanelStatus;
class FixedTabWidget;
class HeaderBar;
class NotificationStack;
class DocumentModel;
class DocumentView;
class PanelView;
class PanelDelegate;
class Presenter;
struct ApplicationContext;
/**
 * @brief The main display of the application.
 */
class SCORE_LIB_BASE_EXPORT View final : public QMainWindow
{
  W_OBJECT(View)
public:
  explicit View(QObject* parent);
  ~View() override;

  void setPresenter(Presenter*);

  void addDocumentView(score::DocumentView*);
  void setupPanel(PanelDelegate* v);
  //! The document's tab: its file name, and a dot when it has changes to save
  void updateDocumentTab(score::DocumentView& doc);
  void updateDocumentTabs();

  void closeDocument(score::DocumentView* doc);
  void restoreLayout();
  void closeEvent(QCloseEvent*) override;
  void allPanelsAdded();

  void addTopToolbar(QToolBar* b);

  //! Where the application's menus go: the window's menu bar, or its header's
  QMenuBar* applicationMenuBar();

  //! Dock a widget as a tab of the right pane, next to the inspector.
  //! The returned action toggles it; the widget is not owned by the view.
  QAction* addRightPanel(QWidget* w, const PanelStatus& status);
  void removeRightPanel(QWidget* w);
  void showRightPanel(QWidget* w);
  //! Opens a panel, wherever it is docked
  void showPanel(QWidget* w);

public:
  void activeDocumentChanged(const Id<DocumentModel>& arg_1)
      E_SIGNAL(SCORE_LIB_BASE_EXPORT, activeDocumentChanged, arg_1)
  void closeRequested(const Id<DocumentModel>& arg_1)
      E_SIGNAL(SCORE_LIB_BASE_EXPORT, closeRequested, arg_1)

  void ready() E_SIGNAL(SCORE_LIB_BASE_EXPORT, ready)
  void sizeChanged(QSize arg_1) E_SIGNAL(SCORE_LIB_BASE_EXPORT, sizeChanged, arg_1)

public:
  void on_fileNameChanged(DocumentView* d, const QString& newName);
  W_SLOT(on_fileNameChanged);

  QWidget* centralDocumentWidget{};
  QSplitter* rightSplitter{};
  QWidget* topleftToolbar{};
  FixedTabWidget* leftTabs{};
  FixedTabWidget* rightTabs{};
  FixedTabWidget* bottomTabs{};
  QTabWidget* centralTabs{};
  QWidget* transportBar{};
  //! The window's header with the documents' tabs, instead of the system's
  //! title bar; null with that one
  HeaderBar* headerBar{};
  //! Writes the panels' names on the buttons along the window edges
  QAction* showPanelNames{};
  //! Ctrl+Tab, Ctrl+Shift+Tab: through the open documents
  QAction* nextDocument{};
  QAction* previousDocument{};

  PanelDelegate* objectPanel{};
  PanelDelegate* inspectorPanel{};
  PanelDelegate* infoPanel{};

private:
  bool event(QEvent* event) override;
  void changeEvent(QEvent*) override;
  void resizeEvent(QResizeEvent*) override;
  void showEvent(QShowEvent*) override;
  void paintEvent(QPaintEvent*) override;

  ossia::hash_map<QWidget*, DocumentView*> m_documents;
  std::vector<QPair<PanelDelegate*, QWidget*>> m_leftPanels;
  std::vector<QPair<PanelDelegate*, QWidget*>> m_rightPanels;

  QSplitter* m_splitter{};
  Presenter* m_presenter{};
  QLabel* m_status{};
  NotificationStack* m_notifications{};
};

}
