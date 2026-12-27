#include "EffectModel.hpp"

#include "lv2_atom_helpers.hpp"

#include <Process/Dataflow/WidgetInlets.hpp>
#include <Process/Execution/TelemetryInterface.hpp>
#include <Process/LoadedName.hpp>

#include <Scenario/Settings/ScenarioSettingsModel.hpp>

#include <Audio/Settings/Model.hpp>
#include <Execution/DocumentPlugin.hpp>
#include <LV2/ApplicationPlugin.hpp>
#include <LV2/Context.hpp>
#include <LV2/Node.hpp>
#include <LV2/Window.hpp>

#include <score/application/ApplicationContext.hpp>
#include <score/serialization/JSONVisitor.hpp>
#include <score/tools/Bind.hpp>
#include <score/tools/DeleteAll.hpp>
#include <score/tools/FilePath.hpp>
#include <score/tools/NaturalSort.hpp>
#include <score/tools/std/StringHash.hpp>

#include <core/document/Document.hpp>

#include <ossia/dataflow/execution_state.hpp>
#include <ossia/dataflow/graph_node.hpp>
#include <ossia/detail/logger.hpp>
#include <ossia/detail/math.hpp>
#include <ossia/detail/pod_vector.hpp>
#include <ossia/network/domain/domain.hpp>

#include <QRegularExpression>
#include <QCoreApplication>
#include <QDialogButtonBox>
#include <QFile>
#include <QHBoxLayout>
#include <QListWidget>
#include <QUrl>

#include <cmath>
#include <wobjectimpl.h>

#include <memory>
#include <set>
W_OBJECT_IMPL(LV2::Model)
namespace LV2
{
// state:port-save callback: the values of the control inputs, as the user set
// them, go in a saved state, as the ones a preset restores
static const void* lv2_get_port_value(
    const char* port_symbol, void* user_data, uint32_t* size, uint32_t* type)
{
  auto* self = static_cast<const LV2::Model*>(user_data);
  if(!self || !self->plugin || !self->hostContext || !port_symbol)
    return nullptr;

  LilvWorld* world = self->hostContext->world.me;
  LilvNode* sym_node = lilv_new_string(world, port_symbol);
  if(!sym_node)
    return nullptr;
  const LilvPort* port = lilv_plugin_get_port_by_symbol(self->plugin, sym_node);
  lilv_node_free(sym_node);
  if(!port)
    return nullptr;

  auto it = self->control_map.find(lilv_port_get_index(self->plugin, port));
  if(it == self->control_map.end() || !it->second.first
     || self->trigger_ports.contains(it->first))
    return nullptr;

  self->portValueForState = self->toPlugin(
      it->first, ossia::convert<float>(it->second.first->value()));
  *size = sizeof(float);
  *type = self->hostContext->atom_Float_id;
  return &self->portValueForState;
}

// state:port-restore callback; canonical type dispatch in Ardour lv2_plugin.cc:313
static void lv2_set_port_value(
    const char* port_symbol, void* user_data, const void* value,
    uint32_t /*size*/, uint32_t type)
{
  auto* self = static_cast<LV2::Model*>(user_data);
  if(!self || !self->plugin || !self->hostContext || !port_symbol || !value)
    return;

  LilvWorld* world = self->hostContext->world.me;
  // A symbol, not a URI: lilv matches ports by node type too
  LilvNode* sym_node = lilv_new_string(world, port_symbol);
  if(!sym_node)
    return;

  const LilvPort* port
      = lilv_plugin_get_port_by_symbol(self->plugin, sym_node);
  lilv_node_free(sym_node);
  if(!port)
    return;

  const uint32_t idx = lilv_port_get_index(self->plugin, port);
  auto it = self->control_map.find(idx);
  if(it == self->control_map.end() || !it->second.first
     || self->trigger_ports.contains(idx))
    return;

  const auto& h = *self->hostContext;
  float fvalue = 0.f;
  if(type == h.atom_Float_id)
    fvalue = *static_cast<const float*>(value);
  else if(type == h.atom_Double_id)
    fvalue = static_cast<float>(*static_cast<const double*>(value));
  else if(type == h.atom_Int_id)
    fvalue = static_cast<float>(*static_cast<const int32_t*>(value));
  else if(type == h.atom_Long_id)
    fvalue = static_cast<float>(*static_cast<const int64_t*>(value));
  else
  {
    return;
  }

  // suil port-event guard: on_uiMessage drops UI writes when we're writing
  it->second.second = true;
  it->second.first->setValue(ossia::value{self->fromPlugin(idx, fvalue)});
  it->second.second = false;
}
QString get_lv2_plugin_name(const Lilv::Plugin& node)
{
  QString ret;
  if(auto pname = lilv_plugin_get_name(node.me))
  {
    if(auto str = lilv_node_as_string(pname))
      ret = QString::fromUtf8(str);
    lilv_node_free(pname);
  }
  return ret;
};
namespace
{
// Cleared on descriptorsChanged: rescan invalidates the LilvPlugin* values
ossia::hash_map<QString, const LilvPlugin*>& plug_map_instance()
{
  static ossia::hash_map<QString, const LilvPlugin*> m;
  return m;
}
}

void clearPluginCache()
{
  plug_map_instance().clear();
}

std::optional<Lilv::Plugin> find_lv2_plugin(Lilv::World& world, QString path)
{
  auto& plug_map = plug_map_instance();
  if(auto it = plug_map.find(path); it != plug_map.end())
  {
    if(it->second)
      return it->second;
    else
      return {};
  }

  auto old_str = path;

  auto& app_plug = score::AppComponents().applicationPlugin<LV2::ApplicationPlugin>();
  const LV2::PluginInfo* info = app_plug.findDescriptor(path);

  if(info)
    app_plug.ensureBundleLoaded(info->bundle);
  else
    app_plug.ensureBundleLoaded(path); // path might be a bundle URI / path

  const bool isFile = QFile(QUrl(path).toString(QUrl::PreferLocalFile)).exists();
  if(isFile)
  {
    if(*path.rbegin() != '/')
      path.append('/');
  }

  auto plugs = world.get_all_plugins();
  auto it = plugs.begin();
  while(!plugs.is_end(it))
  {
    auto plug = plugs.get(it);
    const QString plugin_uri = QString::fromUtf8(plug.get_uri().as_string());
    if(info)
    {
      // Descriptor-pinned lookup: only the exact URI may match. Falling back
      // to name matching here could bind a same-named plug-in from another
      // bundle that happens to iterate first.
      if(plugin_uri == info->uri)
      {
        plug_map[old_str] = plug;
        return plug;
      }
    }
    else if(
        (isFile && QString(plug.get_bundle_uri().as_string()) == path)
        || (!isFile && plugin_uri == old_str)
        || (!isFile && get_lv2_plugin_name(plug) == path))
    {
      plug_map[old_str] = plug;
      return plug;
    }
    it = plugs.next(it);
  }

  plug_map[old_str] = nullptr;
  return {};
}

struct LV2PluginChooserDialog : public QDialog
{
  LV2PluginChooserDialog(LV2::ApplicationPlugin& app, QWidget* parent)
      : QDialog{parent}
  {
    this->setLayout(&m_lay);
    this->window()->setWindowTitle(QObject::tr("Select a LV2 plug-in"));

    m_buttons.addButton(QDialogButtonBox::StandardButton::Ok);
    m_buttons.addButton(QDialogButtonBox::StandardButton::Close);
    m_buttons.setOrientation(Qt::Vertical);

    m_lay.addWidget(&m_categories);
    m_lay.addWidget(&m_plugins);
    m_lay.addWidget(&m_buttons);

    for(const auto& info : app.cachedDescriptors())
    {
      if(!info.valid)
        continue;
      QString category
          = info.class_label.isEmpty() ? QStringLiteral("Other") : info.class_label;
      m_categories_map[category].push_back({info.name, info.uri});
    }

    for(auto& category : m_categories_map)
      m_categories.addItem(category.first);

    con(m_categories, &QListWidget::currentTextChanged, this,
        &LV2PluginChooserDialog::updateProcesses);

    auto accept_item = [&](QListWidgetItem* item) {
      if(item)
      {
        m_accepted = item->data(Qt::UserRole).toString();
        if(m_accepted.isEmpty())
          m_accepted = item->text();
        QDialog::close();
      }
    };
    con(m_plugins, &QListWidget::itemDoubleClicked, this, accept_item);

    con(m_buttons, &QDialogButtonBox::accepted, this,
        [this, accept_item] { accept_item(m_plugins.currentItem()); });
  }

