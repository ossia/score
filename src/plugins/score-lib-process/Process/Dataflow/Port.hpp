#pragma once
#include <State/Address.hpp>
#include <State/Domain.hpp>
#include <State/Unit.hpp>

#include <Device/Address/AddressSettings.hpp>

#include <Process/Dataflow/PortForward.hpp>
#include <Process/Dataflow/PortType.hpp>

#include <score/model/IdentifiedObject.hpp>
#include <score/model/path/Path.hpp>
#include <score/plugins/SerializableInterface.hpp>
#include <score/selection/Selectable.hpp>
#include <score/serialization/VisitorInterface.hpp>

#include <ossia/detail/small_vector.hpp>
#include <ossia/network/value/value.hpp>

#include <QPointF>

#include <score_lib_process_export.h>
#include <smallfun.hpp>

#include <memory>
#include <optional>
#include <utility>
#include <vector>
#include <verdigris>

#if __cpp_constexpr >= 201907
#define VIRTUAL_CONSTEXPR constexpr
#else
#define VIRTUAL_CONSTEXPR
#endif

struct DataStreamInput;
struct DataStreamOutput;
namespace ossia
{
struct inlet;
struct outlet;
}
namespace Process
{
struct PatternRef;
struct SceneFollow;
class Port;
class Inlet;
class Outlet;
class ValueInlet;
class ValueOutlet;
class AudioInlet;
class AudioOutlet;
class MidiInlet;
class MidiOutlet;
class ControlInlet;
class ControlOutlet;
}
UUID_METADATA(
    SCORE_LIB_PROCESS_EXPORT, Process::Port, Process::Inlet,
    "8884228a-d197-4b0a-b6ca-d1fb15291559")
UUID_METADATA(
    SCORE_LIB_PROCESS_EXPORT, Process::Port, Process::Outlet,
    "34e2c5a7-18c4-4759-b6cc-46feaeee06e2")
UUID_METADATA(
    SCORE_LIB_PROCESS_EXPORT, Process::Port, Process::ValueInlet,
    "769dd38a-bfb3-4dc6-b52a-b6abb7afe2a3")
UUID_METADATA(
    SCORE_LIB_PROCESS_EXPORT, Process::Port, Process::ValueOutlet,
    "cff96158-cc72-46d7-99dc-b6038171375b")
UUID_METADATA(
    SCORE_LIB_PROCESS_EXPORT, Process::Port, Process::MidiInlet,
    "c18adc77-e0e0-4ddf-a46c-43cb0719a890")
UUID_METADATA(
    SCORE_LIB_PROCESS_EXPORT, Process::Port, Process::MidiOutlet,
    "d8a3ed3d-b9c2-46f2-bdb3-d282a48481c6")
UUID_METADATA(
    SCORE_LIB_PROCESS_EXPORT, Process::Port, Process::AudioInlet,
    "a1574bb0-cbd4-4c7d-9417-0c25cfd1187b")
UUID_METADATA(
    SCORE_LIB_PROCESS_EXPORT, Process::Port, Process::AudioOutlet,
    "a1d97535-18ac-444a-8417-0cbc1692d897")
UUID_METADATA(
    SCORE_LIB_PROCESS_EXPORT, Process::Port, Process::ControlInlet,
    "9a13fb32-269a-47bf-99a9-930188c1f19c")
UUID_METADATA(
    SCORE_LIB_PROCESS_EXPORT, Process::Port, Process::ControlOutlet,
    "3620ea94-5991-41cf-89b3-11f842cc39d0")
