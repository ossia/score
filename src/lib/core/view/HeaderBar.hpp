#pragma once
#include <QPoint>
#include <QPointer>
#include <QWidget>

#include <score_lib_base_export.h>

#include <cstdint>
#include <vector>

class QAction;
class QMenu;
class QMenuBar;
class QShortcut;
class QTabWidget;
class QToolButton;
class QWindow;

namespace score
{
//! What draws the window's frame
enum class WindowFrame : uint8_t
{
  System,    //!< The system's title bar, over the window
  Integrated //!< The window's own header, with the documents' tabs in it
};

//! The setting that asks for the system's title bar, read at startup
inline constexpr const char* systemTitleBarKey = "Skin/SystemTitleBar";

//! Whether the window can have a header of its own on this platform
SCORE_LIB_BASE_EXPORT bool canIntegrateWindowFrame();

//! The frame asked for in the settings, or by SCORE_WINDOW_FRAME ("system" or
//! "integrated"), where the platform can do it.
SCORE_LIB_BASE_EXPORT WindowFrame windowFrame();

//! Moves the window by a widget in it, as by a title bar
class SCORE_LIB_BASE_EXPORT WindowGrip
{
public:
  void press(const QMouseEvent& e);
  void move(const QMouseEvent& e, const QWidget& widget);
  void release();

private:
  QPoint m_press;
  bool m_pressed{};
};

/**
 * @brief The open documents, in the window's header.
 *
 * A view of the documents' QTabBar, which keeps the names, the unsaved marks
 * and the current one: nothing is stored twice.
 */
class SCORE_LIB_BASE_EXPORT HeaderTabs final : public QWidget
{
public:
  HeaderTabs(QTabWidget& documents, QWidget* parent);

  //! The tabs changed: their names, their number or the current one
  void refresh();

  //! The width that shows every name whole
  int preferredWidth() const;
  QRect tabRect(int index) const;
  QRect closeRect(int index) const;
  int tabAt(QPoint pos) const;
  QTabWidget& documents() const noexcept { return m_documents; }

protected:
  bool event(QEvent* e) override;
  void paintEvent(QPaintEvent*) override;
  void resizeEvent(QResizeEvent*) override;
  void mousePressEvent(QMouseEvent* e) override;
  void mouseMoveEvent(QMouseEvent* e) override;
  void mouseReleaseEvent(QMouseEvent* e) override;
  void mouseDoubleClickEvent(QMouseEvent* e) override;
  void wheelEvent(QWheelEvent* e) override;
  void leaveEvent(QEvent*) override;

private:
  void relayout();
  int naturalWidth(int index) const;
  void setHovered(int tab, bool close);

  QTabWidget& m_documents;
  std::vector<QRect> m_rects;
  int m_scroll{};
  int m_hovered{-1};
  int m_pressed{-1};
  bool m_closeHovered{};
  bool m_closePressed{};
};

/**
 * @brief The window's header: what the system's title bar does, and the
 * documents' tabs.
 *
 * What is not a tab or a button moves the window. macOS keeps its own window
 * buttons, over the bar, and the menus in its own menu bar; elsewhere the bar
 * has them all.
 */
class SCORE_LIB_BASE_EXPORT HeaderBar final : public QWidget
{
public:
  HeaderBar(QTabWidget& documents, QAction* newDocument, QWidget* parent);

  HeaderTabs& tabs() const noexcept { return *m_tabs; }
  //! Where the application's menus go; null where the system shows them
  QMenuBar* menuBar() const noexcept { return m_menuBar; }
  //! The help is under the application's logo, the other menus in the bar as
  //! long as the documents' tabs have room beside them, else under the logo
  void addMenu(QMenu& menu, bool help);
  bool menusFolded() const noexcept { return m_folded; }

  void refresh();
  //! The window has a native handle, or another one
  void windowCreated();
  void windowStateChanged();

  QSize sizeHint() const override;

protected:
  bool event(QEvent* e) override;
  bool eventFilter(QObject* obj, QEvent* e) override;
  void paintEvent(QPaintEvent*) override;
  void resizeEvent(QResizeEvent*) override;
  void mousePressEvent(QMouseEvent* e) override;
  void mouseMoveEvent(QMouseEvent* e) override;
  void mouseReleaseEvent(QMouseEvent* e) override;
  void mouseDoubleClickEvent(QMouseEvent* e) override;

private:
  void relayout();
  void popupMenus();
  QPoint popupPosition() const;
  void toggleMaximized();
  Qt::Edges edgesAt(QPointF pos) const;

  HeaderTabs* m_tabs{};
  QToolButton* m_newDocument{};
  QMenuBar* m_menuBar{};
  QToolButton* m_menuButton{};
  QPointer<QMenu> m_help;
  std::vector<QWidget*> m_windowButtons;
  //! Alt+letter for the menus that are not written in the bar
  std::vector<QShortcut*> m_mnemonics;
  QPointer<QWindow> m_window;
  WindowGrip m_grip;
  bool m_resizeCursor{};
  bool m_folded{};
  //! Tiling window managers do not maximize nor minimize
  bool m_canMaximize{true};
  //! macOS: the height that has the window's buttons in its middle
  int m_nativeHeight{};
  //! Where the line between the menus and the tabs is; 0 without one
  int m_separator{};
};

#if defined(__APPLE__)
//! The window's own buttons in a bar of the height of a compact toolbar
void setupIntegratedTitleBar(QWindow& window, bool fullScreen);
//! The width the window's buttons take on the left of the bar
int windowButtonsWidth(QWindow& window);
//! The middle of the window's buttons, from its top; 0 when it shows none
double windowButtonsCenter(QWindow& window);
//! What a double click on a title bar does, in the system's settings
void titleBarDoubleClicked(QWindow& window);
#endif
}