  void updateProcesses(const QString& str)
  {
    m_plugins.clear();
    for(const auto& [name, uri] : m_categories_map[str])
    {
      auto* item = new QListWidgetItem(name);
      item->setData(Qt::UserRole, uri);
      m_plugins.addItem(item);
    }
  }

  QString m_accepted;
  QHBoxLayout m_lay;
  QListWidget m_categories;
  QListWidget m_plugins;
  QDialogButtonBox m_buttons;

  ossia::flat_map<QString, QVector<std::pair<QString, QString>>> m_categories_map;
};
}
namespace Process
{

template <>
QString EffectProcessFactory_T<LV2::Model>::customConstructionData() const noexcept
{
  auto& app_plug = score::AppComponents().applicationPlugin<LV2::ApplicationPlugin>();

  LV2::LV2PluginChooserDialog dial{app_plug, nullptr};
  dial.exec();
  return dial.m_accepted;
}
static Process::Descriptor make_descriptor(Lilv::Plugin plug)
{
  Process::Descriptor desc;
  auto& app_plug = score::AppComponents().applicationPlugin<LV2::ApplicationPlugin>();
  auto& host = app_plug.lv2_host_context;
  desc.prettyName = LV2::get_lv2_plugin_name(plug);
  desc.categoryText = plug.get_class().get_label().as_string();
  desc.description = plug.get_author_homepage().as_string();
  desc.author = plug.get_author_name().as_string();

  const auto numports = plug.get_num_ports();
  std::vector<Process::PortType> ins;
  std::vector<Process::PortType> outs;

  for(std::size_t i = 0; i < numports; i++)
  {
    Lilv::Port port = plug.get_port_by_index(i);

    if(port.is_a(host.audio_class))
    {
      if(port.is_a(host.input_class))
      {
        ins.push_back(Process::PortType::Audio);
      }
      else if(port.is_a(host.output_class))
      {
        outs.push_back(Process::PortType::Audio);
      }
      else
      {
        // cv_ports.push_back(i);
      }
    }
    else if(port.is_a(host.atom_class))
    {
      // TODO use  atom:supports midi:MidiEvent
      if(port.is_a(host.input_class))
      {
        ins.push_back(Process::PortType::Midi);
      }
      else if(port.is_a(host.output_class))
      {
        outs.push_back(Process::PortType::Midi);
      }
      else
      {
        // midi_other_ports.push_back(i);
      }
    }
    else if(port.is_a(host.cv_class))
    {
      // cv_ports.push_back(i);
    }
    else if(port.is_a(host.control_class))
    {
      if(port.is_a(host.input_class))
      {
        ins.push_back(Process::PortType::Message);
      }
      else if(port.is_a(host.output_class))
      {
        outs.push_back(Process::PortType::Message);
      }
      else
      {
        // control_other_ports.push_back(i);
      }
    }
    else
    {
      // control_other_ports.push_back(i);
    }
  }

  desc.inlets = ins;
  desc.outlets = outs;
  desc.documentationLink = plug.get_author_homepage().as_string();
  if(desc.documentationLink.isEmpty())
    desc.documentationLink = QUrl(
        "https://ossia.io/score-docs/processes/"
        "audio-plugins.html#common-formats-vst-vst3-lv2-jsfx");
  return desc;
}

template <>
Process::Descriptor EffectProcessFactory_T<LV2::Model>::descriptor(
    const Process::ProcessModel& d) const noexcept
{
  auto& p = safe_cast<const LV2::Model&>(d);
  auto& app_plug = score::AppComponents().applicationPlugin<LV2::ApplicationPlugin>();
  Process::Descriptor desc;
  if(auto plug = p.plugin)
    desc = make_descriptor(Lilv::Plugin{plug});
  else if(auto plug = LV2::find_lv2_plugin(app_plug.lilv, d.effect()))
    desc = make_descriptor(*plug);

  return desc;
}
template <>
Process::Descriptor
EffectProcessFactory_T<LV2::Model>::descriptor(QString d) const noexcept
{
  Process::Descriptor desc;
  auto& app_plug = score::AppComponents().applicationPlugin<LV2::ApplicationPlugin>();
  if(auto plug = LV2::find_lv2_plugin(app_plug.lilv, d))
    desc = make_descriptor(*plug);

  return desc;
}
}