namespace Process
{

// Used to know where to layout items for a given
// kind of port.
static constexpr const qreal default_margin = 5.;
static constexpr const qreal default_padding = 5.;

struct PortItemLayout
{
  QPointF port{0., 1.};
  QPointF label{12., 0.};
  QPointF control{0., 12.};
  Qt::Alignment labelAlignment{};
  Qt::Alignment controlAlignment{};
  bool labelVisible{true};
};

class Cable;
class SCORE_LIB_PROCESS_EXPORT Port
    : public IdentifiedObject<Port>
    , public score::SerializableInterface<Port>
{
  W_OBJECT(Port)
  SCORE_SERIALIZE_FRIENDS
public:
  Selectable selection{this};
  bool displayHandledExplicitly{};
  //! A control that a folded node still shows as a port, cable or not: for
  //! processes whose body has no widget for it. Declared by the process when
  //! constructing/loading its ports; not saved.
  bool visibleWhenFolded{};
  bool noValueChangeOnMove{};
  //! The value of this control decides which ports the process has
  bool changesPorts{};
  // Declared again by the process when constructing/loading its ports.
  // Preset reloads match these by identity, not mutable name or row position.
  bool stableIdentity{};
  bool singleCable{};
  //! A control its process asks to keep out of the node body: only the
  //! inspector shows it, until it has a cable or an address. Declared by the
  //! process when constructing/loading its ports; not saved.
  bool hiddenInBody{};
  //! What a control outlet shows is only what the execution told it: a document
  //! is saved without it. Declared by the process when constructing/loading its
  //! ports; not saved.
  bool valueNotSaved{};

  //! At this place among the others, or at the end if there is none such.
  void addCable(const Process::Cable& c, int position = -1);
  void removeCable(const Path<Process::Cable>& c);
  void takeCables(Process::Port&& c);

  //! The name, or what the port is published as when it has none
  const QString& visualName() const noexcept;
  const QString& visualDescription() const noexcept;

  const QString& name() const noexcept;
  const State::AddressAccessor& address() const noexcept;
  const std::vector<Path<Cable>>& cables() const noexcept;
  //! Name published under score:/controls; follows name() unless set explicitly
  const QString& exposed() const noexcept;
  bool hasOwnExposed() const noexcept { return !m_exposed.isEmpty(); }
  bool scriptable() const noexcept { return m_scriptable; }
  const QString& description() const noexcept;

  //! The unit the process expects on this port, overridden by the @[unit] of its
  //! address. Not serialized: the process declares it again when its ports are
  //! built, which is why a port with a fixed unit overrides this rather than
  //! calling setUnit().
  virtual const State::Unit& unit() const noexcept;
  void setUnit(State::Unit u) noexcept;

  //! Written after the value by the widgets that display it, separator
  //! included: " dB", "%". Also for what no unit() stands for. Not serialized,
  //! as the unit.
  const QString& valueSuffix() const noexcept { return m_valueSuffix; }
  void setValueSuffix(QString s) noexcept { m_valueSuffix = std::move(s); }

  virtual PortType type() const noexcept = 0;

  virtual Device::FullAddressAccessorSettings settings() const noexcept;
  virtual void setSettings(const Device::FullAddressAccessorSettings& set) noexcept;

public:
  void setName(const QString& customData);
  W_SLOT(setName);
  void setExposed(const QString& add);
  W_SLOT(setExposed);
  //! exposed() follows the port name again
  void resetExposed();
  void setScriptable(bool b);
  W_SLOT(setScriptable);
  void setDescription(const QString& add);
  W_SLOT(setDescription);
  void setAddress(const State::AddressAccessor& address);
  W_SLOT(setAddress);

  void nameChanged(const QString& name)
      E_SIGNAL(SCORE_LIB_PROCESS_EXPORT, nameChanged, name)
  void exposedChanged(const QString& addr)
      E_SIGNAL(SCORE_LIB_PROCESS_EXPORT, exposedChanged, addr)
  void scriptableChanged(bool b) E_SIGNAL(SCORE_LIB_PROCESS_EXPORT, scriptableChanged, b)
  void descriptionChanged(const QString& txt)
      E_SIGNAL(SCORE_LIB_PROCESS_EXPORT, descriptionChanged, txt)
  void cablesChanged() E_SIGNAL(SCORE_LIB_PROCESS_EXPORT, cablesChanged)
  //! One of them was turned on or off
  void cableSwitched() E_SIGNAL(SCORE_LIB_PROCESS_EXPORT, cableSwitched)
  void addressChanged(const State::AddressAccessor& address)
      E_SIGNAL(SCORE_LIB_PROCESS_EXPORT, addressChanged, address)
  void executionReset() E_SIGNAL(SCORE_LIB_PROCESS_EXPORT, executionReset)

  PROPERTY(
      State::AddressAccessor,
      address W_READ address W_WRITE setAddress W_NOTIFY addressChanged)
  PROPERTY(QString, name W_READ name W_WRITE setName W_NOTIFY nameChanged)
  PROPERTY(QString, exposed W_READ exposed W_WRITE setExposed W_NOTIFY exposedChanged)
  PROPERTY(
      bool, scriptable W_READ scriptable W_WRITE setScriptable W_NOTIFY scriptableChanged)
  PROPERTY(Process::PortType, type W_READ type W_CONSTANT W_FINAL)

  virtual QByteArray saveData() const noexcept;

  virtual void loadData(const QByteArray& arr, PortLoadDataFlags = {}) noexcept;

protected:
  void savePublication(DataStreamInput& s) const;
  void loadPublication(DataStreamOutput& s);

  Port() = delete;
  ~Port() override;
  Port(const Port&) = delete;
  Port(Id<Port> c, const QString& name, QObject* parent);

  Port(DataStream::Deserializer& vis, QObject* parent);
  Port(JSONObject::Deserializer& vis, QObject* parent);
  Port(DataStream::Deserializer&& vis, QObject* parent);
  Port(JSONObject::Deserializer&& vis, QObject* parent);

protected:
  std::vector<Path<Cable>> m_cables;
  QString m_name;
  QString m_exposed;
  QString m_description;
  QString m_valueSuffix;
  State::AddressAccessor m_address;
  State::Unit m_unit;
  bool m_scriptable{};
};

//! How the port is named wherever it is shown: visualName(), or what kind of
//! port it is when it has no name at all (ports of some older documents)
SCORE_LIB_PROCESS_EXPORT QString displayName(const Port& port);

class SCORE_LIB_PROCESS_EXPORT Inlet : public Port
{
  W_OBJECT(Inlet)
public:
  using score_base_type = Inlet;
  MODEL_METADATA_IMPL_HPP(Inlet)

