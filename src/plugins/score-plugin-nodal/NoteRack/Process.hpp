#pragma once
#include <Process/Dataflow/PictureStack.hpp>
#include <Process/GenericProcessFactory.hpp>
#include <Process/Process.hpp>
#include <Process/ProcessHost.hpp>
#include <Process/ProcessMetadata.hpp>

#include <Scenario/Document/Interval/NodeDiagram.hpp>

#include <Nodal/GraphName.hpp>
#include <Nodal/Propagation.hpp>
#include <NoteRack/Outlets.hpp>
#include <NoteRack/Pad.hpp>

#include <nano_observer.hpp>

#include <score_plugin_nodal_export.h>

#include <verdigris>

namespace NoteRack
{
class Model;
}

PROCESS_METADATA(
    SCORE_PLUGIN_NODAL_EXPORT, NoteRack::Model, "7a2b4c36-5a0e-4a8b-9f3e-3a1d9f0c6b55",
    "NoteRack", "Note rack", Process::ProcessCategory::Synth, "Structure",
    "Drum pads: each note plays its own sound, synth, image or graph", "ossia score",
    (QStringList{"drum", "pad", "sampler", "kit", "MPC"}),
    {std::vector<Process::PortType>{Process::PortType::Midi}},
    {std::vector<Process::PortType>{}}, // Outputs: on demand, or with its pads
    QUrl(""),
    Process::ProcessFlags::SupportsLasting | Process::ProcessFlags::PutInNewSlot)