namespace LV2
{

Model::Model(
    TimeVal t, const QString& path, const Id<Process::ProcessModel>& id, QObject* parent)
    : ProcessModel{t, id, "LV2Effect", parent}
    , m_effectPath{path}
{
  reload();
}

Model::~Model()
{
  if(externalUI)
  {
    auto w = reinterpret_cast<LV2::Window*>(externalUI);
    delete w;
  }
  // Voices may still hold refs; SharedInstance ensures last drop runs ~InstanceHandle
  effectContext.instance = nullptr;
  effectContext.instance_holder.reset();
}
QString Model::prettyName() const noexcept
{
  return metadata().getLabel();
}

std::vector<Process::Preset> Model::builtinPresets() const noexcept
{
  std::vector<Process::Preset> result;
  if(!plugin)
    return result;

  auto& app_plug
      = score::AppComponents().applicationPlugin<LV2::ApplicationPlugin>();
  auto& host_ctx = app_plug.lv2_host_context;
  LilvWorld* world = host_ctx.world.me;

  // Pre-load preset bundles so lilv_plugin_get_related sees them
  if(auto* info = app_plug.findDescriptor(m_effectPath))
  {
    for(const auto& bundle : info->preset_bundles)
    {
      if(!bundle.isEmpty())
        app_plug.ensureBundleLoaded(bundle);
    }
    // Fall back to old "strip last URI component" heuristic for pre-preset_bundles caches
    if(info->preset_bundles.isEmpty())
    {
      for(const auto& preset_uri : info->preset_uris)
      {
        QString u = preset_uri;
        int slash = u.lastIndexOf('/');
        if(slash > 0)
          app_plug.ensureBundleLoaded(u.left(slash + 1));
      }
    }
  }

  LilvNode* pset_node = lilv_new_uri(world, LV2_PRESETS__Preset);
  LilvNode* rdfs_label_node
      = lilv_new_uri(world, "http://www.w3.org/2000/01/rdf-schema#label");

  if(LilvNodes* presets = lilv_plugin_get_related(plugin, pset_node))
  {
    // lilv gives them in no stable order: by their URIs, as banks and slots
    // are numbered, "preset2" before "preset10"
    std::vector<std::pair<QString, const LilvNode*>> sorted;
    sorted.reserve(lilv_nodes_size(presets));
    LILV_FOREACH(nodes, it, presets)
    {
      const LilvNode* preset_node = lilv_nodes_get(presets, it);
      sorted.emplace_back(QString::fromUtf8(lilv_node_as_uri(preset_node)), preset_node);
    }
    std::sort(sorted.begin(), sorted.end(), [](const auto& a, const auto& b) {
      return score::naturalLess(a.first, b.first);
    });

    result.reserve(sorted.size());
    int unlabelled = 0;
    for(const auto& [uri, preset_node] : sorted)
    {
      // rdfs:seeAlso file (with the rdfs:label) is loaded via lilv_world_load_resource
      lilv_world_load_resource(world, preset_node);

      QString label;
      if(LilvNodes* labels = lilv_world_find_nodes(
             world, preset_node, rdfs_label_node, nullptr))
      {
        if(lilv_nodes_size(labels) > 0)
        {
          const LilvNode* l = lilv_nodes_get_first(labels);
          if(l)
            label = QString::fromUtf8(lilv_node_as_string(l));
        }
        lilv_nodes_free(labels);
      }

      Process::Preset p;
      if(label.isEmpty())
      {
        // What ends its URI, "preset1" rather than the whole URI
        p.name = uri.mid(uri.lastIndexOf(QRegularExpression{"[:#/]"}) + 1);
        unlabelled++;
      }
      else
      {
        p.name = label;
      }
      p.key.key = this->concreteKey();
      p.key.effect = m_effectPath;
      // Store the URI; loadPreset resolves via lilv_state_new_from_world
      // JSON, as a preset's data is stored in files and drags
      {
        JSONReader w;
        w.stream.StartObject();
        w.obj["Uri"] = uri;
        w.stream.EndObject();
        p.data = w.toByteArray();
      }
      result.push_back(std::move(p));
    }
    lilv_nodes_free(presets);
    // A lone unlabelled preset is a plug-in's only program, not a preset:
    // what JUCE writes for a plug-in without presets. A labelled one is kept.
    if(result.size() == 1 && unlabelled == 1)
      result.clear();
  }

  lilv_node_free(rdfs_label_node);
  lilv_node_free(pset_node);
  return result;
}

void Model::loadPreset(const Process::Preset& preset)
{
  if(!plugin || !effectContext.instance || preset.data.isEmpty())
    return;
  if(!hostContext || !hostContext->global)
    return;

  auto& app_plug
      = score::AppComponents().applicationPlugin<LV2::ApplicationPlugin>();
  LilvWorld* world = hostContext->world.me;
  auto& map = hostContext->global->map;

  // {"Uri": a preset of the plug-in} or {"State": a state saved in Turtle};
  // presets from before were the URI or the Turtle itself.
  // "Parameters": the patch:writable ones that the state does not have.
  QByteArray uri_str, turtle;
  std::vector<std::pair<std::string, ossia::value>> parameters;
  {
    rapidjson::Document doc;
    doc.Parse(preset.data.constData(), preset.data.size());
    if(!doc.HasParseError() && doc.IsObject())
    {
      auto obj = doc.GetObject();
      if(auto it = obj.FindMember("Uri"); it != obj.MemberEnd() && it->value.IsString())
        uri_str = it->value.GetString();
      if(auto it = obj.FindMember("State"); it != obj.MemberEnd() && it->value.IsString())
        turtle = it->value.GetString();
      if(auto it = obj.FindMember("Parameters");
         it != obj.MemberEnd() && it->value.IsObject())
      {
        parameters.reserve(it->value.MemberCount());
        for(const auto& p : it->value.GetObject())
        {
          ossia::value v;
          v <<= JsonValue{p.value};
          parameters.emplace_back(p.name.GetString(), std::move(v));
        }
      }
    }
    else
    {
      uri_str = turtle = preset.data;
    }
  }

  LilvState* state = nullptr;
  if(!uri_str.isEmpty())
  {
    if(LilvNode* uri = lilv_new_uri(world, uri_str.constData()))
    {
      lilv_world_load_resource(world, uri);
      state = lilv_state_new_from_world(world, &map, uri);
      lilv_node_free(uri);
    }
  }
  if(!state && !turtle.isEmpty())
    state = lilv_state_new_from_string(world, &map, turtle.constData());

  if(state)
  {
    if(effectContext.instance_holder)
    {
      // It may be playing: the node leaves it out from here to stateRestored.
      // Not a plug-in that has only ports, which goes on.
      if(m_restorable)
      {
        auto& holder = *effectContext.instance_holder;
        std::scoped_lock l{holder.instantiation_lock};
        std::scoped_lock not_running{holder.gate};
        lilv_state_restore(
            state, effectContext.instance, nullptr, nullptr, LV2_STATE_IS_PORTABLE,
            hostContext->features);
        holder.restores++;
      }
      lilv_state_emit_port_values(state, lv2_set_port_value, this);
    }
    readPatchState(state);
    lilv_state_free(state);
  }

  for(const auto& [uri, value] : parameters)
    if(auto it = ossia::find_if(
           patch_controls, [&uri](const auto& c) { return c.uri == uri; });
       it != patch_controls.end())
      if(const auto v = patchValue(it->type, value))
        setPatchValue(*it, *v);

  if((state || !parameters.empty()) && !patch_controls.empty())
    patchStateLoaded();
  if(effectContext.instance_holder)
    stateRestored(effectContext.instance_holder->restores);
}

Process::Preset Model::savePreset() const noexcept
{
  Process::Preset p;
  p.name = this->metadata().getName();
  p.key.key = this->concreteKey();
  p.key.effect = m_effectPath;
  if(!plugin || !effectContext.instance || !hostContext || !hostContext->global)
    return p;

  auto& global = *hostContext->global;
  LilvState* state = lilv_state_new_from_instance(
      plugin, effectContext.instance, &global.map, nullptr, nullptr, nullptr,
      nullptr, lv2_get_port_value, const_cast<Model*>(this), LV2_STATE_IS_PORTABLE,
      nullptr);
  if(!state)
    return p;

  char* str = lilv_state_to_string(
      hostContext->world.me, &global.map, &global.unmap, state,
      "urn:io.ossia:lv2preset", nullptr);
  // lilv cannot write the state of some plug-ins (Sherlock's inspectors): their
  // parameters are saved all the same
  if(str || !patch_controls.empty())
  {
    JSONReader w;
    w.stream.StartObject();
    if(str)
      w.obj["State"] = QString::fromUtf8(str);

    // Those the state does not have: changed since the plug-in last ran, or
    // which it does not save
    std::vector<std::optional<ossia::value>> in_state(patch_controls.size());
    if(str)
    {
      auto effect = effectContext;
      const LV2Data data{*hostContext, effect};
      readStateParameters(
          state, *hostContext, data.patch_parameters,
          [&in_state](std::size_t i, ossia::value v) { in_state[i] = std::move(v); });
    }
    w.stream.Key("Parameters");
    w.stream.StartObject();
    for(std::size_t i = 0; i < patch_controls.size(); i++)
    {
      const auto& c = patch_controls[i];
      const auto v = patchToPlugin(c);
      if(!v || in_state[i] == v)
        continue;
      // A control left as it was made says nothing of what the plug-in has
      if(!in_state[i] || c.in_plugin || c.inlet->value() != c.inlet->init())
        w.obj[c.uri] = *v;
    }
    w.stream.EndObject();
    w.stream.EndObject();
    p.data = w.toByteArray();
    free(str);
  }
  lilv_state_free(state);
  return p;
}

bool Model::hasExternalUI() const noexcept
{
  if(missing())
    return false;

  auto& p = score::GUIAppContext().applicationPlugin<LV2::ApplicationPlugin>();
  auto& host_ui_uri = p.lv2_host_context.host_ui_type;
  auto the_uis = lilv_plugin_get_uis(plugin);

  bool supported = false;
  LILV_FOREACH(uis, u, the_uis)
  {
    const LilvUI* this_ui = lilv_uis_get(the_uis, u);
    supported |= lilv_ui_is_supported(
        this_ui, LV2::uiSupported, host_ui_uri.me, &effectContext.ui_type);

    if(supported)
      break;
  }

  lilv_uis_free(the_uis);
  return supported;
}

float Model::toPlugin(uint32_t port_index, float v) const noexcept
{
  if(hostContext && hostContext->global && sample_rate_ports.contains(port_index))
    return float(v * hostContext->global->sampleRate);
  return v;
}

float Model::fromPlugin(uint32_t port_index, float v) const noexcept
{
  if(hostContext && hostContext->global && sample_rate_ports.contains(port_index))
    return float(v / hostContext->global->sampleRate);
  return v;
}

namespace
{
//! The id of the port of a parameter comes from its URI: a new version of the
//! plug-in with more ports or parameters leaves the values, addresses and
//! cables of a document where they were. Apart from the ids of the ports,
//! which count from 0. FNV-1a, as this is saved: it can never change.
int32_t patchPortId(std::string_view uri) noexcept
{
  uint32_t hash = 2166136261u;
  for(unsigned char c : uri)
    hash = (hash ^ c) * 16777619u;
  return int32_t(0x40000000u | (hash & 0x3fffffffu));
}

//! The same, when it is not in `used`, which it is then
Id<Process::Port> patchPortId(std::string_view uri, ossia::hash_set<int32_t>& used)
{
  int32_t id = patchPortId(uri);
  while(!used.insert(id).second)
    id = 0x40000000 | ((id + 1) & 0x3fffffff);
  return Id<Process::Port>{id};
}

//! The filter of a file dialog from mod:fileTypes: extensions, or the kinds of
//! files MOD devices have folders for
QString fileFilter(const QString& name, const QString& types)
{
  static constexpr std::pair<std::string_view, std::string_view> kinds[]{
      {"audioloop", "wav flac aif aiff ogg mp3"},
      {"audiorecording", "wav flac aif aiff ogg mp3"},
      {"audiotrack", "wav flac aif aiff ogg mp3"},
      {"audio", "wav flac aif aiff ogg mp3"},
      {"cabsim", "wav flac aif aiff"},
      {"ir", "wav flac aif aiff"},
      {"midiclip", "mid midi"},
      {"midisong", "mid midi"},
      {"sf2", "sf2 sf3"},
      {"nammodel", "nam"},
      {"aidadspmodel", "json aidax"}};

  QStringList globs;
  for(const auto& type : types.split(',', Qt::SkipEmptyParts))
  {
    const auto t = type.trimmed();
    const auto key = t.toStdString();
    const auto it
        = ossia::find_if(kinds, [&](const auto& k) { return k.first == key; });
    const QString exts = it != std::end(kinds)
                             ? QString::fromUtf8(it->second.data(), it->second.size())
                             : t;
    for(const auto& ext : exts.split(' ', Qt::SkipEmptyParts))
      globs.push_back("*." + ext);
  }
  globs.removeDuplicates();

  const QString all = QObject::tr("All files") + " (*)";
  if(globs.empty())
    return all;
  // Parentheses in the name would be read as its patterns
  QString label = name;
  label.remove('(').remove(')');
  return label + " (" + globs.join(' ') + ");;" + all;
}

Process::ControlInlet*
makePatchInlet(const PatchParameter& p, Id<Process::Port> id, QObject* parent)
{
  // Past this many steps, a slider cannot pick one
  constexpr double max_int_slider = 65536.;
  const double init = p.init.value_or(std::clamp(
      0., p.minimum.value_or(0.),
      std::max(p.minimum.value_or(0.), p.maximum.value_or(0.))));

  switch(p.type)
  {
    case patch_type::Path:
      return new Process::FileChooser{
          QString::fromStdString(p.init_text), fileFilter(p.name, p.file_types), p.name,
          id, parent};
    case patch_type::String:
      return new Process::LineEdit{
          QString::fromStdString(p.init_text), p.name, id, parent};
    case patch_type::Bool:
      return new Process::Toggle{init != 0., p.name, id, parent};
    case patch_type::Int:
    case patch_type::Long: {
      // lilv reads them as floats: the largest int comes out past its range
      constexpr double lowest = INT32_MIN, highest = INT32_MAX;
      const double min = std::clamp(p.minimum.value_or(lowest), lowest, highest);
      const double max = std::clamp(p.maximum.value_or(highest), min, highest);
      const int start = int(std::clamp(init, min, max));
      if(max - min <= max_int_slider)
        return new Process::IntSlider{int(min), int(max), start, p.name, id, parent};
      return new Process::IntSpinBox{int(min), int(max), start, p.name, id, parent};
    }
    case patch_type::Float:
    case patch_type::Double:
      if(p.minimum && p.maximum && *p.minimum < *p.maximum)
        return new Process::FloatSlider{
            float(*p.minimum), float(*p.maximum), float(init), p.name, id, parent};
      return new Process::FloatSpinBox{
          float(p.minimum.value_or(-1e6)), float(p.maximum.value_or(1e6)), float(init),
          p.name, id, parent};
  }
  return nullptr;
}
}

void Model::makePatchControls(const LV2Data& data)
{
  patch_controls.reserve(data.patch_parameters.size());
  ossia::hash_set<int32_t> used;
  for(const auto& p : data.patch_parameters)
  {
    auto* inlet = makePatchInlet(p, patchPortId(p.uri, used), this);
    SCORE_ASSERT(inlet);
    inlet->hiddenInBody = p.not_on_gui;
    inlet->setValueSuffix(data.parameterUnitSuffix(p));
    m_inlets.push_back(inlet);
    patch_controls.push_back({inlet, std::nullopt, p.uri, p.type});
  }
}

void Model::makePatchReports(const LV2Data& data)
{
  patch_reports.reserve(data.patch_reports.size());
  ossia::hash_set<int32_t> used;
  for(const auto& p : data.patch_reports)
  {
    const auto id = patchPortId(p.uri, used);
    const bool real = p.type == patch_type::Float || p.type == patch_type::Double;
    Process::ControlOutlet* outlet{};
    if(real && p.minimum && p.maximum && *p.minimum < *p.maximum)
      outlet = new Process::Bargraph{
          float(*p.minimum), float(*p.maximum), float(p.init.value_or(*p.minimum)),
          p.name, id, this};
    else
      outlet = new Process::ValueDisplay{p.name, id, this};
    // What it is published as has the type of its first value
    if(p.type == patch_type::Path || p.type == patch_type::String)
      outlet->setValue(p.init_text);
    else if(!outlet->value().valid())
      if(const auto v = patchValue(p.type, ossia::value{float(p.init.value_or(0.))}))
        outlet->setValue(*v);
    outlet->valueNotSaved = true;
    outlet->hiddenInBody = p.not_on_gui;
    outlet->setValueSuffix(data.parameterUnitSuffix(p));
    m_outlets.push_back(outlet);
    patch_reports.push_back({outlet, p.type});
  }
}

std::optional<ossia::value> Model::patchToPlugin(const PatchControl& c) const
{
  auto v = patchValue(c.type, c.inlet->value());
  if(!v || c.type != patch_type::Path)
    return v;

  auto& path = *v->target<std::string>();
  if(path.empty())
    return v;
  const auto file = QString::fromStdString(path);
  if(auto* doc = score::IDocument::try_documentFromObject(*this))
    path = score::locateFilePath(file, doc->context()).toStdString();
  else
    path = score::locateFilePath(file).toStdString();
  return v;
}

void Model::setPatchValue(PatchControl& c, const ossia::value& absolute)
{
  // The same file may be written another way in the document
  if(patchToPlugin(c) == absolute)
    return;

  if(auto* path = c.type == patch_type::Path ? absolute.target<std::string>() : nullptr;
     path && !path->empty())
  {
    const auto file = QString::fromStdString(*path);
    auto* doc = score::IDocument::try_documentFromObject(*this);
    c.inlet->setValue(
        (doc ? score::relativizeFilePath(file, doc->context())
             : score::relativizeFilePath(file))
            .toStdString());
    return;
  }
  c.inlet->setValue(absolute);
}

bool Model::isPatchValueSet(const PatchControl& c) const
{
  return c.known || c.inlet->value() != c.inlet->init();
}

void Model::readPatchState(const LilvState* state)
{
  if(patch_controls.empty() || !hostContext)
    return;

  // What the state does not have, nothing is known of any more
  for(auto& c : patch_controls)
    c.in_plugin.reset();

  const LV2Data data{*hostContext, effectContext};
  SCORE_ASSERT(data.patch_parameters.size() == patch_controls.size());
  readStateParameters(
      state, *hostContext, data.patch_parameters,
      [this](std::size_t i, ossia::value v) {
    auto& c = patch_controls[i];
    c.in_plugin = v;
    c.known = true;
    setPatchValue(c, v);
  });
}

void Model::readPatchFeedback()
{
  if((patch_controls.empty() && patch_reports.empty()) || !uiChannel)
    return;
  const bool show = score::AppContext()
                        .settings<Scenario::Settings::Model>()
                        .getExecutionUpdate();
  m_readingFeedback = true;
  uiChannel->read_patches(
      [this, show](uint32_t i, uint32_t origin, uint32_t size, const void* body) {
    if(i >= patch_controls.size())
    {
      const auto k = i - patch_controls.size();
      if(k < patch_reports.size())
        if(const auto v = patchValue(patch_reports[k].type, body, size))
          patch_reports[k].outlet->setValue(*v);
      return;
    }
    auto& c = patch_controls[i];
    auto v = patchValue(c.type, body, size);
    if(!v)
      return;
    if(origin == UiChannel::told_by_plugin)
    {
      if(effectContext.ui_instance && c.inlet->cables().empty()
         && c.inlet->address() == State::AddressAccessor{})
        setPatchValue(c, *v);
      else if(show)
        c.inlet->setExecutionValue(*v);
    }
    c.in_plugin = std::move(v);
    c.known = true;
  });
  m_readingFeedback = false;
}

void Model::readPlugin()
{
  auto& app_plug = score::AppComponents().applicationPlugin<LV2::ApplicationPlugin>();
  auto& h = app_plug.lv2_host_context;
  ossia::float_vector fParamMin, fParamMax, fParamInit, fOtherControls;

  LV2Data data{h, effectContext};
  uiChannel = std::make_shared<UiChannel>(data);

  const std::size_t audio_in_size = data.audio_in_ports.size();
  const std::size_t audio_out_size = data.audio_out_ports.size();

  const std::size_t in_size = data.control_in_ports.size();
  const std::size_t out_size = data.control_out_ports.size();
  /*const std::size_t midi_in_size = data.midi_in_ports.size();
  const std::size_t midi_out_size = data.midi_out_ports.size();
  */
  const std::size_t cv_size = data.cv_ports.size();
  /*
  const std::size_t other_size = data.control_other_ports.size();
  */
  data.portRanges(fParamMin, fParamMax, fParamInit);

  auto old_inlets = score::clearAndDeleteLater(m_inlets);
  auto old_outlets = score::clearAndDeleteLater(m_outlets);
  sample_rate_ports.clear();
  trigger_ports.clear();
  patch_controls.clear();
  patch_reports.clear();

  int in_id = 0;
  int out_id = 0;

  // lilv_port_get_name returns an owned node, and Lilv::Node duplicates rather
  // than adopts it, so wrapping it in Lilv::Node leaks.
  auto portName = [&](int port_id) {
    Lilv::Port p = data.effect.plugin.get_port_by_index(port_id);
    QString ret;
    if(LilvNode* n = p.get_name())
    {
      ret = QString::fromUtf8(lilv_node_as_string(n));
      lilv_node_free(n);
    }
    return ret;
  };

  // AUDIO
  if(audio_in_size > 0)
  {
    m_inlets.push_back(new Process::AudioInlet{
        portName(data.audio_in_ports[0]), Id<Process::Port>{in_id++}, this});
  }

  if(audio_out_size > 0)
  {
    auto out = new Process::AudioOutlet{
        portName(data.audio_out_ports[0]), Id<Process::Port>{out_id++}, this};
    out->setPropagate(true);
    m_outlets.push_back(out);
  }

  // CV

  for(int port_id : data.cv_ports)
  {
    m_inlets.push_back(
        new Process::AudioInlet{portName(port_id), Id<Process::Port>{in_id++}, this});
  }
  // Older documents store CV outputs as inlets: their ids stay reserved so
  // that the inlets after them keep theirs.
  in_id += data.cv_out_ports.size();

  // MIDI
  for(int port_id : data.midi_in_ports)
  {
    auto port
        = new Process::MidiInlet{portName(port_id), Id<Process::Port>{in_id++}, this};
    m_inlets.push_back(port);
  }

  for(int port_id : data.midi_out_ports)
  {
    auto port
        = new Process::MidiOutlet{portName(port_id), Id<Process::Port>{out_id++}, this};

    m_outlets.push_back(port);
  }

  for(int port_id : data.atom_in_ports)
  {
    auto port
        = new Process::ValueInlet{portName(port_id), Id<Process::Port>{in_id++}, this};

    m_inlets.push_back(port);
  }

  for(int port_id : data.atom_out_ports)
  {
    auto port
        = new Process::ValueOutlet{portName(port_id), Id<Process::Port>{out_id++}, this};

    m_outlets.push_back(port);
  }

  // The unit and the visibility a port declares. A lv2:sampleRate one holds
  // a fraction in score, which is not in its unit.
  const auto describePort = [&](Process::Port& port, int port_id) {
    port.hiddenInBody = data.hasProperty(port_id, h.notOnGUI_property);
    if(!data.isSampleRatePort(port_id))
      port.setValueSuffix(data.portUnitSuffix(port_id));
  };

  m_controlInStart = m_inlets.size();
  // CONTROL
  for(int port_id : data.control_in_ports)
  {
    SCORE_ASSERT(port_id >= 0);
    Lilv::Port p = data.effect.plugin.get_port_by_index(port_id);
    QString port_name = portName(port_id);
    Id<Process::Port> id{in_id++};
    const float pmin = fParamMin[port_id];
    const float pmax = fParamMax[port_id];
    const float pinit
        = std::isnan(fParamInit[port_id]) ? pmin : fParamInit[port_id];

    // Widget by portProperty: toggled, enumeration+scalePoint, integer, logarithmic, default
    Process::ControlInlet* port = nullptr;
    LilvNodes* props = lilv_port_get_properties(data.effect.plugin.me, p.me);
    const bool is_toggled = props && lilv_nodes_contains(props, h.toggled_property.me);
    const bool is_enum
        = props && lilv_nodes_contains(props, h.enumeration_property.me);
    const bool is_integer
        = props && lilv_nodes_contains(props, h.integer_property.me);
    const bool is_log
        = props && lilv_nodes_contains(props, h.logarithmic_property.me);
    if(props)
      lilv_nodes_free(props);

    // Before toggled, which these ports often are too
    const bool is_trigger = data.hasProperty(port_id, h.trigger_property);
    if(is_trigger)
    {
      port = new Process::ImpulseButton{port_name, id, this};
      trigger_ports.insert(port_id);
    }
    else if(is_toggled)
    {
      port = new Process::Toggle{pinit >= 0.5f, port_name, id, this};
    }
    else if(is_enum)
    {
      std::vector<std::pair<QString, ossia::value>> values;
      if(LilvScalePoints* sps
         = lilv_port_get_scale_points(data.effect.plugin.me, p.me))
      {
        LILV_FOREACH(scale_points, it, sps)
        {
          const LilvScalePoint* sp = lilv_scale_points_get(sps, it);
          const LilvNode* lbl = lilv_scale_point_get_label(sp);
          const LilvNode* val = lilv_scale_point_get_value(sp);
          if(lbl && val)
            values.emplace_back(
                QString::fromUtf8(lilv_node_as_string(lbl)),
                ossia::value{lilv_node_as_float(val)});
        }
        lilv_scale_points_free(sps);
      }
      if(!values.empty())
        port = new Process::ComboBox{
            std::move(values), ossia::value{pinit}, port_name, id, this};
    }
    if(!port && is_integer)
    {
      port = new Process::IntSlider{
          int(pmin), int(pmax), int(pinit), port_name, id, this};
    }
    if(!port && is_log && pmin > 0.f)
    {
      port = new Process::LogFloatSlider{pmin, pmax, pinit, port_name, id, this};
    }
    if(!port)
    {
      port = new Process::FloatSlider{pmin, pmax, pinit, port_name, id, this};
    }

    describePort(*port, port_id);
    control_map.insert({(uint32_t)port_id, {port, false}});
    if(data.isSampleRatePort(port_id))
      sample_rate_ports.insert(port_id);
    connect(
        port, &Process::ControlInlet::valueChanged, this,
        [this, port_id](const ossia::value& v) {
      if(effectContext.ui_instance && !trigger_ports.contains(port_id))
      {
        auto& writing = control_map[port_id].second;
        writing = true;
        float f = toPlugin(port_id, ossia::convert<float>(v));

        static auto& suil = libsuil::instance();
        suil.instance_port_event(
            effectContext.ui_instance, port_id, sizeof(float), 0, &f);
        writing = false;
      }
        });

    m_inlets.push_back(port);
  }

  makePatchControls(data);

  m_controlOutStart = in_id;
  for(int port_id : data.control_out_ports)
  {
    auto port = new Process::ControlOutlet{
        portName(port_id), Id<Process::Port>{out_id++}, this};
    port->displayHandledExplicitly = true;
    describePort(*port, port_id);
    port->setDomain(
        State::Domain{ossia::make_domain(fParamMin[port_id], fParamMax[port_id])});
    if(std::isnan(fParamInit[port_id]))
    {
      port->setValue(fParamMin[port_id]);
    }
    else
    {
      port->setValue(fParamInit[port_id]);
    }

    control_out_map.insert({port_id, port});
    if(data.isSampleRatePort(port_id))
      sample_rate_ports.insert(port_id);

    m_outlets.push_back(port);
  }

  // After the others: the outlets before them keep their ids
  for(int port_id : data.cv_out_ports)
  {
    m_outlets.push_back(
        new Process::AudioOutlet{portName(port_id), Id<Process::Port>{out_id++}, this});
  }

  makePatchReports(data);

  auto sr = app_plug.context.settings<Audio::Settings::Model>().getRate();
  if(auto inst = app_plug.lv2_context->instantiate(effectContext.plugin.me, sr))
  {
    effectContext.instance_holder = std::move(inst);
    effectContext.instance = effectContext.instance_holder->instance;
  }
  else
  {
    qDebug() << "Could not load LV2 plug-in";
    return;
  }

  // state:loadDefaultState (LV2 spec): apply ttl state:state triple between instantiate and run
  if(auto* required = lilv_plugin_get_required_features(effectContext.plugin.me))
  {
    if(lilv_nodes_contains(required, h.state_loadDefaultState_node.me))
    {
      LilvState* default_state = lilv_state_new_from_world(
          h.world.me, &app_plug.lv2_host_context.global->map,
          lilv_plugin_get_uri(effectContext.plugin.me));
      if(default_state)
      {
        std::lock_guard l{effectContext.instance_holder->instantiation_lock};
        lilv_state_restore(
            default_state, effectContext.instance, lv2_set_port_value, this,
            LV2_STATE_IS_PORTABLE, app_plug.lv2_host_context.features);
        readPatchState(default_state);
        lilv_state_free(default_state);
      }
    }
    lilv_nodes_free(required);
  }

  effectContext.data.data_access
      = lilv_instance_get_descriptor(effectContext.instance)->extension_data;
  const auto* state_interface = static_cast<const LV2_State_Interface*>(
      lilv_instance_get_extension_data(effectContext.instance, LV2_STATE__interface));
  m_restorable = state_interface && state_interface->restore;

  fInControls.resize(in_size);
  fOutControls.resize(out_size);

  auto fInstance = effectContext.instance;
  for(std::size_t i = 0; i < in_size; i++)
  {
    lilv_instance_connect_port(fInstance, data.control_in_ports[i], &fInControls[i]);
  }

  for(std::size_t i = 0; i < out_size; i++)
  {
    lilv_instance_connect_port(fInstance, data.control_out_ports[i], &fOutControls[i]);
  }
}

void Model::flushUiMessages() const
{
  if(!uiChannel || uiChannel->flush())
    return;
  QTimer::singleShot(50, this, [this] { flushUiMessages(); });
}

void Model::reload()
{
  // MAIN THREAD ONLY: mutates the shared LilvWorld via ensureBundleLoaded
  effectContext.instance = nullptr;
  effectContext.instance_holder.reset();

  plugin = nullptr;

  auto path = m_effectPath;
  if(path.isEmpty())
    return;

  auto& app_plug = score::AppComponents().applicationPlugin<LV2::ApplicationPlugin>();
  hostContext = &app_plug.lv2_host_context;
  auto& world = app_plug.lilv;

  if(auto plug = find_lv2_plugin(world, path))
  {
    plugin = plug->me;
    effectContext.plugin.me = *plug;
    readPlugin();
    QString name = get_lv2_plugin_name(*plug);
    if(name.isEmpty())
      name = path.split("/").back();
    metadata().setName(name);
    metadata().setLabel(name);
  }
}
}