  ~Inlet() override;

  virtual void setupExecution(ossia::inlet&, QObject* exec_context) const noexcept;
  virtual void forChildInlets(const smallfun::function<void(Inlet&)>&) const noexcept;
  virtual void mapExecution(
      ossia::inlet&,
      const smallfun::function<void(Inlet&, ossia::inlet&)>&) const noexcept;

  //! How the address is read. On when there is none; when it gets one, too.
  AddressUse addressUse() const noexcept { return m_addressUse; }
  void setAddressUse(AddressUse use);
  void addressUseChanged() E_SIGNAL(SCORE_LIB_PROCESS_EXPORT, addressUseChanged)

  //! The value it takes in each scene of its interval. Null when it does not
  //! follow them, or not for now.
  const SceneFollow* sceneFollow() const noexcept;
  //! The same, also when it is turned off.
  const SceneFollow* savedSceneFollow() const noexcept { return m_sceneFollow.get(); }
  void setSceneFollow(std::optional<SceneFollow> f);
  void sceneFollowChanged() E_SIGNAL(SCORE_LIB_PROCESS_EXPORT, sceneFollowChanged)

protected:
  Inlet() = delete;
  Inlet(const Inlet&) = delete;
  Inlet(const QString& name, Id<Process::Port> c, QObject* parent);

  Inlet(DataStream::Deserializer& vis, QObject* parent);
  Inlet(JSONObject::Deserializer& vis, QObject* parent);
  Inlet(DataStream::Deserializer&& vis, QObject* parent);
  Inlet(JSONObject::Deserializer&& vis, QObject* parent);

private:
  friend class Port;
  AddressUse m_addressUse{};
  std::unique_ptr<SceneFollow> m_sceneFollow;
};

class SCORE_LIB_PROCESS_EXPORT ControlInlet : public Inlet
{
  W_OBJECT(ControlInlet)

  SCORE_SERIALIZE_FRIENDS
public:
  MODEL_METADATA_IMPL_HPP(ControlInlet)
  ControlInlet() = delete;
  ~ControlInlet() override;
  ControlInlet(const ControlInlet&) = delete;
  ControlInlet(const QString& name, Id<Process::Port> c, QObject* parent);

  ControlInlet(DataStream::Deserializer& vis, QObject* parent, bool skip_this = false);
  ControlInlet(JSONObject::Deserializer& vis, QObject* parent, bool skip_this = false);
  ControlInlet(DataStream::Deserializer&& vis, QObject* parent, bool skip_this = false);
  ControlInlet(JSONObject::Deserializer&& vis, QObject* parent, bool skip_this = false);

