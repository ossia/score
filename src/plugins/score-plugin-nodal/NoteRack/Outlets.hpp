#pragma once
#include <Dataflow/UserPorts.hpp>

#include <NoteRack/Pad.hpp>
#include <NoteRack/PadPorts.hpp>

#include <array>
#include <memory>
#include <utility>
#include <vector>

namespace NoteRack
{
class Model;

/**
 * @brief The outlets of a note rack.
 *
 * First the main ones: one for each type of what the pads make, there for as
 * long as a pad makes some or something is set on it. Then those that pads have
 * for themselves, of one type each: what the pad makes of this type then goes
 * there instead of the main one.
 */
class SCORE_PLUGIN_NODAL_EXPORT Outlets final : public Dataflow::UserPortList
{
public:
  Outlets(Model& rack, Process::Inlets& in, Process::Outlets& out);
  ~Outlets() override;

  //! Main outlets have the same id in every rack: what makes one again gives it
  //! back its cables.
  static Id<Process::Port> mainId(Process::PortType type) noexcept;

  [[nodiscard]] Process::Outlet* main(Process::PortType type) const noexcept;
  //! The main one, that shows once something is cabled to it. None for the notes:
  //! a rack does not give back those that play it.
  [[nodiscard]] const Process::Outlet* onDemand(Process::PortType type) const noexcept;
  //! The one a pad has for itself, null without any.
  [[nodiscard]] Process::Outlet* own(int32_t pad, Process::PortType type) const noexcept;
  //! Where what the pad makes goes.
  [[nodiscard]] Process::Outlet* of(int32_t pad, Process::PortType type) const noexcept;
  [[nodiscard]] Process::Outlets own(int32_t pad) const;
  //! 0 for a main one.
  [[nodiscard]] int32_t padOf(const Process::Port& port) const noexcept;

  //! In the first pad that makes this type and has no outlet for it.
  bool canAdd(bool input, Process::PortType type) const noexcept override;
  score::Command*
  makeAdd(bool input, Process::PortType type, QString name) const override;
  score::Command* makeRemove(const Process::Port& port) const override;
  //! One for each pad and type, by note.
  std::vector<NewPort> newPorts(bool input) const override;
  QString whyKept(const Process::Port& port) const override;

  //! What is inside goes through the mixes of the pads.
  bool passes(const QObject&, Process::PortType) const noexcept override;
  std::vector<const Process::Outlet*>
  leavingBy(const Process::Outlet& outlet) const override;

  //! An id that no outlet has, nor will by itself.
  [[nodiscard]] Id<Process::Port> newOwnId() const noexcept;

  //! For commands. @p pad: 0 for a main one. @p named: see isNamedAfterPad.
  void insert(Process::Outlet& outlet, int32_t pad, bool named = false);
  //! Until it gets another name, the one that a pad has for itself is named
  //! after the pad.
  [[nodiscard]] bool isNamedAfterPad(const Process::Port& port) const noexcept;
  //! After something that can change the names of the pads.
  void updateNames();
  //! Those just loaded which have the name of their pad follow it.
  void readNames();
  //! After the pads changed.
  void sort();
  //! Makes the main outlets that are missing, and takes away those that nobody
  //! uses nor changed. None goes away if the outlets were just @p loaded.
  void updateMain(bool loaded = false);
  //! Makes the main outlets that are not in the list.
  void makeSpares();
  //! Lists those that something uses, for as long as it does.
  void updateDemand();

  void write(DataStreamReader& s) const;
  void write(JSONReader& s) const;
  void load(DataStreamWriter& s);
  void load(JSONWriter& s);
  void loadPreset(const rapidjson::Value& ports);

private:
  [[nodiscard]] std::unique_ptr<Process::Outlet>
  makeMain(Process::PortType type) const;
  [[nodiscard]] score::Command*
  makeAdd(int32_t pad, Process::PortType type, QString name) const;
  void inserted(Process::Port& port) override;
  void removed(Process::Port& port) override;
  [[nodiscard]] std::vector<int32_t> pads() const;
  void setPads(const std::vector<int32_t>& pads);
  [[nodiscard]] std::pair<std::ptrdiff_t, std::size_t>
  rank(const Process::Outlet& outlet) const noexcept;

  const Model& m_rack;
  //! For onDemand(), by index in outputTypes
  std::array<std::unique_ptr<Process::Outlet>, outputTypes.size()> m_spares;
  struct Own
  {
    Process::Outlet* outlet{};
    int32_t pad{};
    bool named{};
  };
  [[nodiscard]] QString nameOf(const Own& own) const;
  //! Those that are of a pad.
  std::vector<Own> m_own;
  //! One bit for each of outputTypes: what the pads made when last looked at,
  //! and the main outlets that were there before a pad made anything for them.
  //! These do not go away with the pad: undoing the removal of their last cable
  //! needs them.
  uint8_t m_made{0xFF};
  uint8_t m_kept{};
  //! Those in the list because of what uses them
  uint8_t m_asked{};
};

[[nodiscard]] SCORE_PLUGIN_NODAL_EXPORT QString mainOutletName(Process::PortType type);
[[nodiscard]] SCORE_PLUGIN_NODAL_EXPORT QString
ownOutletName(const QString& pad, Process::PortType type);
}