#include <Process/Dataflow/PortFactory.hpp>

static LilvState* state_from_instance(const LV2::Model& ctx)
{
  return lilv_state_new_from_instance(
      ctx.plugin, ctx.effectContext.instance, &ctx.hostContext->global->map, nullptr,
      nullptr, nullptr, nullptr, nullptr, nullptr, LV2_STATE_IS_PORTABLE, nullptr);
}

void LV2::Model::keepSavedPorts(Process::Inlets&& ins, Process::Outlets&& outs)
{
  plugin = nullptr;
  m_controlInStart = 0;
  m_controlOutStart = 0;
  control_map.clear();
  control_out_map.clear();
  sample_rate_ports.clear();
  trigger_ports.clear();
  patch_controls.clear();
  patch_reports.clear();
  (void)score::clearAndDeleteLater(m_inlets);
  (void)score::clearAndDeleteLater(m_outlets);
  m_inlets = std::move(ins);
  m_outlets = std::move(outs);
}

static QByteArray readLV2State(const LV2::Model& eff)
{
  if(!eff.plugin || !eff.effectContext.instance || !eff.hostContext
     || !eff.hostContext->global)
    return eff.savedState;

  auto& global = *eff.hostContext->global;
  const auto state = state_from_instance(eff);
  if(!state)
    return {};

  auto str = lilv_state_to_string(
      eff.hostContext->world.me, &global.map, &global.unmap, state,
      "urn:io.ossia:lv2state", nullptr);

  QByteArray b;
  if(str)
  {
    b = QByteArray(str);
    free(str);
  }
  lilv_state_free(state);
  return b;
}