  VIRTUAL_CONSTEXPR PortType type() const noexcept override
  {
    return Process::PortType::Message;
  }

  const ossia::value& value() const noexcept { return m_value; }
  const ossia::value& init() const noexcept { return m_init; }
  const State::Domain& domain() const noexcept { return m_domain; }

  QByteArray saveData() const noexcept override;
  void loadData(const QByteArray& arr, PortLoadDataFlags = {}) noexcept override;

  //! What it lets choose, if it is a list of named values
  virtual std::vector<std::pair<QString, ossia::value>> namedValues() const;
  //! Those that the value is the number of. Empty: it is something else
  std::vector<PatternRef> patterns() const;

public:
  void valueChanged(const ossia::value& v)
      E_SIGNAL(SCORE_LIB_PROCESS_EXPORT, valueChanged, v)
  void initChanged(const ossia::value& v)
      E_SIGNAL(SCORE_LIB_PROCESS_EXPORT, initChanged, v)
  void executionValueChanged(const ossia::value& v)
      E_SIGNAL(SCORE_LIB_PROCESS_EXPORT, executionValueChanged, v)
  void domainChanged(const State::Domain& d)
      E_SIGNAL(SCORE_LIB_PROCESS_EXPORT, domainChanged, d)

public:
  virtual void setValue(const ossia::value& value);
  W_SLOT(setValue)
  void setInit(const ossia::value& value);
  W_SLOT(setInit)

  inline void setExecutionValue(const ossia::value& value)
  {
    executionValueChanged(value);
  }

  void setDomain(const State::Domain& d)
  {
    if(m_domain != d)
    {
      m_domain = d;
      domainChanged(d);
    }
  }
  W_SLOT(setDomain)

protected:
  //! Update the domain without announcing it.
  //!
  //! domainChanged means "this control's shape changed", and the effect item
  //! answers it by rebuilding every control of the process
  //! (DefaultEffectItem::reset). A port that restates its domain as a
  //! consequence of something it already reported through a narrower signal
  //! must not pay that price: the rebuild destroys the control the pointer is
  //! dragging, and the edit dies with it.
  void setDomainWithoutNotifying(const State::Domain& d) noexcept { m_domain = d; }

public:

  PROPERTY(State::Domain, domain W_READ domain W_WRITE setDomain W_NOTIFY domainChanged)
  PROPERTY(ossia::value, value W_READ value W_WRITE setValue W_NOTIFY valueChanged)
  PROPERTY(ossia::value, init W_READ init W_WRITE setInit W_NOTIFY initChanged)
private:
  ossia::value m_value;
  ossia::value m_init;
  State::Domain m_domain;
};

class SCORE_LIB_PROCESS_EXPORT Outlet : public Port
{
  W_OBJECT(Outlet)

  SCORE_SERIALIZE_FRIENDS
public:
  using score_base_type = Outlet;
  MODEL_METADATA_IMPL_HPP(Outlet)

  ~Outlet() override;
  virtual void setupExecution(ossia::outlet&, QObject* exec_context) const noexcept;
  virtual void forChildInlets(const smallfun::function<void(Inlet&)>&) const noexcept;
  virtual void mapExecution(
      ossia::outlet&,
      const smallfun::function<void(Inlet&, ossia::inlet&)>&) const noexcept;

  //! Whether what the outlet sends also goes to the parent: to the interval the
  //! process is in, then up the hierarchy. For audio, MIDI, textures and
  //! geometries; false unless a process or the user says otherwise.
  bool propagate() const noexcept { return m_propagate; }
  void setPropagate(bool propagate);
  void propagateChanged(bool propagate)
      E_SIGNAL(SCORE_LIB_PROCESS_EXPORT, propagateChanged, propagate)
  PROPERTY(
      bool, propagate W_READ propagate W_WRITE setPropagate W_NOTIFY propagateChanged)

protected:
  bool m_propagate{false};

  Outlet() = delete;
  Outlet(const Outlet&) = delete;
  Outlet(const QString& name, Id<Process::Port> c, QObject* parent);

