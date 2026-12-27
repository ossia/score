// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com

#include <ctre.hpp>

#include "ProcessModel.hpp"

#include "YSFX/ApplicationPlugin.hpp"
#include "YSFX/ProcessMetadata.hpp"

#include <State/Expression.hpp>

#include <Process/Dataflow/Port.hpp>
#include <Process/Dataflow/WidgetInlets.hpp>
#include <Process/LoadedName.hpp>
#include <Process/PresetHelpers.hpp>
#include <score/model/Skin.hpp>

#include <Media/Effect/Settings/Model.hpp>
#include <Scenario/Settings/ScenarioSettingsModel.hpp>

#include <score/application/ApplicationContext.hpp>
#include <score/document/DocumentInterface.hpp>
#include <score/model/Identifier.hpp>
#include <score/serialization/VisitorCommon.hpp>
#include <score/tools/DeleteAll.hpp>
#include <score/tools/File.hpp>
#include <score/tools/IdentifierGeneration.hpp>

#include <core/document/Document.hpp>

#include <ossia/detail/disable_fpe.hpp>

#include <QApplication>
#include <QCursor>
#include <QDebug>
#include <QDir>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFileInfo>
#include <QFileSystemWatcher>
#include <QMenu>
#include <QMimeData>
#include <QPainter>
#include <QQmlComponent>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QUrl>

#include <wobjectimpl.h>