static void restoreLV2State(LV2::Model& eff, const QByteArray& str)
{
  if(!eff.plugin || !eff.effectContext.instance_holder)
  {
    eff.savedState = str;
    return;
  }
  if(str.isEmpty())
    return;

  auto& global = *eff.hostContext->global;
  const auto state = lilv_state_new_from_string(
      eff.hostContext->world.me, &global.map, str.constData());

  // lilv_state_restore is not NULL-safe
  if(!state)
    return;

  {
    std::lock_guard l{eff.effectContext.instance_holder->instantiation_lock};
    lilv_state_restore(
        state, eff.effectContext.instance, LV2::lv2_set_port_value, &eff,
        LV2_STATE_IS_PORTABLE, nullptr);
  }
  eff.readPatchState(state);

  lilv_state_free(state);
}

template <typename T>
static void restore_ports(const T& src, const T& dst_ports)
{
  // By id: the ids reserved for CV outputs leave gaps in the inlets
  for(std::size_t i = 0; i < src.size(); ++i)
  {
    auto it = ossia::find_if(
        dst_ports, [&](auto* p) { return p->id() == src[i]->id(); });
    if(it == dst_ports.end())
      continue;
    auto* dst = *it;
    if(src[i]->type() == dst->type())
    {
      // FIXME not efficient at all...
      // ReloadValue: loadData defaults to keeping the current (default) value
      // since 03ef54526; a document reload must restore the saved one.
      dst->loadData(src[i]->saveData(), Process::PortLoadDataFlags::ReloadValue);
    }
    else if(auto* s_in = qobject_cast<Process::ControlInlet*>(src[i]))
    {
      // The widget type for this port changed across versions (e.g. every
      // control used to be a FloatSlider; ports with integer / toggled /
      // enumeration / logarithmic properties now get matching widgets).
      // Keep the document's value instead of resetting to the default.
      if(auto* d_in = qobject_cast<Process::ControlInlet*>(dst))
      {
        d_in->setValue(s_in->value());
        d_in->setAddress(s_in->address());
      }
    }
    else if(auto* s_out = qobject_cast<Process::ControlOutlet*>(src[i]))
    {
      if(auto* d_out = qobject_cast<Process::ControlOutlet*>(dst))
      {
        d_out->setValue(s_out->value());
        d_out->setAddress(s_out->address());
      }
    }
  }
}