  Outlet(DataStream::Deserializer& vis, QObject* parent);
  Outlet(JSONObject::Deserializer& vis, QObject* parent);
  Outlet(DataStream::Deserializer&& vis, QObject* parent);
  Outlet(JSONObject::Deserializer&& vis, QObject* parent);
};

class SCORE_LIB_PROCESS_EXPORT AudioInlet : public Inlet
{
  W_OBJECT(AudioInlet)

  SCORE_SERIALIZE_FRIENDS
public:
  MODEL_METADATA_IMPL_HPP(AudioInlet)
  AudioInlet() = delete;
  ~AudioInlet() override;
  AudioInlet(const AudioInlet&) = delete;
  AudioInlet(const QString& name, Id<Process::Port> c, QObject* parent);

  AudioInlet(DataStream::Deserializer& vis, QObject* parent);
  AudioInlet(JSONObject::Deserializer& vis, QObject* parent);
  AudioInlet(DataStream::Deserializer&& vis, QObject* parent);
  AudioInlet(JSONObject::Deserializer&& vis, QObject* parent);

  VIRTUAL_CONSTEXPR PortType type() const noexcept override
  {
    return Process::PortType::Audio;
  }
};

class SCORE_LIB_PROCESS_EXPORT AudioOutlet : public Outlet
{
  W_OBJECT(AudioOutlet)

  SCORE_SERIALIZE_FRIENDS
public:
  MODEL_METADATA_IMPL_HPP(AudioOutlet)
  AudioOutlet() = delete;
  ~AudioOutlet() override;
  AudioOutlet(const AudioOutlet&) = delete;
  AudioOutlet(const QString& name, Id<Process::Port> c, QObject* parent);

  AudioOutlet(DataStream::Deserializer& vis, QObject* parent);
  AudioOutlet(JSONObject::Deserializer& vis, QObject* parent);
  AudioOutlet(DataStream::Deserializer&& vis, QObject* parent);
  AudioOutlet(JSONObject::Deserializer&& vis, QObject* parent);

  VIRTUAL_CONSTEXPR PortType type() const noexcept override
  {
    return Process::PortType::Audio;
  }

  void forChildInlets(const smallfun::function<void(Inlet&)>&) const noexcept override;
  void mapExecution(
      ossia::outlet&,
      const smallfun::function<void(Inlet&, ossia::inlet&)>&) const noexcept override;

  QByteArray saveData() const noexcept override;
  void loadData(const QByteArray& arr, PortLoadDataFlags = {}) noexcept override;

  bool propagate() const;
  void setPropagate(bool propagate);
  void propagateChanged(bool propagate)
      E_SIGNAL(SCORE_LIB_PROCESS_EXPORT, propagateChanged, propagate)

  double gain() const;
  void setGain(double g);
  void gainChanged(double g) E_SIGNAL(SCORE_LIB_PROCESS_EXPORT, gainChanged, g)

  pan_weight pan() const;
  void setPan(pan_weight g);
  void panChanged(pan_weight g) E_SIGNAL(SCORE_LIB_PROCESS_EXPORT, panChanged, g)

  //! How a signal narrower than upmixChannels() is widened: the values of
  //! ossia::audio_outlet::upmix_mode (0: not at all, 1: repeating the
  //! channels, 2: adding silent ones).
  int upmixMode() const noexcept { return m_upmixMode; }
  void setUpmixMode(int m);
  void upmixModeChanged(int m) E_SIGNAL(SCORE_LIB_PROCESS_EXPORT, upmixModeChanged, m)

  int upmixChannels() const noexcept { return m_upmixChannels; }
  void setUpmixChannels(int c);
  void upmixChannelsChanged(int c)
      E_SIGNAL(SCORE_LIB_PROCESS_EXPORT, upmixChannelsChanged, c)

  //! Both at once: no signal is sent between the two.
  void setUpmix(int mode, int channels);
  //! Once per edit, whichever of the two changed.
  void upmixChanged() E_SIGNAL(SCORE_LIB_PROCESS_EXPORT, upmixChanged)

  std::unique_ptr<Process::ControlInlet> gainInlet;
  std::unique_ptr<Process::ControlInlet> panInlet;

