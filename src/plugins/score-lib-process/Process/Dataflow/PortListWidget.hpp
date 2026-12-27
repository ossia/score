#pragma once
#include <QPointer>
#include <QString>
#include <QWidget>

#include <score/widgets/FormRows.hpp>

#include <score_lib_process_export.h>

#include <array>
#include <optional>
#include <vector>

class QToolButton;

namespace score
{
class ArrowButton;
}

namespace Inspector
{
class Layout;
class Section;
}
namespace Process
{
class Port;
class Inlet;
class Outlet;
class ControlInlet;
class ControlOutlet;
class PortAddressComboBox;
}
namespace score
{
struct DocumentContext;
}
namespace Process
{
class ProcessModel;

/**
 * @brief Whether the cables of a port keep its address from taking effect.
 *
 * In the scores where an inlet has no choice of what it reads
 * (AddressUse::WhenIdle), the execution engine reads its address only when it
 * has no cable, or when the process at the other end of one of its immediate
 * glutton cables is not playing. An outlet writes to its address under the same
 * condition on its outgoing cables; a propagated audio outlet has a cable to
 * its parent interval, which plays whenever the process does. Texture and
 * geometry ports use their address next to their cables.
 */
struct SCORE_LIB_PROCESS_EXPORT AddressStatus
{
  enum Kind
  {
    //! No address, or the address is used
    Used,
    //! Used only while a process at the other end of a cable is not playing
    WhileCablesIdle,
    //! Never used while the cables are there
    Unused
  } kind{Used};

  //! Explanation for the user, empty when kind is Used
  QString reason;

  static AddressStatus of(const Process::Port& port, const score::DocumentContext& ctx);
};

class SCORE_LIB_PROCESS_EXPORT PortWidgetSetup final
{
public:
  //! The details of a port, shown under its row while its button is down
  struct SCORE_LIB_PROCESS_EXPORT Drawer
  {
    QWidget* widget{};
    Inspector::Layout* layout{};
    score::ArrowButton* button{};

    void setOpen(bool open) const;

    //! Open while the port has cables: at once, or when it gets its first one
    void openWithCables(const Process::Port& port) const;
  };

  /**
   * @brief Adds the row of a port: its name, the button of its details, then
   * `main` (the address picker, a control...).
   *
   * The drawer it returns is not added: the caller fills its layout, with
   * addCablesRow for the cables of an outlet, and adds its widget where the
   * settings go. For an inlet, see setupSources.
   */
  static Drawer setupWithDrawer(
      const Process::Port& port, QWidget* main, const score::DocumentContext& ctx,
      Inspector::Layout& lay, QWidget* parent);

  //! The row of a port whose only setting is the address picker, and its cables.
  static PortAddressComboBox* setupAddressPort(
      const Process::Port& port, const score::DocumentContext& ctx,
      Inspector::Layout& lay, QWidget* parent);

  //! What Propagate does for this outlet, where it is.
  static QString propagateHelp(const Process::Outlet& outlet);
  //! The check box that sends what an outlet outputs to the parent interval too.
  static void setupPropagate(
      const Process::Outlet& outlet, const score::DocumentContext& ctx,
      Inspector::Layout& lay, QWidget* parent);

  /**
   * @brief "From", after the row of an inlet: names what feeds it, and opens the
   * list of its cables, its address and its scenes, each with a check box.
   *
   * Hidden when nothing can feed an inlet that is not a control.
   */
  static void setupSources(
      const Process::Inlet& inlet, const score::DocumentContext& ctx,
      Inspector::Layout& lay, QWidget* parent);

  //! The cables of a port, each with a link to the other end; hidden without cables.
  static QWidget* makeCablesWidget(
      const Process::Port& port, const score::DocumentContext& ctx, QWidget* parent);

  //! The row of the cables of a port, among its details
  static void addCablesRow(
      const Process::Port& port, const score::DocumentContext& ctx,
      Inspector::Layout& lay, QWidget* parent);

  //! `address_widget` followed by an indicator shown when AddressStatus says
  //! the cables bypass the address.
  static QWidget* withAddressStatus(
      const Process::Port& port, QWidget* address_widget,
      const score::DocumentContext& ctx, QWidget* parent);

  static void setupAlone(
      const Process::Port& port, const score::DocumentContext& ctx,
      Inspector::Layout& lay, QWidget* parent);

  /**
   * @brief The rows of a port in an inspector, as its PortFactory lays them
   * out: the gain and propagation of an audio outlet, the control of a
   * control inlet... Ports without a factory get setupAlone.
   */
  static void setupInInspector(
      const Process::Port& port, const score::DocumentContext& ctx,
      Inspector::Layout& lay, QWidget* parent);
  static void setupInLayout(
      const Process::Port& port, const score::DocumentContext& ctx,
      Inspector::Layout& lay, QWidget* parent);
  //! The row of a control, with its address, cables and scripting name in the
  //! details
  static void setupControl(
      const Process::Port& port, QWidget* control, const score::DocumentContext& ctx,
      Inspector::Layout& lay, QWidget* parent);

  static QWidget* makeAddressWidget(
      const Process::Port& port, const score::DocumentContext& ctx, QWidget* parent);

  //! A whole row: a check box and the scripting name of the port.
  static QWidget* makeScriptableWidget(
      const Process::Port& port, const score::DocumentContext& ctx, QWidget* parent);
};
/**
 * @brief Show the list of ports / addresses
 *
 * For use in the process inspectors.
 */
class SCORE_LIB_PROCESS_EXPORT PortListWidget final : public QWidget
{
public:
  PortListWidget(
      const Process::ProcessModel& proc, const score::DocumentContext& ctx,
      QWidget* parent);
  ~PortListWidget() override;

  //! The rows of the ports that are still there are kept, and moved if they have to.
  void reload();

private:
  struct Shown;
  struct PortRows;
  struct List
  {
    const char* name{};
    Inspector::Section* section{};
    QPointer<QToolButton> add;
    //! In the order of the form, which has no other rows
    std::vector<PortRows> rows;
    std::optional<Inspector::FormRows> form;
    bool expanded{true};
  };

  //! `any`: whether the process has some, listed or not
  void update(
      List& list, bool input, bool any, const std::vector<const Process::Port*>& ports);
  QToolButton* makeAddButton(bool input);
  QWidget*
  makeUserPortEditor(const Process::Port& port, QPointer<QToolButton>& remove);
  void follow(List& list, const Process::Port& port, QWidget& rows);
  void showWhyKept(QToolButton& remove, const Process::Port& port) const;

  const Process::ProcessModel& m_process;
  const score::DocumentContext& m_ctx;
  Inspector::Section* m_inputs{};
  Inspector::Section* m_outputs{};
};
}