//! The ports as saved: those of the plug-in take their values. Without it,
//! they are the ports, and keep the values, the addresses and the cables.
static void
restoreLV2Ports(LV2::Model& eff, Process::Inlets& inls, Process::Outlets& outls)
{
  if(eff.missing() && !eff.effect().isEmpty())
  {
    eff.keepSavedPorts(std::move(inls), std::move(outls));
    score::AppComponents().applicationPlugin<LV2::ApplicationPlugin>().reportMissing(eff);
    return;
  }

  restore_ports(inls, eff.inlets());
  restore_ports(outls, eff.outlets());
  (void)score::clearAndDeleteLater(inls);
  (void)score::clearAndDeleteLater(outls);
}

template <>
void DataStreamReader::read(const LV2::Model& eff)
{
  m_stream << eff.effect();

  readPorts(*this, eff.m_inlets, eff.m_outlets);

  m_stream << readLV2State(eff);

  insertDelimiter();
}

template <>
void DataStreamWriter::write(LV2::Model& eff)
{
  const Process::LoadedName loadedName{eff.metadata()};
  m_stream >> eff.m_effectPath;

  eff.reload();

  Process::Inlets inls;
  Process::Outlets outls;

  writePorts(
      *this, components.interfaces<Process::PortFactoryList>(), inls, outls, &eff);

  {
    QByteArray str;
    m_stream >> str;
    restoreLV2State(eff, str);
  }

  restoreLV2Ports(eff, inls, outls);

  checkDelimiter();
}