  PROPERTY(
      bool, propagate W_READ propagate W_WRITE setPropagate W_NOTIFY propagateChanged)
  PROPERTY(double, gain W_READ gain W_WRITE setGain W_NOTIFY gainChanged)
  PROPERTY(pan_weight, pan W_READ pan W_WRITE setPan W_NOTIFY panChanged)
  PROPERTY(
      int, upmixMode W_READ upmixMode W_WRITE setUpmixMode W_NOTIFY upmixModeChanged)
  PROPERTY(
      int, upmixChannels W_READ upmixChannels W_WRITE setUpmixChannels W_NOTIFY
               upmixChannelsChanged)
private:
  double m_gain{};
  pan_weight m_pan;
  int m_upmixMode{};
  int m_upmixChannels{};
  bool m_propagate{false};
};

class SCORE_LIB_PROCESS_EXPORT MidiInlet : public Inlet
{
  W_OBJECT(MidiInlet)

  SCORE_SERIALIZE_FRIENDS
public:
  MODEL_METADATA_IMPL_HPP(MidiInlet)
  MidiInlet() = delete;
  ~MidiInlet() override;
  MidiInlet(const MidiInlet&) = delete;
  MidiInlet(const QString& name, Id<Process::Port> c, QObject* parent);

  MidiInlet(DataStream::Deserializer& vis, QObject* parent);
  MidiInlet(JSONObject::Deserializer& vis, QObject* parent);
  MidiInlet(DataStream::Deserializer&& vis, QObject* parent);
  MidiInlet(JSONObject::Deserializer&& vis, QObject* parent);

  VIRTUAL_CONSTEXPR PortType type() const noexcept override
  {
    return Process::PortType::Midi;
  }
};

class SCORE_LIB_PROCESS_EXPORT MidiOutlet : public Outlet
{
  W_OBJECT(MidiOutlet)

  SCORE_SERIALIZE_FRIENDS
public:
  MODEL_METADATA_IMPL_HPP(MidiOutlet)
  MidiOutlet() = delete;
  ~MidiOutlet() override;
  MidiOutlet(const MidiOutlet&) = delete;
  MidiOutlet(const QString& name, Id<Process::Port> c, QObject* parent);

  MidiOutlet(DataStream::Deserializer& vis, QObject* parent);
  MidiOutlet(JSONObject::Deserializer& vis, QObject* parent);
  MidiOutlet(DataStream::Deserializer&& vis, QObject* parent);
  MidiOutlet(JSONObject::Deserializer&& vis, QObject* parent);

  VIRTUAL_CONSTEXPR PortType type() const noexcept override
  {
    return Process::PortType::Midi;
  }
};

class SCORE_LIB_PROCESS_EXPORT ControlOutlet : public Outlet
{
  W_OBJECT(ControlOutlet)

  SCORE_SERIALIZE_FRIENDS
public:
  MODEL_METADATA_IMPL_HPP(ControlOutlet)
  ControlOutlet() = delete;
  ControlOutlet(const Outlet&) = delete;
  ControlOutlet(const QString& name, Id<Process::Port> c, QObject* parent);
  ~ControlOutlet() override;

  ControlOutlet(DataStream::Deserializer& vis, QObject* parent);
  ControlOutlet(JSONObject::Deserializer& vis, QObject* parent);
  ControlOutlet(DataStream::Deserializer&& vis, QObject* parent);
  ControlOutlet(JSONObject::Deserializer&& vis, QObject* parent);

  VIRTUAL_CONSTEXPR PortType type() const noexcept override
  {
    return Process::PortType::Message;
  }

  QByteArray saveData() const noexcept override;
  void loadData(const QByteArray& arr, PortLoadDataFlags = {}) noexcept override;

  const ossia::value& value() const { return m_value; }
  const State::Domain& domain() const { return m_domain; }

public:
  void valueChanged(const ossia::value& v)
      E_SIGNAL(SCORE_LIB_PROCESS_EXPORT, valueChanged, v)
  void executionValueChanged(const ossia::value& v)
      E_SIGNAL(SCORE_LIB_PROCESS_EXPORT, executionValueChanged, v)
  void domainChanged(const State::Domain& d)
      E_SIGNAL(SCORE_LIB_PROCESS_EXPORT, domainChanged, d)

public:
  void setExecutionValue(const ossia::value& value) { executionValueChanged(value); }

  void setValue(const ossia::value& value)
  {
    if(value != m_value)
    {
      m_value = value;
      valueChanged(value);
    }
  }
  W_SLOT(setValue)