namespace NoteRack
{
/**
 * @brief Pads in parallel, each a graph that a note starts.
 *
 * It has no steps: any MIDI plays it. A pad makes sound, notes, values, images
 * and geometries at once.
 */
class SCORE_PLUGIN_NODAL_EXPORT Model final
    : public Process::ProcessModel
    , public Process::ProcessHost
    , public Process::PictureStack
    , public Scenario::CellGridSource
    , public Nano::Observer
{
  SCORE_SERIALIZE_FRIENDS
  PROCESS_METADATA_IMPL(NoteRack::Model)
  W_OBJECT(Model)

public:
  static constexpr int maxPads = 256;

  Model(
      const TimeVal& duration, const Id<Process::ProcessModel>& id,
      const score::DocumentContext& ctx, QObject* parent);
  template <typename Impl>
  Model(Impl& vis, const score::DocumentContext& ctx, QObject* parent)
      : Process::ProcessModel{vis, parent}
      , m_context{ctx}
  {
    vis.writeTo(*this);
    init();
  }
  ~Model() override;

  std::unique_ptr<Process::MidiInlet> inlet;
  score::EntityMap<Process::ProcessModel, true> nodes;

  Process::ProcessHost* asHost() noexcept override { return this; }
  score::EntityMap<Process::ProcessModel, true>& childProcesses() noexcept override
  {
    return nodes;
  }
  Process::ProcessModel& hostProcess() noexcept override { return *this; }
  score::Command* forgetChild(const Process::ProcessModel&) const override;
  bool mixesGraphs() const noexcept override { return true; }
  //! As the pads, whenever their graphs were made.
  std::optional<int64_t> pictureRank(const QObject& object) const noexcept override;

  Scenario::CellGrid cellGrid() const override;
  void onCellGridChanged(QObject& context, std::function<void()> f) const override;

  const std::vector<Pad>& pads() const noexcept { return m_pads; }
  void setPads(std::vector<Pad> pads);
  //! Null when there is none of this id.
  const Pad* pad(int32_t id) const noexcept;
  //! Null when it has none.
  Process::ProcessModel* graph(const Pad& p) const noexcept;
  //! Nothing plays in it.
  bool isEmpty(const Pad& p) const;
  //! The one it was given, else that of the first process in it.
  QString padName(const Pad& p) const;
  QString childName(const Process::ProcessModel& graph) const override;
  bool showChild(const Process::ProcessModel& graph) const override;
  const Process::ProcessModel* shownChild() const noexcept override;
  int32_t newPadId() const noexcept;

  //! The one last selected in a view, where the next one starts. Not in the
  //! document.
  int32_t shownPad() const noexcept { return m_shownPad; }
  void setShownPad(int32_t id) const
  {
    if(std::exchange(m_shownPad, id) != id)
      shownPadChanged(id);
  }
  mutable Nano::Signal<void(int32_t)> shownPadChanged;
  //! The bank last shown in a view.
  std::optional<int> shownBank() const noexcept { return m_shownBank; }
  void setShownBank(int bank) const noexcept { m_shownBank = bank; }

  //! What part of the height is for the pads when it is shown alone: 0 for the
  //! usual one, 1 for all of it. Saved, but no edit of the document.
  double padsPart() const noexcept { return m_padsPart; }
  void setPadsPart(double part) const noexcept { m_padsPart = std::clamp(part, 0., 1.); }
  //! The first one from the usual ones on that no pad answers to.
  uint8_t freeNote() const noexcept;
  //! The first one from there on where no pad is, though one can answer to it.
  uint8_t freePlace(int from) const noexcept;

  //! Whether something of this type comes out of the graph.
  bool makes(const Pad& p, Process::PortType type) const;
  bool makes(Process::PortType type) const;

  //! Of the pads that have none of their own.
  Gate gate() const noexcept { return m_gate; }
  void setGate(Gate g);
  Gate gateOf(const Pad& p) const noexcept { return p.gate.value_or(m_gate); }

  Process::UserPorts* userPorts() noexcept override { return &m_ports; }
  Outlets& outletList() noexcept { return m_ports; }
  const Outlets& outletList() const noexcept { return m_ports; }

  void loadPreset(const Process::Preset& preset) override;
  Process::Preset savePreset() const noexcept override;
  bool presetChangesPorts(const Process::Preset& preset) const noexcept override;

  //! On the rack that plays, without any change to the document. The note goes to
  //! this pad only, and lasts until one without velocity. False when nothing
  //! plays the rack.
  bool play(int32_t pad, uint8_t velocity) const;
  struct Lights
  {
    struct PadLight
    {
      //! How much it is on: all of it while the pad is held.
      uint8_t hit{};
      //! Its images and values are there.
      bool open{};
      bool operator==(const PadLight&) const noexcept = default;
    };
    std::vector<PadLight> pads;
    //! Of the notes that no pad plays.
    std::array<uint8_t, 128> unanswered{};
    bool operator==(const Lights&) const noexcept = default;
  };
  const Lights& lights() const noexcept { return m_lights; }
  bool isPlaying() const noexcept { return m_isPlaying; }
  //! From the execution.
  void setLights(bool playing, Lights lights);

  //! After a change of what uses the outlets.
  void updateDemand();

  //! Of what propagates in the graphs of the pads.
  void propagationChanged() E_SIGNAL(SCORE_PLUGIN_NODAL_EXPORT, propagationChanged)
  void gateChanged(NoteRack::Gate g)
      E_SIGNAL(SCORE_PLUGIN_NODAL_EXPORT, gateChanged, g)
  PROPERTY(NoteRack::Gate, gate READ gate WRITE setGate NOTIFY gateChanged)
  void padsChanged() E_SIGNAL(SCORE_PLUGIN_NODAL_EXPORT, padsChanged)
  void lightsChanged() E_SIGNAL(SCORE_PLUGIN_NODAL_EXPORT, lightsChanged)
  void playAsked(int32_t pad, uint8_t velocity) const
      E_SIGNAL(SCORE_PLUGIN_NODAL_EXPORT, playAsked, pad, velocity)

private:
  void init();
  void sanitize();
  void childAdded(Process::ProcessModel& child);
  void childRemoved(const Process::ProcessModel& child);
  void watch(Process::ProcessModel& child);
  void updateOutlets();
  void updateNames();
  void padsRenamed(const std::vector<Pad>& before);
  void graphRenamed(const Process::ProcessModel& graph);
  void updatePropagation();
  void updatePorts() override;
  const Process::Port*
  portOnDemand(Process::PortType type, bool input) const noexcept override;

  void setDurationAndScale(const TimeVal& newDuration) noexcept override;
  void setDurationAndGrow(const TimeVal& newDuration) noexcept override;
  void setDurationAndShrink(const TimeVal& newDuration) noexcept override;
  void ancestorStartDateChanged() override;
  void ancestorTempoChanged() override;

  const score::DocumentContext& m_context;
  std::vector<Pad> m_pads;
  Nodal::GraphNames m_names;
  Lights m_lights;
  //! Of the graphs of the pads.
  std::vector<std::unique_ptr<Nodal::PropagationWatch>> m_propagation;
  Outlets m_ports{*this, m_inlets, m_outlets};
  mutable double m_padsPart{};
  mutable int32_t m_shownPad{};
  mutable std::optional<int> m_shownBank;
  Gate m_gate{Gate::Hold};
  bool m_isPlaying{};
  bool m_naming{};
};

class ProcessFactory final : public Process::ProcessFactory_T<Model>
{
public:
  Process::Descriptor descriptor(QString path) const noexcept override
  {
    using enum Process::PortType;
    auto res = Process::ProcessFactory_T<Model>::descriptor(std::move(path));
    res.outletsOnDemand = {Audio, Message, Texture, Geometry};
    return res;
  }
};
}
Q_DECLARE_METATYPE(NoteRack::Gate)
W_REGISTER_ARGTYPE(NoteRack::Gate)