template <>
void JSONReader::read(const LV2::Model& eff)
{
  obj["Effect"] = eff.effect();
  obj["State"] = readLV2State(eff);
  readPorts(*this, eff.m_inlets, eff.m_outlets);
}

template <>
void JSONWriter::write(LV2::Model& eff)
{
  const Process::LoadedName loadedName{eff.metadata()};
  eff.m_effectPath = obj["Effect"].toString();

  eff.reload();

  Process::Inlets inls;
  Process::Outlets outls;
  writePorts(
      *this, components.interfaces<Process::PortFactoryList>(), inls, outls, &eff);

  if(auto st = obj.tryGet("State"))
    restoreLV2State(eff, st->toByteArray());

  restoreLV2Ports(eff, inls, outls);
}

namespace LV2
{
struct on_start;
struct on_finish;
using lv2_node_t = lv2_node<on_start, on_finish>;

//! node_process::stop() only queues all_notes_off() for a run that never
//! comes. Request one more tick, in which the node tells the plug-in the
//! transport stopped (as Patternist's process does).
class lv2_node_process final : public ossia::node_process
{
public:
  using ossia::node_process::node_process;
  void stop() override;
};

//! What the UI sent reaches the node through its UiChannel
struct on_start
{
  void operator()() const noexcept { }
};

struct on_finish
{
  void operator()() const noexcept { }
};

void lv2_node_process::stop()
{
  ossia::node_process::stop();
  auto& n = *static_cast<lv2_node_t*>(node.get());
  n.request_stop_token();
  n.mustStop++;
}

LV2EffectComponent::LV2EffectComponent(
    LV2::Model& proc, const Execution::Context& ctx, QObject* parent)
    : ProcessComponent_T{proc, ctx, "LV2Component", parent}
{
}

void LV2EffectComponent::lazy_init()
{
  auto& ctx = system();
  LV2::Model& proc = process();
  auto& host = ctx.context().doc.app.applicationPlugin<LV2::ApplicationPlugin>();

  // What the controls of lv2:sampleRate ports are scaled by, in the model, its
  // presets and its UI: the rate this plays at, which the device may have
  // chosen over the one asked for.
  if(host.lv2_context && ctx.execState->sampleRate > 0)
    host.lv2_context->setSampleRate(ctx.execState->sampleRate);

  if(!proc.effectContext.instance)
    return;

  on_start os;
  on_finish of;

  LV2::LV2Data lv2data{host.lv2_host_context, proc.effectContext};
  auto strategy = LV2::choose_voice_strategy(lv2data);

  auto node = ossia::make_node<LV2::lv2_node_t>(
      *ctx.execState, lv2data, ctx.execState->sampleRate, strategy, os, of);
  node->ui = proc.uiChannel;
  proc.flushUiMessages();

  // What the last play said when it was over
  proc.readPatchFeedback();

  for(std::size_t i = proc.m_controlInStart; i < proc.inlets().size(); i++)
  {
    auto* inlet = static_cast<Process::ControlInlet*>(proc.inlets()[i]);
    const auto ctrl_idx = i - proc.m_controlInStart;

    if(ctrl_idx >= lv2data.control_in_ports.size())
    {
      const auto k = ctrl_idx - lv2data.control_in_ports.size();
      SCORE_ASSERT(k < proc.patch_controls.size());
      setupPatchInlet(*node, k, node->root_inputs()[i]);
      continue;
    }

    // A bang: no value to start with
    if(proc.trigger_ports.contains(lv2data.control_in_ports[ctrl_idx]))
    {
      auto inl = node->root_inputs()[i];
      inlet->setupExecution(*inl, this);
      connect(
          inlet, &Process::ControlInlet::valueChanged, this,
          [this, inl](const ossia::value& v) {
        system().executionQueue.enqueue([inl, val = v]() mutable {
          inl->target<ossia::value_port>()->write_value(std::move(val), 0);
        });
          });
      continue;
    }

    const float init_val = ossia::convert<float>(inlet->value());

    for(auto& v : node->voices)
      if(ctrl_idx < v->fInControls.size())
        v->fInControls[ctrl_idx] = init_val * node->fInScale[ctrl_idx];

    auto inl = node->root_inputs()[i];
    auto& vp = *inl->target<ossia::value_port>();
    vp.type = inlet->value().get_type();
    vp.domain = inlet->domain().get();

    connect(
        inlet, &Process::ControlInlet::valueChanged, this,
        [this, inl](const ossia::value& v) {
      system().executionQueue.enqueue([inl, val = v]() mutable {
        inl->target<ossia::value_port>()->write_value(std::move(val), 0);
      });
        });
  }

  this->node = node;
  node->reserve_requests(ossia::graph_node::split_requests);
  m_ossia_process = std::make_shared<LV2::lv2_node_process>(node);

  connect(
      &proc, &LV2::Model::patchStateLoaded, this, &LV2EffectComponent::syncPatches);
  // After the controls, which take the same queue
  connect(&proc, &LV2::Model::stateRestored, this, [this](uint32_t restores) {
    system().executionQueue.enqueue(
        [node = std::static_pointer_cast<lv2_node_t>(this->node), restores] {
      node->state_restored(restores);
    });
  });

  // Not with the execution feedback: what the user does in the window of the
  // plug-in is an edit, whether that feedback is shown or not.
  connect(
      &ctx.doc.coarseUpdateTimer, &QTimer::timeout, this, [this, proc = QPointer{&proc}] {
    if(this->node && proc)
      proc->readPatchFeedback();
  });

  // The control outputs of the latest tick, at the rate and under the setting
  // of every execution feedback.
  if(auto* telemetry = ctx.telemetry)
  {
    connect(
        telemetry, &Execution::TelemetryInterface::updated, this,
        [weak_node = std::weak_ptr{node}, proc = QPointer{&proc}] {
      // The component goes with the GC queue, after the process.
      auto node = weak_node.lock();
      if(!node || !proc)
        return;
      if(!node->ui_controls.consume())
        return;
      const auto& values = node->ui_controls.read_buffer();
      for(std::size_t k = 0; k < node->data.control_out_ports.size() && k < values.size(); k++)
      {
        auto port = uint32_t(node->data.control_out_ports[k]);
        if(auto it = proc->control_out_map.find(port); it != proc->control_out_map.end())
          it->second->setExecutionValue(values[k]);
      }
    });
  }

  // Grow voice pool on main thread (lilv_plugin_instantiate can dlopen / preload samples)
  if(strategy.routing == LV2::voice_routing::per_channel)
  {
    m_pool_sample_rate = ctx.execState->sampleRate;
    m_pool_pushed = node->voices.size();
    m_pool_max_requested = m_pool_pushed;

    m_grow_timer = new QTimer(this);
    m_grow_timer->setInterval(50);
    connect(m_grow_timer, &QTimer::timeout, this, [this] { growVoicePoolTick(); });
    m_grow_timer->start();
  }
}

void LV2EffectComponent::stop()
{
  // Before the controls go back to the values of the document
  process().readPatchFeedback();
  ProcessComponent_T::stop();
}

template <typename Node>
void LV2EffectComponent::setupPatchInlet(Node& node, std::size_t k, ossia::inlet_ptr inl)
{
  LV2::Model& proc = process();
  const auto& c = proc.patch_controls[k];
  c.inlet->setupExecution(*inl, this);

  // What the plug-in has already is not sent again: a plug-in may load a large
  // file each time it is told which. A document from before these controls has
  // only the state of the plug-in.
  const auto value = proc.patchToPlugin(c);
  if(value && proc.isPatchValueSet(c))
    node.init_patch(k, *value, c.in_plugin == value);

  connect(
      c.inlet, &Process::ControlInlet::valueChanged, this,
      [this, k, inl](const ossia::value&) {
    auto& proc = process();
    // The plug-in may have changed it again since: do not give it back
    if(proc.readingPatchFeedback())
      return;
    auto val = proc.patchToPlugin(proc.patch_controls[k]);
    if(!val)
      return;
    system().executionQueue.enqueue([inl, val = std::move(*val)]() mutable {
      inl->target<ossia::value_port>()->write_value(std::move(val), 0);
    });
  });
}

//! A preset loaded while playing changed the instance under the node, which
//! would not send a value it has sent before
void LV2EffectComponent::syncPatches()
{
  LV2::Model& proc = process();
  auto node = std::static_pointer_cast<lv2_node_t>(this->node);
  if(!node)
    return;
  for(std::size_t k = 0; k < proc.patch_controls.size(); k++)
  {
    const auto& c = proc.patch_controls[k];
    auto value = proc.patchToPlugin(c);
    if(!value || !proc.isPatchValueSet(c))
      continue;
    const bool has_it = c.in_plugin == value;
    system().executionQueue.enqueue([node, k, val = std::move(*value), has_it] {
      node->sync_patch(k, val, has_it);
    });
  }
}

void LV2EffectComponent::growVoicePoolTick()
{
  auto node_base = this->node;
  if(!node_base)
    return;
  auto* node = static_cast<lv2_node_t*>(node_base.get());

  // High-water mark catches transients the audio thread smoothed (2 -> 64 -> 2)
  const auto requested
      = node->requested_voices.load(std::memory_order_acquire);
  if(requested > m_pool_max_requested)
    m_pool_max_requested = requested;

  if(m_pool_pushed >= m_pool_max_requested)
    return;

  // Snapshot voice 0 so new instances inherit loaded samples / ongoing edits
  LilvState* state = node->snapshot_state_raw();

  // 50 ms x 4 = ~80 voices/s; samplers may preload banks per instantiation
  constexpr std::size_t kBatch = 4;
  const std::size_t to_add
      = std::min(kBatch, m_pool_max_requested - m_pool_pushed);

  auto weak_node = std::weak_ptr{this->node};
  for(std::size_t i = 0; i < to_add; ++i)
  {
    auto v = node->make_voice_for_pool(m_pool_sample_rate, state);
    if(!v)
    {
      qWarning() << "LV2: failed to grow voice pool";
      break;
    }
    // Voice cleanup is main-thread-only; bounce back if the node died
    in_exec([weak_node, v = std::move(v)]() mutable {
      if(auto n = weak_node.lock())
      {
        static_cast<lv2_node_t*>(n.get())->append_voice(std::move(v));
      }
      else
      {
        QMetaObject::invokeMethod(
            QCoreApplication::instance(),
            [v = std::move(v)]() mutable { v.reset(); });
      }
    });
    ++m_pool_pushed;
  }

  if(state)
    lilv_state_free(state);
}

}
W_OBJECT_IMPL(LV2::LV2EffectComponent)