  void setDomain(const State::Domain& d)
  {
    if(m_domain != d)
    {
      m_domain = d;
      domainChanged(d);
    }
  }
  W_SLOT(setDomain)

  PROPERTY(State::Domain, domain W_READ domain W_WRITE setDomain W_NOTIFY domainChanged)
  PROPERTY(ossia::value, value W_READ value W_WRITE setValue W_NOTIFY valueChanged)
private:
  ossia::value m_value;
  State::Domain m_domain;
};

class SCORE_LIB_PROCESS_EXPORT ValueInlet : public Inlet
{
  W_OBJECT(ValueInlet)

  SCORE_SERIALIZE_FRIENDS
public:
  MODEL_METADATA_IMPL_HPP(ValueInlet)
  ValueInlet() = delete;
  ~ValueInlet() override;
  ValueInlet(const ValueInlet&) = delete;
  ValueInlet(const QString& name, Id<Process::Port> c, QObject* parent);

  ValueInlet(DataStream::Deserializer& vis, QObject* parent);
  ValueInlet(JSONObject::Deserializer& vis, QObject* parent);
  ValueInlet(DataStream::Deserializer&& vis, QObject* parent);
  ValueInlet(JSONObject::Deserializer&& vis, QObject* parent);

  QByteArray saveData() const noexcept override;
  void loadData(const QByteArray& arr, PortLoadDataFlags = {}) noexcept override;

  VIRTUAL_CONSTEXPR PortType type() const noexcept override
  {
    return Process::PortType::Message;
  }
};

class SCORE_LIB_PROCESS_EXPORT ValueOutlet : public Outlet
{
  W_OBJECT(ValueOutlet)

  SCORE_SERIALIZE_FRIENDS
public:
  MODEL_METADATA_IMPL_HPP(ValueOutlet)
  ValueOutlet() = delete;
  ~ValueOutlet() override;
  ValueOutlet(const ValueOutlet&) = delete;
  ValueOutlet(const QString& name, Id<Process::Port> c, QObject* parent);

  ValueOutlet(DataStream::Deserializer& vis, QObject* parent);
  ValueOutlet(JSONObject::Deserializer& vis, QObject* parent);
  ValueOutlet(DataStream::Deserializer&& vis, QObject* parent);
  ValueOutlet(JSONObject::Deserializer&& vis, QObject* parent);

  VIRTUAL_CONSTEXPR PortType type() const noexcept override
  {
    return Process::PortType::Message;
  }
};

}

DEFAULT_MODEL_METADATA(Process::Port, "Port")

W_REGISTER_ARGTYPE(Id<Process::Port>)
W_REGISTER_ARGTYPE(Process::Port)
W_REGISTER_ARGTYPE(Process::Inlet)
W_REGISTER_ARGTYPE(Process::Outlet)
W_REGISTER_ARGTYPE(Process::ControlInlet)
W_REGISTER_ARGTYPE(Process::ControlOutlet)
W_REGISTER_ARGTYPE(Process::ValueInlet)
W_REGISTER_ARGTYPE(Process::ValueOutlet)
W_REGISTER_ARGTYPE(Process::MidiInlet)
W_REGISTER_ARGTYPE(Process::MidiOutlet)
W_REGISTER_ARGTYPE(Process::AudioInlet)
W_REGISTER_ARGTYPE(Process::AudioOutlet)

W_REGISTER_ARGTYPE(Process::Port*)
W_REGISTER_ARGTYPE(Process::Inlet*)
W_REGISTER_ARGTYPE(Process::Outlet*)
W_REGISTER_ARGTYPE(Process::ControlInlet*)
W_REGISTER_ARGTYPE(Process::ControlOutlet*)
W_REGISTER_ARGTYPE(Process::ValueInlet*)
W_REGISTER_ARGTYPE(Process::ValueOutlet*)
W_REGISTER_ARGTYPE(Process::MidiInlet*)
W_REGISTER_ARGTYPE(Process::MidiOutlet*)
W_REGISTER_ARGTYPE(Process::AudioInlet*)
W_REGISTER_ARGTYPE(Process::AudioOutlet*)
// Q_DECLARE_METATYPE(Process::pan_weight)
W_REGISTER_ARGTYPE(Process::pan_weight)