#include <array>
#include <bitset>
#include <cmath>
#include <utility>
#include <vector>
W_OBJECT_IMPL(YSFX::ProcessModel)
namespace YSFX
{
bool ProcessModel::hasExternalUI() const noexcept
{
  if(!this->fx)
    return false;

  return ysfx_has_section(this->fx.get(), ysfx_section_gfx);
}

ProcessModel::ProcessModel(
    const TimeVal& duration, const QString& data, const Id<Process::ProcessModel>& id,
    QObject* parent)
    : Process::ProcessModel{
          duration, id, Metadata<ObjectKey_k, ProcessModel>::get(), parent}
{
  setInitialScript(data);
  metadata().setInstanceName(*this);
}

ProcessModel::~ProcessModel()
{
  if(m_bank)
    ysfx_bank_free(m_bank);

  if(externalUI)
  {
    auto w = reinterpret_cast<Window*>(externalUI);
    delete w;
  }
}

bool ProcessModel::validate(const QString& txt) const noexcept
{
  return true;
}

namespace
{
//! Each script has a configuration of its own: ysfx guesses the import and
//! data roots from the path of the script, and only when they are not set yet
ysfx_config_u scriptConfig(const QString& path)
{
  ysfx_config_u config{ysfx_config_new()};
  ysfx_register_builtin_audio_formats(config.get());

  const auto c = config.get();
  ysfx_guess_file_roots(c, path.toStdString().c_str());
  if(auto import = ysfx_get_import_root(c); !import || strlen(import) == 0)
    ysfx_set_import_root(c, QFileInfo{path}.dir().canonicalPath().toStdString().c_str());
  return config;
}
}

void ProcessModel::setInitialScript(const QString& script)
{
  ossia::disable_fpe();
  auto path_to_jsfx = script.toStdString();
  auto config = scriptConfig(script);

  fx.reset(ysfx_new(config.get()), ysfx_u_deleter{});
  if(!ysfx_load_file(fx.get(), path_to_jsfx.c_str(), 0))
  {
    qDebug() << "ysfx: setInitialScript: could not load " << script;
    return;
  }

  m_jsfx_path = script;

  // Read the file content and store it for editing
  if(QFile f{script}; f.open(QIODevice::ReadOnly))
  {
    m_text = QString::fromUtf8(f.readAll());
  }

  uint32_t compile_opts = 0;
  if(!ysfx_compile(fx.get(), compile_opts))
  {
    qDebug() << "ysfx: setInitialScript: could not compile " << script;
    return;
  }


  startScript();
  auto name = ysfx_get_name(fx.get());
  metadata().setName(name);

  recreatePorts();

  if(auto bank = ysfx_get_bank_path(this->fx.get()))
  {
    m_bank = ysfx_load_bank(bank);
  }

  programChanged();
  flagsChanged(); // For UI
}

void ProcessModel::startScript()
{
  auto y = fx.get();
  ysfx_set_midi_capacity(y, 512, true);
  ysfx_init(y);

  // @slider follows @init, as when REAPER loads a script: what it computes is
  // what @gfx shows before the script plays. ysfx runs @slider only before a
  // @block, so the script runs a block of no frames, with its own channels.
  const uint32_t ins = ysfx_get_num_inputs(y);
  const uint32_t outs = ysfx_get_num_outputs(y);
  double none{};
  std::vector<double*> in_ptrs(ins, &none);
  std::vector<double*> out_ptrs(outs, &none);
  ysfx_process_double(y, in_ptrs.data(), out_ptrs.data(), ins, outs, 0);

  // What that @block sent, kept until the script plays
  m_midiBeforePlay.clear();
  ysfx_midi_event_t ev;
  while(ysfx_receive_midi(y, &ev))
    m_midiBeforePlay.emplace_back(ev.data, ev.data + ev.size);
}

std::vector<std::vector<uint8_t>> ProcessModel::takeMidiBeforePlay() noexcept
{
  return std::exchange(m_midiBeforePlay, {});
}

void ProcessModel::recreatePorts()
{
  if(ysfx_get_num_inputs(fx.get()) > 0)
  {
    auto inl = new Process::AudioInlet{"Audio In", Id<Process::Port>{0}, this};
    this->m_inlets.push_back(inl);
  }
  this->m_inlets.push_back(
      new Process::MidiInlet{"MIDI In", Id<Process::Port>{1}, this});

  if(ysfx_get_num_outputs(fx.get()) > 0)
  {
    auto outl = new Process::AudioOutlet{"Audio Out", Id<Process::Port>{2}, this};
    outl->setPropagate(true);
    this->m_outlets.push_back(outl);
  }
  this->m_outlets.push_back(
      new Process::MidiOutlet{"MIDI Out", Id<Process::Port>{3}, this});

  this->m_sliderBeingChanged.reset();

  for(uint32_t i = 0; i < ysfx_max_sliders; ++i)
  {
    if(!ysfx_slider_exists(fx.get(), i))
      continue;

    auto id = Id<Process::Port>(4 + i);
    const bool is_visible = ysfx_slider_is_initially_visible(fx.get(), i);
    QString slider_name = ysfx_slider_get_name(fx.get(), i);
    if(ysfx_slider_is_enum(fx.get(), i) || ysfx_slider_is_path(fx.get(), i))
    {
      std::vector<std::pair<QString, ossia::value>> values;

      uint32_t count = ysfx_slider_get_enum_size(fx.get(), i);
      std::vector<const char*> names(count);
      ysfx_slider_get_enum_names(fx.get(), i, names.data(), count);
      values.reserve(count);
      int k = 0;
      for(const char* val : names)
        values.push_back({val, k++});

      // The value of a choice is its index, whatever range the script writes
      // (ysfx makes it [0, count - 1], as REAPER reads it). A default out of
      // that range is kept as the script holds it: it is no choice's value,
      // and the widgets show their first choice until another is picked.
      ysfx_slider_range_t range{};
      ysfx_slider_get_range(fx.get(), i, &range);
      const int init = int(std::lround(range.def));

      auto slider = new Process::ComboBox{values, init, slider_name, id, this};
      connectSlider(*slider, i);
      this->m_inlets.push_back(slider);
    }
    else
    {
      ysfx_slider_range_t range{};
      ysfx_slider_get_range(fx.get(), i, &range);

      auto slider = new Process::FloatSlider(
          range.min, range.max, range.def, slider_name, id, this);
      // TODO increment
      connectSlider(*slider, i);
      this->m_inlets.push_back(slider);
    }
  }
}

void ProcessModel::connectSlider(Process::ControlInlet& control, uint32_t i)
{
  const bool choice = ysfx_slider_is_enum(fx.get(), i) || ysfx_slider_is_path(fx.get(), i);
  connect(
      &control, &Process::ControlInlet::valueChanged, this,
      [this, i, choice](const ossia::value& v) {
    if(!this->fx)
      return;
    if(this->m_sliderBeingChanged.test(i))
      return;
    this->m_sliderBeingChanged.set(i, true);

    const auto old_val = ysfx_slider_get_value(this->fx.get(), i);
    const double new_val
        = choice ? double(ossia::convert<int>(v)) : double(ossia::convert<float>(v));
    if(choice ? int(old_val) != int(new_val) : old_val != new_val)
    {
#if __has_include(<ysfx-s.h>)
      ysfx_slider_set_value(this->fx.get(), i, new_val, true);
#else
      ysfx_slider_set_value(this->fx.get(), i, new_val);
#endif
    }
    this->m_sliderBeingChanged.set(i, false);
  });
}

void ProcessModel::connectSliders()
{
  if(!fx)
    return;
  // See recreatePorts: slider i is the control with id 4 + i
  for(auto* inlet : m_inlets)
  {
    const int i = inlet->id().val() - 4;
    if(i < 0 || i >= int(ysfx_max_sliders) || !ysfx_slider_exists(fx.get(), i))
      continue;
    if(auto* control = qobject_cast<Process::ControlInlet*>(inlet))
      connectSlider(*control, i);
  }
}
QString ProcessModel::script() const noexcept
{
  return m_jsfx_path;
}
// "[Author] Preset name" -> ("Author", "Preset name")
// applied repeatedly so that "[A][B] name" nests as A/B
static constexpr ctll::fixed_string preset_category_pattern
    = R"(\s*\[\s*([^\[\]]+?)\s*\]\s*([\s\S]*))";

struct CategorizedPreset
{
  QString category;
  QString name;
};

CategorizedPreset
splitPresetName(std::string_view raw, QHash<QString, QString>& knownCategories)
{
  QStringList components;
  std::string_view rest = raw;

  while(auto m = ctre::match<preset_category_pattern>(rest))
  {
    auto part = m.get<1>().to_view();
    QString category = QString::fromUtf8(part.data(), part.size()).trimmed();

    // '/' is the nesting separator, so it can't survive inside one component
    category.replace(QLatin1Char('/'), QLatin1Char('-'));

    if(!category.isEmpty())
    {
      // "[saike] foo" and "[Saike] bar" must land in the same submenu:
      // reuse whichever spelling was seen first
      const auto folded = category.toCaseFolded();
      auto it = knownCategories.constFind(folded);
      if(it == knownCategories.cend())
        it = knownCategories.insert(folded, category);
      components.push_back(*it);
    }
    rest = m.get<2>().to_view();
  }

  QString leaf = QString::fromUtf8(rest.data(), rest.size()).trimmed();
  if(leaf.isEmpty() && !components.isEmpty())
    leaf = components.takeLast(); // "[Foo]" alone: the category *is* the name

  return {components.join(QLatin1Char('/')), leaf};
}
std::vector<Process::Preset> ProcessModel::builtinPresets() const noexcept
{
  std::vector<Process::Preset> presets;
  if(!m_bank)
    return presets;

  presets.reserve(m_bank->preset_count);

  QHash<QString, QString> knownCategories;
  for(std::size_t i = 0; i < m_bank->preset_count; i++)
  {
    auto [category, name] = splitPresetName(m_bank->presets[i].name, knownCategories);

    Process::Preset p;
    p.key.key = this->static_concreteKey();
    p.key.effect = m_jsfx_path;
    p.category = std::move(category);
    p.name = name.isEmpty() ? QStringLiteral("Preset %1").arg(i) : std::move(name);
    p.data = QStringLiteral(R"({ "ProgramIndex": %1 })").arg(i).toLatin1();
    presets.push_back(std::move(p));
  }
  return presets;
}
void ProcessModel::loadPreset(const Process::Preset& preset)
{
  const rapidjson::Document doc = readJson(preset.data);
  if(doc.IsObject())
  {
    // A preset of the script's own bank
    auto obj = doc.GetObject();
    if(auto it = obj.FindMember("ProgramIndex"); it != obj.MemberEnd() && m_bank)
    {
      auto idx = JsonValue{it->value}.toInt();
      if(idx >= 0 && idx < int(m_bank->preset_count))
      {
        {
          StateLock lock{*stateGuard};
          ysfx_load_state(this->fx.get(), this->m_bank->presets[idx].state);
        }
        // The sliders it set, shown and saved as the controls
        for(uint32_t i = 0; i < ysfx_max_sliders; ++i)
        {
          if(!ysfx_slider_exists(fx.get(), i))
            continue;
          // See recreatePorts: slider i is inlet 4 + i
          if(auto inl = qobject_cast<Process::ControlInlet*>(
                 inlet(Id<Process::Port>(4 + int(i)))))
          {
            const auto v = ysfx_slider_get_value(fx.get(), i);
            const bool choice
                = ysfx_slider_is_enum(fx.get(), i) || ysfx_slider_is_path(fx.get(), i);
            m_sliderBeingChanged.set(i, true);
            inl->setValue(choice ? ossia::value{int(v)} : ossia::value{float(v)});
            m_sliderBeingChanged.set(i, false);
          }
        }
      }
    }
    if(auto it = obj.FindMember("Controls"); it != obj.MemberEnd())
    {
      // A preset saved by savePreset: the script, what it keeps in @serialize,
      // and its controls
      if(!preset.key.effect.isEmpty() && preset.key.effect != effect())
        (void)setText(preset.key.effect);
      if(auto st = obj.FindMember("State"); st != obj.MemberEnd() && fx)
        loadYSFXState(
            *fx, *stateGuard, QByteArray::fromBase64(JsonValue{st->value}.toByteArray()));
      if(it->value.IsArray())
        Process::loadFixedControls(it->value.GetArray(), *this);
    }
    return;
  }

  // A preset saved before the state was: the script and its controls
  Process::loadScriptProcessPreset<ProcessModel::p_script>(*this, preset);
}

bool ProcessModel::presetChangesPorts(const Process::Preset& preset) const noexcept
{
  const rapidjson::Document doc = readJson(preset.data);
  if(doc.IsObject() && doc.GetObject().HasMember("ProgramIndex"))
    return false;
  return preset.key.effect != effect();
}

QString ProcessModel::effect() const noexcept
{
  return m_text;
}

Process::Preset ProcessModel::savePreset() const noexcept
{
  auto p = Process::saveScriptProcessPreset(*this, this->m_text);

  // The controls alone do not restore a script that keeps more in @serialize
  // (a bank preset does load it, so undoing one has to put it back)
  JSONReader r;
  r.stream.StartObject();
  r.stream.Key("Controls");
  Process::saveFixedControls(r, *this);
  r.obj["State"] = (fx ? readYSFXState(*fx, *stateGuard) : m_saved_state).toBase64();
  r.stream.EndObject();
  p.data = r.toByteArray();
  return p;
}

Process::ScriptChangeResult ProcessModel::setText(const QString& text)
{
  if(text == m_text)
    return {};

  m_text = text;
  auto res = reload();
  scriptChanged(m_text);
  return res;
}

Process::ScriptChangeResult ProcessModel::reload()
{
  Process::ScriptChangeResult res;
  ossia::disable_fpe();

  if(m_text.isEmpty())
    return res;

  // The script as its file holds it is loaded from that file, as it was the
  // first time: what ysfx finds next to the file (its presets, the files it
  // opens) is found again. Edited code is loaded from a file of its own.
  QString scriptPath = m_jsfx_path;
  bool unchanged = false;
  if(QFile f{m_jsfx_path}; !m_jsfx_path.isEmpty() && f.open(QIODevice::ReadOnly))
    unchanged = QString::fromUtf8(f.readAll()) == m_text;

  if(!unchanged)
  {
    static QTemporaryDir tempDir;
    if(!tempDir.isValid())
    {
      qDebug() << "ysfx: could not create temp directory";
      return res;
    }

    scriptPath = tempDir.filePath(
        QStringLiteral("ysfx_%1.jsfx").arg(reinterpret_cast<quintptr>(this), 0, 16));

    QFile tempFile{scriptPath};
    if(!tempFile.open(QIODevice::WriteOnly | QIODevice::Truncate))
    {
      qDebug() << "ysfx: reload: could not write temp file" << scriptPath;
      return res;
    }
    tempFile.write(m_text.toUtf8());
  }

  // The roots of the original file, wherever the code is loaded from
  auto config = scriptConfig(m_jsfx_path);

  // Create a new fx instance
  auto new_fx = std::shared_ptr<ysfx_t>(ysfx_new(config.get()), ysfx_u_deleter{});

  const auto path = scriptPath.toStdString();
  if(!ysfx_load_file(new_fx.get(), path.c_str(), 0))
  {
    qDebug() << "ysfx: reload: could not load" << scriptPath;
    return res;
  }

  uint32_t compile_opts = 0;
  if(!ysfx_compile(new_fx.get(), compile_opts))
  {
    qDebug() << "ysfx: reload: compilation failed";
    return res;
  }

  res.valid = true;

  // Update the effect
  score::delete_later<Process::Inlets>& inlets_to_clear = res.inlets;
  score::delete_later<Process::Outlets>& outlets_to_clear = res.outlets;

  // Clear old ports
  score::clearAndDeleteLater(m_inlets, inlets_to_clear);
  score::clearAndDeleteLater(m_outlets, outlets_to_clear);

  // Replace the fx
  const auto previousName = fx ? QString::fromUtf8(ysfx_get_name(fx.get())) : QString{};
  fx = std::move(new_fx);

  startScript();
  Process::nameAfterScript(
      metadata(), previousName, QString::fromUtf8(ysfx_get_name(fx.get())));

  recreatePorts();

  // The presets of the script loaded now, if it has any
  if(m_bank)
  {
    ysfx_bank_free(m_bank);
    m_bank = nullptr;
  }
  if(auto bank = ysfx_get_bank_path(this->fx.get()))
  {
    m_bank = ysfx_load_bank(bank);
  }

  programChanged();
  flagsChanged(); // For UI

  return res;
}

Window::Window(ProcessModel& e, const score::DocumentContext& ctx, QWidget* parent)
    : PluginWindow{ctx.app.settings<Media::Settings::Model>().getVstAlwaysOnTop(), parent}
    , m_model{&e}
{
  fx = e.fx;
  e.externalUIVisible(true);
  const_cast<QWidget*&>(e.externalUI) = this;

  // Enable drag and drop
  setAcceptDrops(true);

  rebuild();
  update();

  connect(
      &ctx.coarseUpdateTimer, &QTimer::timeout, this, &Window::refreshTimer,
      Qt::UniqueConnection);
  connect(
      &e, &ProcessModel::programChanged, this, &Window::rebuild, Qt::UniqueConnection);
}

Window::~Window()
{
  if(m_model)
  {
    const_cast<QWidget*&>(m_model->externalUI) = nullptr;
    m_model->externalUIVisible(false);
  }
}

void Window::rebuild()
{
  if(!m_model)
  {
    this->fx.reset();
    return;
  }

  this->fx = m_model->fx;
  if(!this->fx)
    return;

  m_retina = ysfx_gfx_wants_retina(fx.get());

  uint32_t dim[2];
  ysfx_get_gfx_dim(fx.get(), dim);

  if(dim[0] == 0)
    dim[0] = 640;
  if(dim[1] == 0)
    dim[1] = 480;

  setGeometry(0, 0, dim[0], dim[1]);

  conf.user_data = this;

  if(m_retina)
  {
    conf.scale_factor = this->devicePixelRatioF();
    conf.pixel_width = dim[0] * conf.scale_factor;
    conf.pixel_height = dim[1] * conf.scale_factor;
    m_frame = QImage(
        QSize(dim[0] * conf.scale_factor, dim[1] * conf.scale_factor),
        QImage::Format_RGBX8888);
    m_frame.setDevicePixelRatio(conf.scale_factor);
    m_frame.fill(0);
  }
  else
  {
    conf.scale_factor = 1.0;
    conf.pixel_width = dim[0];
    conf.pixel_height = dim[1];
    m_frame = QImage(QSize(dim[0], dim[1]), QImage::Format_RGBX8888);
    m_frame.fill(0);
  }
  conf.pixels = m_frame.bits();

  // Show menu callback - parse menu spec and display a QMenu
  conf.show_menu = [](void* user_data, const char* menu_spec, int32_t xpos,
                      int32_t ypos) -> int32_t {
    auto* self = static_cast<Window*>(user_data);
    if(!self || !menu_spec || !menu_spec[0])
      return 0;

    // Needed because some plugins blast show_menu events on each mousemove
    if(self->m_mouseHeldMenuEvent++ >= 1)
      return 0;

    ysfx_menu_u parsed_menu{ysfx_parse_menu(menu_spec)};
    if(!parsed_menu || parsed_menu->insn_count == 0)
      return 0;

    // Build QMenu from parsed menu
    QMenu menu;
    std::vector<QMenu*> menu_stack;
    menu_stack.push_back(&menu);

    for(uint32_t i = 0; i < parsed_menu->insn_count; ++i)
    {
      const auto& insn = parsed_menu->insns[i];

      switch(insn.opcode)
      {
        case ysfx_menu_item: {
          QAction* action = menu_stack.back()->addAction(QString::fromUtf8(insn.name));
          action->setData(static_cast<int>(insn.id));
          action->setEnabled(!(insn.item_flags & ysfx_menu_item_disabled));
          action->setCheckable(insn.item_flags & ysfx_menu_item_checked);
          action->setChecked(insn.item_flags & ysfx_menu_item_checked);
          break;
        }
        case ysfx_menu_separator: {
          menu_stack.back()->addSeparator();
          break;
        }
        case ysfx_menu_sub: {
          QMenu* submenu = menu_stack.back()->addMenu(QString::fromUtf8(insn.name));
          menu_stack.push_back(submenu);
          break;
        }
        case ysfx_menu_endsub: {
          if(menu_stack.size() > 1)
            menu_stack.pop_back();
          break;
        }
      }
    }

    // Show menu at specified position
    QPoint pos = self->mapToGlobal(QPoint(xpos, ypos));
    QAction* selected = menu.exec(pos);

    QMetaObject::invokeMethod(self, [self, xpos, ypos] {
      // Needed to release the mouse
      if(self->fx.get())
      {
        ysfx_gfx_update_mouse(self->fx.get(), 0, xpos, ypos, 0, 0, 0);
      }
    }, Qt::QueuedConnection);
    if(selected)
      return selected->data().toInt();

    return 0;
  };

  conf.set_cursor = [](void* user_data, int32_t cursor) {
    auto* self = static_cast<Window*>(user_data);
    if(!self)
      return;

    // Windows cursor IDs: https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-setsystemcursor
    Qt::CursorShape shape = Qt::ArrowCursor;
    switch(cursor)
    {
      case -1:
      case 0:
      case 32512: // Windows
        shape = Qt::ArrowCursor;
        break;
      case 1:
      case 32513:
        shape = Qt::IBeamCursor;
        break;
      case 2:
      case 32515:
        shape = Qt::CrossCursor;
        break;
      case 3:
      case 32649:
        shape = Qt::PointingHandCursor;
        break;
      case 4:
      case 32645:
        shape = Qt::SizeVerCursor;
        break;
      case 5:
      case 32644:
        shape = Qt::SizeHorCursor;
        break;
      case 6:
      case 32642:
        shape = Qt::SizeFDiagCursor;
        break;
      case 7:
      case 32643:
        shape = Qt::SizeBDiagCursor;
        break;
      case 8:
      case 32646:
        shape = Qt::SizeAllCursor;
        break;
      case 9:
      case 32648:
        shape = Qt::ForbiddenCursor;
        break; // No
      case 10:
      case 32514:
        shape = Qt::WaitCursor;
        break; // Wait
      case 11:
      case 32650:
        shape = Qt::BusyCursor;
        break; // Busy
      default:
        shape = Qt::ArrowCursor;
        break;
    }
    // JSFX scripts may set their cursor at every frame.
    const QCursor c = score::Skin::instance().cursor(shape);
    if(const QCursor cur = self->cursor();
       cur.shape() != c.shape() || cur.pixmap().cacheKey() != c.pixmap().cacheKey())
      self->setCursor(c);
  };

  conf.get_drop_file = [](void* user_data, int32_t index) -> const char* {
    auto* self = static_cast<Window*>(user_data);
    if(!self)
      return nullptr;

    // index == -1 means clear the list
    if(index == -1)
    {
      self->m_droppedFiles.clear();
      return nullptr;
    }

    // Return file at index if valid
    if(index >= 0 && static_cast<size_t>(index) < self->m_droppedFiles.size())
      return self->m_droppedFiles[index].c_str();

    return nullptr;
  };

  ysfx_gfx_setup(fx.get(), &conf);
}

void Window::resizeEvent(QResizeEvent* event)
{
  event->accept();
}

void Window::closeEvent(QCloseEvent* event)
{
  event->accept();
}

static uint32_t qt_to_ysfx_mods()
{
  const auto qt_mods = qApp->keyboardModifiers();
  uint32_t mods{};
  mods |= (qt_mods & Qt::ControlModifier) ? ysfx_mod_ctrl : 0;
  mods |= (qt_mods & Qt::ShiftModifier) ? ysfx_mod_shift : 0;
  mods |= (qt_mods & Qt::AltModifier) ? ysfx_mod_alt : 0;
  mods |= (qt_mods & Qt::MetaModifier) ? ysfx_mod_super : 0;
  return mods;
}

static int qt_to_ysfx_key(int k)
{
  int key = -1;
  switch(k)
  {
    case Qt::Key_Backspace:
      key = ysfx_key_backspace;
      break;
    case Qt::Key_Escape:
      key = ysfx_key_escape;
      break;
    case Qt::Key_Delete:
      key = ysfx_key_delete;
      break;

    case Qt::Key_F1:
      key = ysfx_key_f1;
      break;
    case Qt::Key_F2:
      key = ysfx_key_f2;
      break;
    case Qt::Key_F3:
      key = ysfx_key_f3;
      break;
    case Qt::Key_F4:
      key = ysfx_key_f4;
      break;
    case Qt::Key_F5:
      key = ysfx_key_f5;
      break;
    case Qt::Key_F6:
      key = ysfx_key_f6;
      break;
    case Qt::Key_F7:
      key = ysfx_key_f7;
      break;
    case Qt::Key_F8:
      key = ysfx_key_f8;
      break;
    case Qt::Key_F9:
      key = ysfx_key_f9;
      break;
    case Qt::Key_F10:
      key = ysfx_key_f10;
      break;
    case Qt::Key_F11:
      key = ysfx_key_f11;
      break;
    case Qt::Key_F12:
      key = ysfx_key_f12;
      break;

    case Qt::Key_Left:
      key = ysfx_key_left;
      break;
    case Qt::Key_Right:
      key = ysfx_key_right;
      break;
    case Qt::Key_Up:
      key = ysfx_key_up;
      break;
    case Qt::Key_Down:
      key = ysfx_key_down;
      break;

    case Qt::Key_PageUp:
      key = ysfx_key_page_up;
      break;
    case Qt::Key_PageDown:
      key = ysfx_key_page_down;
      break;
    case Qt::Key_Home:
      key = ysfx_key_home;
      break;
    case Qt::Key_End:
      key = ysfx_key_end;
      break;
    case Qt::Key_Insert:
      key = ysfx_key_insert;
      break;
    default:
      break;
  }
  return key;
}

void Window::mousePressEvent(QMouseEvent* event)
{
  this->m_mouseHeldMenuEvent = 0;
  this->m_mouseHeld = event->buttons() != Qt::NoButton;
  if(this->fx)
  {
    auto qt_mods = qApp->keyboardModifiers();
    uint32_t mods{};
    mods |= (qt_mods & Qt::ControlModifier) ? ysfx_mod_ctrl : 0;
    mods |= (qt_mods & Qt::ShiftModifier) ? ysfx_mod_shift : 0;
    mods |= (qt_mods & Qt::AltModifier) ? ysfx_mod_alt : 0;
    mods |= (qt_mods & Qt::MetaModifier) ? ysfx_mod_super : 0;

    uint32_t buttons{};
    buttons |= event->button() & Qt::LeftButton ? ysfx_button_left : 0;
    buttons |= event->button() & Qt::MiddleButton ? ysfx_button_middle : 0;
    buttons |= event->button() & Qt::RightButton ? ysfx_button_right : 0;
    buttons |= event->buttons() & Qt::LeftButton ? ysfx_button_left : 0;
    buttons |= event->buttons() & Qt::MiddleButton ? ysfx_button_middle : 0;
    buttons |= event->buttons() & Qt::RightButton ? ysfx_button_right : 0;

    int32_t xpos = event->pos().x();
    int32_t ypos = event->pos().y();
    if(m_retina)
    {
      xpos = xpos * this->devicePixelRatioF();
      ypos = ypos * this->devicePixelRatioF();
    }
    ysfx_real wheel{};
    ysfx_real hwheel{};

    ysfx_gfx_update_mouse(fx.get(), mods, xpos, ypos, buttons, wheel, hwheel);
  }

  event->accept();
}

void Window::mouseReleaseEvent(QMouseEvent* event)
{
  this->m_mouseHeld = event->buttons() != Qt::NoButton;
  if(this->fx)
  {
    auto qt_mods = qApp->keyboardModifiers();
    uint32_t mods{};
    mods |= (qt_mods & Qt::ControlModifier) ? ysfx_mod_ctrl : 0;
    mods |= (qt_mods & Qt::ShiftModifier) ? ysfx_mod_shift : 0;
    mods |= (qt_mods & Qt::AltModifier) ? ysfx_mod_alt : 0;
    mods |= (qt_mods & Qt::MetaModifier) ? ysfx_mod_super : 0;

    uint32_t buttons{};

    int32_t xpos = event->pos().x();
    int32_t ypos = event->pos().y();
    if(m_retina)
    {
      xpos = xpos * this->devicePixelRatioF();
      ypos = ypos * this->devicePixelRatioF();
    }
    ysfx_real wheel{};
    ysfx_real hwheel{};

    ysfx_gfx_update_mouse(fx.get(), mods, xpos, ypos, buttons, wheel, hwheel);
  }
  event->accept();
}

void Window::mouseMoveEvent(QMouseEvent* event)
{
  mousePressEvent(event);
}

void Window::wheelEvent(QWheelEvent* event)
{
  if(this->fx)
  {
    auto qt_mods = qApp->keyboardModifiers();
    uint32_t mods{};
    mods |= (qt_mods & Qt::ControlModifier) ? ysfx_mod_ctrl : 0;
    mods |= (qt_mods & Qt::ShiftModifier) ? ysfx_mod_shift : 0;
    mods |= (qt_mods & Qt::AltModifier) ? ysfx_mod_alt : 0;
    mods |= (qt_mods & Qt::MetaModifier) ? ysfx_mod_super : 0;

    uint32_t buttons{};
    buttons |= event->buttons() & Qt::LeftButton ? ysfx_button_left : 0;
    buttons |= event->buttons() & Qt::MiddleButton ? ysfx_button_middle : 0;
    buttons |= event->buttons() & Qt::RightButton ? ysfx_button_right : 0;

    int32_t xpos = event->position().x();
    int32_t ypos = event->position().y();
    if(m_retina)
    {
      xpos = xpos * this->devicePixelRatioF();
      ypos = ypos * this->devicePixelRatioF();
    }
    ysfx_real wheel{event->angleDelta().y() / 120.};
    ysfx_real hwheel{event->angleDelta().x() / 120.};

    ysfx_gfx_update_mouse(fx.get(), mods, xpos, ypos, buttons, wheel, hwheel);
  }
  event->accept();
}

// The keys without a code of their own are their character, as gfx_getchar
// returns it: a letter typed with Ctrl is still that letter
static int qt_to_ysfx_key(const QKeyEvent& event)
{
  if(const int key = qt_to_ysfx_key(event.key()); key != -1)
    return key;

  const QString text = event.text();
  if(text.isEmpty())
    return -1;
  const char32_t c = text.toUcs4().value(0);
  if(c >= 1 && c <= 26 && (event.modifiers() & Qt::ControlModifier))
    return int(c - 1 + 'a');
  return c > 0 ? int(c) : -1;
}

bool Window::event(QEvent* event)
{
  // The script has its own undo: the one of the score is not for this window
  if(event->type() == QEvent::ShortcutOverride)
    if(auto key = static_cast<QKeyEvent*>(event);
       key->matches(QKeySequence::Undo) || key->matches(QKeySequence::Redo))
    {
      key->accept();
      return true;
    }
  return score::PluginWindow::event(event);
}

void Window::keyPressEvent(QKeyEvent* event)
{
  if(this->fx)
  {
    const auto mods = qt_to_ysfx_mods();

    const auto key = qt_to_ysfx_key(*event);
    if(key != -1)
      ysfx_gfx_add_key(fx.get(), mods, key, true);
  }
  event->accept();
}

void Window::keyReleaseEvent(QKeyEvent* event)
{
  if(this->fx)
  {
    const auto mods = qt_to_ysfx_mods();

    const auto key = qt_to_ysfx_key(*event);
    if(key != -1)
      ysfx_gfx_add_key(fx.get(), mods, key, false);
  }

  event->accept();
}

void Window::updateState()
{
#if __has_include(<ysfx-s.h>)
  ysfx_gfx_set_window_state(
      fx.get(), this->hasFocus(), this->isVisible(), this->underMouse());
#endif
}

void Window::showEvent(QShowEvent* ev)
{
  updateState();
  return score::PluginWindow::showEvent(ev);
}
void Window::hideEvent(QHideEvent* ev)
{
  updateState();
  return score::PluginWindow::hideEvent(ev);
}
void Window::focusInEvent(QFocusEvent* ev)
{
  updateState();
  return score::PluginWindow::focusInEvent(ev);
}
void Window::focusOutEvent(QFocusEvent* ev)
{
  updateState();
  return score::PluginWindow::focusOutEvent(ev);
}
void Window::paintEvent(QPaintEvent* event)
{
  if(this->fx)
  {
    updateState();

    // logical w / h:
    auto width = this->width();
    auto height = this->height();

    QPainter p{this};
    const auto retina = ysfx_gfx_wants_retina(fx.get());
    if(retina)
    {
      const float host_scale_factor = this->devicePixelRatioF();
      p.setRenderHint(QPainter::RenderHint::SmoothPixmapTransform, true);
      conf.scale_factor = 1.;
      conf.pixel_width = std::floor(width * host_scale_factor);
      conf.pixel_height = std::floor(height * host_scale_factor);
      conf.pixel_stride = std::floor(width * host_scale_factor) * 4;

      if(m_frame.width() != conf.pixel_width || m_frame.height() != conf.pixel_height)
      {
        m_frame = QImage(
            QSize(conf.pixel_width, conf.pixel_height), QImage::Format_RGBX8888);
        m_frame.fill(0);
      }
      m_frame.setDevicePixelRatio(host_scale_factor);
    }
    else
    {
      p.setRenderHint(QPainter::RenderHint::SmoothPixmapTransform, false);
      conf.scale_factor = 1.0;
      conf.pixel_width = width;
      conf.pixel_height = height;
      conf.pixel_stride = width * 4;
      if(m_frame.width() != width || m_frame.height() != height)
      {
        m_frame = QImage(QSize(width, height), QImage::Format_RGBX8888);
        m_frame.fill(0);
      }
      m_frame.setDevicePixelRatio(1.0);
    }
    conf.pixels = m_frame.bits();
    ysfx_gfx_setup(fx.get(), &conf);

#if __has_include(<ysfx-s.h>) && defined(YSFX_HAS_FETCH_SLIDER_GFX_EDITS)
    // What @gfx flags is an edit, as in REAPER where sliderchange and
    // slider_automate in @gfx are those of the user; what @init, @slider,
    // @block or @sample flagged is only shown. @block runs on the audio
    // thread, on this same instance, while @gfx runs: ysfx tells which
    // section flagged each slider.
    ysfx_gfx_run(fx.get());

    auto y = this->fx.get();
    std::array<uint64_t, ysfx_max_slider_groups> shown{}, edited{};
    for(uint8_t g = 0; g < ysfx_max_slider_groups; g++)
    {
      edited[g] = ysfx_fetch_slider_gfx_edits(y, g);
      shown[g] = (ysfx_fetch_slider_changes(y, g) | ysfx_fetch_slider_automations(y, g))
                 & ~edited[g];
    }
    showSliders(shown);
    editSliders(edited);
#elif __has_include(<ysfx-s.h>)
    // This ysfx does not tell which section flagged a slider, and @block runs
    // on the audio thread, on this same instance, while @gfx runs: what is
    // flagged while @gfx runs with a mouse button held is an edit, everything
    // else is only shown, so that a playing effect does not edit the document.
    auto y = this->fx.get();
    std::array<uint64_t, ysfx_max_slider_groups> flagged{};
    for(uint8_t g = 0; g < ysfx_max_slider_groups; g++)
      flagged[g] = ysfx_fetch_slider_changes(y, g) | ysfx_fetch_slider_automations(y, g);
    showSliders(flagged);

    ysfx_gfx_run(fx.get());

    for(uint8_t g = 0; g < ysfx_max_slider_groups; g++)
      flagged[g] = ysfx_fetch_slider_changes(y, g) | ysfx_fetch_slider_automations(y, g);
    if(m_mouseHeld)
      editSliders(flagged);
    else
      showSliders(flagged);
#else
    ysfx_gfx_run(fx.get());
#endif

    p.drawImage(QPointF{}, this->m_frame.rgbSwapped());
    event->accept();
  }
}

#if __has_include(<ysfx-s.h>)
// See ProcessModel::recreatePorts: slider i is the control with id 4 + i
static Process::ControlInlet* sliderControl(ProcessModel& model, uint32_t i)
{
  return qobject_cast<Process::ControlInlet*>(
      model.inlet(Id<Process::Port>{int(4 + i)}));
}

void Window::showSliders(const std::array<uint64_t, ysfx_max_slider_groups>& masks)
{
  if(!m_model
     || !score::AppContext().settings<Scenario::Settings::Model>().getExecutionUpdate())
    return;
  auto y = this->fx.get();
  for(uint32_t i = 0; i < ysfx_max_sliders; i++)
  {
    if(!(masks[i / 64] & (uint64_t(1) << (i % 64))))
      continue;
    if(auto inl = sliderControl(*m_model, i))
      inl->setExecutionValue(ysfx_slider_get_value(y, i));
  }
}

void Window::editSliders(const std::array<uint64_t, ysfx_max_slider_groups>& masks)
{
  if(!m_model)
    return;
  auto y = this->fx.get();
  for(uint32_t i = 0; i < ysfx_max_sliders; i++)
  {
    if(!(masks[i / 64] & (uint64_t(1) << (i % 64))))
      continue;
    auto inl = sliderControl(*m_model, i);
    if(!inl || m_model->m_sliderBeingChanged.test(i))
      continue;
    m_model->m_sliderBeingChanged.set(i, true);
    inl->setValue(ysfx_slider_get_value(y, i));
    m_model->m_sliderBeingChanged.set(i, false);
  }
}
#endif

void Window::refreshTimer()
{
  update();
}

void Window::dragEnterEvent(QDragEnterEvent* event)
{
  if(event->mimeData()->hasUrls())
  {
    event->acceptProposedAction();
  }
}

void Window::dragMoveEvent(QDragMoveEvent* event)
{
  if(event->mimeData()->hasUrls())
  {
    event->acceptProposedAction();
  }
}

void Window::dropEvent(QDropEvent* event)
{
  const QMimeData* mimeData = event->mimeData();
  if(mimeData->hasUrls())
  {
    // Clear previous dropped files
    m_droppedFiles.clear();

    // Store all dropped file paths
    for(const QUrl& url : mimeData->urls())
    {
      if(url.isLocalFile())
      {
        m_droppedFiles.push_back(url.toLocalFile().toStdString());
      }
    }

    event->acceptProposedAction();
  }
}
}
