#pragma once
#include <State/Value.hpp>
#include <State/ValueConversion.hpp>

#include <ossia/detail/parse_strict.hpp>
#include <ossia/network/value/detail/value_conversion_impl.hpp>

#include <boost/container/flat_map.hpp>

#include <QDateTime>
#include <QFile>

#include <ossia/detail/lockfree_queue.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <memory>
#include <optional>
#include <string_view>
#include <utility>

#include <AvndProcesses/AddressTools.hpp>
#include <AvndProcesses/Utils.hpp>
#include <csv2/reader.hpp>
#include <halp/audio.hpp>

namespace avnd_tools
{
//! The text of a value in a CSV field, before it is quoted for the file: a
//! text as it is, a composite value in the notation State::parseValue reads.
inline void write_csv_value(fmt::memory_buffer& wr, const ossia::value& v)
{
  switch(v.get_type())
  {
    case ossia::val_type::NONE:
      break;
    case ossia::val_type::IMPULSE:
      wr.append(std::string_view{"impulse"});
      break;
    case ossia::val_type::INT:
      fmt::format_to(fmt::appender(wr), "{}", *v.target<int>());
      break;
    case ossia::val_type::FLOAT:
      fmt::format_to(fmt::appender(wr), "{}", *v.target<float>());
      break;
    case ossia::val_type::BOOL:
      wr.append(std::string_view{*v.target<bool>() ? "true" : "false"});
      break;
    case ossia::val_type::STRING:
      wr.append(*v.target<std::string>());
      break;
    default: {
      // vecNf, lists and maps
      const auto text = State::convert::toPrettyString(v).toUtf8();
      wr.append(std::string_view{text.constData(), std::size_t(text.size())});
      break;
    }
  }
}

//! A CSV field: quoted, its quotes doubled, when the separator, a quote, a
//! line break or surrounding blanks would change what is read back.
inline void write_csv_field(fmt::memory_buffer& out, std::string_view text, char separator)
{
  const bool blank_ends
      = !text.empty()
        && (text.front() == ' ' || text.front() == '\t' || text.back() == ' '
            || text.back() == '\t');
  if(!blank_ends && text.find_first_of("\"\n\r") == std::string_view::npos
     && text.find(separator) == std::string_view::npos)
  {
    out.append(text);
    return;
  }
  out.push_back('"');
  for(char c : text)
  {
    if(c == '"')
      out.push_back('"');
    out.push_back(c);
  }
  out.push_back('"');
}

//! The text write_csv_field wrote: blanks around the field trimmed, then a
//! quoted field without its quotes and with its doubled quotes made single.
inline std::string_view read_csv_field(std::string_view raw, std::string& unquoted)
{
  while(!raw.empty() && (raw.front() == ' ' || raw.front() == '\t'))
    raw.remove_prefix(1);
  while(!raw.empty() && (raw.back() == ' ' || raw.back() == '\t' || raw.back() == '\r'))
    raw.remove_suffix(1);
  if(raw.size() < 2 || raw.front() != '"' || raw.back() != '"')
    return raw;

  raw = raw.substr(1, raw.size() - 2);
  unquoted.clear();
  for(std::size_t k = 0; k < raw.size(); k++)
  {
    unquoted.push_back(raw[k]);
    if(raw[k] == '"' && k + 1 < raw.size() && raw[k + 1] == '"')
      k++;
  }
  return unquoted;
}

/** Records the input into a CSV.
 *  To record an entire device: can be a pattern expression such as foo://
 *
 *  The execution thread reads the device: it takes the values of a row at its
 *  tick, and plays the rows of a file at the time of the tick. The files are
 *  read and written on score's task pool, by one job at a time, which never
 *  touches the device nor the document: the execution thread queues it
 *  commands, rows of values included, without lock nor allocation on a tick.
 */
struct DeviceRecorder : PatternObject
{
  halp_meta(name, "CSV")
  halp_meta(author, "ossia team")
  halp_meta(category, "Control/Files")
  halp_meta(description, "Record the messages of a device at regular interval")
  halp_meta(c_name, "avnd_device_recorder")
  halp_meta(uuid, "7161ca22-5684-48f2-bde7-88933500a7fb")
  halp_meta(manual_url, "https://ossia.io/score-docs/processes/csv-recorder.html#csv-recorder")

  enum Separator
  {
    Comma,
    Semicolon,
    Pipe,
  };

  static constexpr char separator_char(Separator sep) noexcept
  {
    switch(sep)
    {
      default:
      case Separator::Comma:
        return ',';
      case Separator::Semicolon:
        return ';';
      case Separator::Pipe:
        return '|';
    }
  }

  //! The node of each address among the nodes that have a parameter, none
  //! where there is none.
  static void map_addresses(
      const std::vector<std::string>& addresses,
      const std::vector<ossia::net::node_base*>& roots,
      std::vector<ossia::net::node_base*>& nodes)
  {
    nodes.assign(addresses.size(), nullptr);
    for(auto node : roots)
      if(node->get_parameter())
        if(auto it = std::find(addresses.begin(), addresses.end(), node->osc_address());
           it != addresses.end())
          nodes[std::size_t(it - addresses.begin())] = node;
  }

  //! What a file holds, read on the pool for the execution thread to play.
  struct table
  {
    //! That of the configuration it was read for
    uint64_t generation{};
    //! The addresses of its columns, the timestamp excepted
    std::vector<std::string> columns;
    //! The rows by their time in milliseconds, or in order without time
    boost::container::flat_map<int64_t, std::vector<ossia::value>> timed;
    std::vector<std::vector<ossia::value>> untimed;
    bool timestamped{};
  };

  struct recorder_thread
  {
    explicit recorder_thread(score::PathRoots roots)
        : roots{std::move(roots)}
    {
    }
    score::PathRoots roots;
    QFile f{};
    std::string filename;
    // The columns of the file
    std::vector<std::string> columns;
    // The time of the first row of the file
    std::optional<int64_t> origin_ns;
    fmt::memory_buffer buf;
    fmt::memory_buffer cell;
    bool active{};
    char separator{','};

    void setSeparator(Separator sep) noexcept { separator = separator_char(sep); }

    void setActive(bool b)
    {
      active = b;
      reopen();
    }

    //! The file is made again only when what it records changes: a setting of
    //! the playback does not start the recording over.
    void configure(std::string path, Separator sep, bool act, std::vector<std::string> cols)
    {
      if(act == active && path == filename && separator_char(sep) == separator
         && cols == columns && (!act || f.isOpen()))
        return;
      filename = std::move(path);
      columns = std::move(cols);
      setSeparator(sep);
      setActive(act);
    }

    void reopen()
    {
      f.close();
      origin_ns.reset();
      if(!active)
        return;

      f.setFileName(filter_filename(this->filename, roots));
      if(f.fileName().isEmpty())
        return;

      if(!f.open(QIODevice::WriteOnly))
        return;

      buf.clear();
      buf.append(std::string_view{"timestamp"});
      for(const auto& col : columns)
      {
        buf.push_back(separator);
        write_csv_field(buf, col, separator);
      }
      buf.push_back('\n');
      f.write(buf.data(), qint64(buf.size()));
      f.flush();
    }

    //! A row of the values a tick observed at @p time_ns
    void write(int64_t time_ns, const std::vector<ossia::value>& values)
    {
      if(!f.isOpen())
        return;
      if(!origin_ns)
        origin_ns = time_ns;

      buf.clear();
      fmt::format_to(fmt::appender(buf), "{}", (time_ns - *origin_ns) / 1'000'000);
      for(std::size_t i = 0; i < columns.size(); i++)
      {
        buf.push_back(separator);
        if(i < values.size())
        {
          cell.clear();
          write_csv_value(cell, values[i]);
          write_csv_field(buf, {cell.data(), cell.size()}, separator);
        }
      }
      buf.push_back('\n');
      f.write(buf.data(), qint64(buf.size()));
      f.flush();
    }
  };

  struct player_thread
  {
    explicit player_thread(score::PathRoots roots)
        : roots{std::move(roots)}
    {
    }
    score::PathRoots roots;
    std::string filename;
    bool first_is_timestamp = false;
    char separator{','};

    void setSeparator(Separator sep) noexcept { separator = separator_char(sep); }

    //! The file read again. Empty when it cannot be read.
    std::unique_ptr<table> reopen(uint64_t generation)
    {
      auto t = std::make_unique<table>();
      t->generation = generation;
      t->timestamped = first_is_timestamp;

      QFile f{filter_filename(this->filename, roots)};
      if(f.fileName().isEmpty())
        return t;
      if(!f.open(QIODevice::ReadOnly) || f.size() <= 0)
        return t;
      auto data = (const char*)f.map(0, f.size());
      if(!data)
        return t;

      const std::string_view text{data, std::size_t(f.size())};
      switch(separator)
      {
        default:
        case ',':
          read<csv2::Reader<>>(text, *t);
          break;
        case ';':
          read<csv2::Reader<csv2::delimiter<';'>>>(text, *t);
          break;
        case '|':
          read<csv2::Reader<csv2::delimiter<'|'>>>(text, *t);
          break;
      }
      return t;
    }

    template <typename CsvReader>
    void read(std::string_view data, table& t)
    {
      // The reader keeps no state between iterations: the header and the
      // rows are read from the same one.
      CsvReader r;
      r.parse_view(data);

      std::string raw, unquoted;
      raw.reserve(128);
      // The header is empty when the first line is, or when the file has no
      // newline. Every step is checked against its end: ++ alone moves one
      // byte, not one cell, and past the end it never meets end() again.
      const auto header = r.header();
      bool skip_timestamp = first_is_timestamp;
      for(auto header_it = header.begin(); header_it != header.end(); ++header_it)
      {
        auto addr = *header_it;
        if(std::exchange(skip_timestamp, false))
          continue;
        raw.clear();
        addr.read_raw_value(raw);
        t.columns.emplace_back(read_csv_field(raw, unquoted));
      }
      const int columns = int(t.columns.size());

      if(first_is_timestamp)
      {
        t.timed.reserve(r.rows());
        for(const auto& row : r)
          parse_row_with_timestamps(t, columns, row, raw, unquoted);
      }
      else
      {
        t.untimed.reserve(r.rows());
        for(const auto& row : r)
          parse_row_no_timestamps(t, columns, row, raw, unquoted);
      }
    }

    //! Text the value parser does not take is a string, as the recorder
    //! writes it.
    static void parse_cell_impl(std::string_view text, ossia::value& out)
    {
      if(text.empty())
        return;
      if(auto res = State::parseValue(text))
        out = std::move(*res);
      else
        out = std::string{text};
    }

    //! Every column is read, whether a parameter is there for it or not, as
    //! one may appear while it plays: its value takes the parameter's type
    //! when it is played.
    static void parse_cell(
        const auto& cell, std::string& raw, std::string& unquoted,
        std::vector<ossia::value>& vec, int i)
    {
      raw.clear();
      cell.read_raw_value(raw);
      parse_cell_impl(read_csv_field(raw, unquoted), vec[i]);
    }

    static void parse_row_no_timestamps(
        table& t, int columns, auto& row, std::string& raw, std::string& unquoted)
    {
      // The line after the last newline is no row
      if(row.length() == 0)
        return;
      auto& vec = t.untimed.emplace_back(columns);
      int i = 0;

      for(auto it = row.begin(); it != row.end() && i < columns; ++it)
      {
        parse_cell(*it, raw, unquoted, vec, i);
        i++;
      }
    }

    static void parse_row_with_timestamps(
        table& t, int columns, auto& row, std::string& raw, std::string& unquoted)
    {
      if(row.length() <= 1)
        return;

      auto it = row.begin();
      const auto& ts = *it;

      raw.clear();
      ts.read_raw_value(raw);
      auto tstamp = ossia::parse_strict<int64_t>(read_csv_field(raw, unquoted));
      if(!tstamp)
        return;
      // Rows of the same time: the cells of the last one win
      auto& vec = t.timed[*tstamp];
      vec.resize(columns);
      int i = 0;

      for(++it; it != row.end() && i < columns; ++it)
      {
        parse_cell(*it, raw, unquoted, vec, i);
        i++;
      }
    }
  };

  // Object definition
  struct inputs_t
  {
    struct : PatternSelector
    {
      void update(DeviceRecorder& self)
      {
        PatternSelector::update(self);
        self.roots_changed = true;
      }
    } pattern;
    halp::time_chooser<"Interval", halp::range{.min = 0.00001, .max = 5., .init = 0.25}>
        time;
    struct : halp::lineedit<"File pattern", "">
    {
      //! What it writes, for the project's files
      static consteval bool output_path() { return true; }
      void update(DeviceRecorder& self) { self.update(); }
    } filename;
    struct
    {
      halp__enum("Mode", None, None, Record, Playback, Loop)
      void update(DeviceRecorder& self) { self.setMode(); }
    } mode;
    struct ts : halp::toggle<"Timestamped", halp::default_on_toggle>
    {
      halp_meta(description, "Set to true to use the first column as timestamp")
      void update(DeviceRecorder& self) { self.update(); }
    } timestamped;

    struct : halp::enum_t<Separator, "Separator">
    {
      //! Comma was named Colon
      static constexpr std::array<std::string_view, 3> former_values() noexcept
      {
        return {"Colon", "Semicolon", "Pipe"};
      }
      void update(DeviceRecorder& self) { self.update(); }
    } separator;
  } inputs;

  struct
  {
  } outputs;

  using mode_type = decltype(std::declval<inputs_t&>().mode.value);

  //! What the object asks of its files, run in order by files::drain.
  struct command
  {
    enum Kind : uint8_t
    {
      Write,     //!< time_ns, values: a row
      Configure, //!< everything else: the files are opened again
      Retire,    //!< retired: freed on the pool
    } kind{};
    mode_type mode{};
    Separator separator{};
    bool first_is_timestamp{};
    //! Whether the file played is read again, for this generation
    bool reload{};
    uint64_t generation{};
    int64_t time_ns{};
    std::string path;
    //! The header of the file recorded
    std::vector<std::string> columns;
    std::vector<ossia::value> values;
    std::unique_ptr<table> retired;
  };

  //! The commands the queue holds at least between two jobs. Beyond, a row is
  //! dropped: the files are then that many ticks behind already. A
  //! configuration or a table to free waits for the next tick instead.
  static constexpr int max_pending_commands = 256;

  //! The files, and what the execution thread asks of them. One job at a time
  //! drains the queue: the execution thread schedules one only when none is
  //! scheduled, so the files are never used from two threads at once, without
  //! a lock.
  struct files
  {
    explicit files(const score::PathRoots& roots)
        : recorder{roots}
        , player{roots}
    {
    }

    recorder_thread recorder;
    player_thread player;
    ossia::spsc_queue<command> commands{max_pending_commands};
    //! Rows written, for the execution thread to fill again
    ossia::spsc_queue<std::vector<ossia::value>> free_rows{max_pending_commands};
    //! Files read, for the execution thread to play
    ossia::spsc_queue<std::unique_ptr<table>> tables{max_pending_commands};
    std::atomic_bool scheduled{};

    enum pushed
    {
      full,     //!< Not queued: the command is untouched
      queued,   //!< A job is scheduled already
      schedule, //!< A job has to be scheduled
    };

    //! On the execution thread.
    [[nodiscard]] pushed push(command& c) noexcept
    {
      if(!commands.try_enqueue(std::move(c)))
        return full;
      return scheduled.exchange(true, std::memory_order_acq_rel) ? queued : schedule;
    }

    //! On a pool thread.
    void drain()
    {
      command c;
      for(;;)
      {
        while(commands.try_dequeue(c))
          apply(c);
        // A command pushed before this saw `scheduled` set and scheduled no
        // job: it is seen in the queue below.
        scheduled.exchange(false, std::memory_order_acq_rel);
        if(commands.size_approx() == 0)
          return;
        if(scheduled.exchange(true, std::memory_order_acq_rel))
          return;
      }
    }

    void apply(command& c)
    {
      switch(c.kind)
      {
        case command::Write:
          recorder.write(c.time_ns, c.values);
          // The values are freed here; the row itself too when the execution
          // thread has enough of them already.
          c.values.clear();
          (void)free_rows.try_enqueue(std::move(c.values));
          break;
        case command::Configure: {
          recorder.configure(
              c.path, c.separator, c.mode == mode_type::Record, std::move(c.columns));

          player.filename = std::move(c.path);
          player.first_is_timestamp = c.first_is_timestamp;
          player.setSeparator(c.separator);
          if(c.reload && (c.mode == mode_type::Playback || c.mode == mode_type::Loop))
            (void)tables.try_enqueue(player.reopen(c.generation));
          break;
        }
        case command::Retire:
          c.retired.reset();
          break;
      }
    }
  };

  struct
  {
    std::function<void(std::shared_ptr<files>)> request;
    static void work(std::shared_ptr<files>&& f) { f->drain(); }
    //! Run even once the object is gone: the rows it queued are written, and
    //! what it retired is freed here. The job touches neither the device nor
    //! the document.
    static bool must_run(const std::shared_ptr<files>&) noexcept { return true; }
  } worker;

  using tick = halp::tick_musical;

  //! Whether the command was queued
  bool send(command& c)
  {
    if(!m_files)
      return false;
    switch(m_files->push(c))
    {
      case files::full:
        return false;
      case files::schedule:
        worker.request(m_files);
        [[fallthrough]];
      case files::queued:
        return true;
    }
    return true;
  }

  void setMode() { configure(); }

  void prepare()
  {
    // Once: the files outlive a change of buffer size, which calls this again
    // on the execution thread.
    if(m_files)
      return;
    SCORE_ASSERT(ossia_document_context);
    m_files = std::make_shared<files>(score::pathRoots(*ossia_document_context));
    m_to_retire.reserve(8);
    started = false;
    configure();
  }

  void update() { configure(); }

  //! On the execution thread: the files open again with the current
  //! controls, and record the parameters of the current nodes.
  void configure()
  {
    if(!m_files)
      return;

    m_rec_columns.clear();
    m_rec_nodes.clear();
    for(auto node : roots)
    {
      if(node->get_parameter())
      {
        m_rec_columns.push_back(node->osc_address());
        m_rec_nodes.push_back(node);
      }
    }

    // The rows a tick fills, made here and not on a tick: as many as the
    // queue holds, each with room for a value per column
    if(inputs.mode.value == mode_type::Record)
    {
      const std::size_t n = m_rec_nodes.size();
      m_rows.reserve(max_pending_commands);
      while(m_rows.size() < std::size_t(max_pending_commands))
        m_rows.emplace_back().reserve(n);
      for(auto& r : m_rows)
        r.reserve(n);
    }

    // The file played is read again when it is another one, or read another
    // way: what plays until then is of the previous configuration.
    const bool playing
        = inputs.mode.value == mode_type::Playback || inputs.mode.value == mode_type::Loop;
    const Separator sep = inputs.separator;
    const bool reload = playing != m_playing || sep != m_play_separator
                        || inputs.timestamped != m_play_timestamped
                        || inputs.filename.value != m_play_path;
    if(reload)
    {
      m_playing = playing;
      m_play_separator = sep;
      m_play_timestamped = inputs.timestamped;
      m_play_path = inputs.filename.value;
      ++m_generation;
      retire(std::move(m_table));
      m_play_nodes.clear();
    }

    m_pending_config = command{
        .kind = command::Configure,
        .mode = inputs.mode.value,
        .separator = sep,
        .first_is_timestamp = inputs.timestamped,
        // A configuration still waiting for room may have to read its file
        .reload = reload || (m_pending_config && m_pending_config->reload),
        .generation = m_generation,
        .path = inputs.filename.value,
        .columns = m_rec_columns};
    flush();
  }

  //! What waits for room in the queue: the configuration first, as the rows
  //! after it are of its file.
  void flush()
  {
    if(m_pending_config && send(*m_pending_config))
      m_pending_config.reset();
    while(!m_to_retire.empty())
    {
      command c{.kind = command::Retire, .retired = std::move(m_to_retire.back())};
      if(!send(c))
      {
        m_to_retire.back() = std::move(c.retired);
        break;
      }
      m_to_retire.pop_back();
    }
  }

  void retire(std::unique_ptr<table> t)
  {
    if(t)
      m_to_retire.push_back(std::move(t));
  }

  //! The nodes changed: the file recorded keeps its columns, and the columns
  //! played go to the nodes of their addresses now.
  void remap()
  {
    map_addresses(m_rec_columns, roots, m_rec_nodes);
    if(m_table)
      map_addresses(m_table->columns, roots, m_play_nodes);
  }

  void record(int64_t time_ns)
  {
    // The rows of a configuration not yet queued would go before it
    if(m_pending_config)
    {
      m_dropped_rows++;
      return;
    }

    // A row made by configure() or written by the pool: none is made here.
    // Without one, the pool is that many rows behind: this one is dropped.
    command c{.kind = command::Write, .time_ns = time_ns};
    if(m_spare_row.capacity() > 0)
      c.values = std::move(m_spare_row);
    else if(!m_rows.empty())
    {
      c.values = std::move(m_rows.back());
      m_rows.pop_back();
    }
    else if(!m_files->free_rows.try_dequeue(c.values))
    {
      m_dropped_rows++;
      return;
    }

    c.values.resize(m_rec_nodes.size());
    for(std::size_t i = 0; i < m_rec_nodes.size(); i++)
    {
      auto node = m_rec_nodes[i];
      if(auto p = node ? node->get_parameter() : nullptr)
        c.values[i] = p->value();
      else
        c.values[i] = ossia::value{};
    }

    if(!send(c))
    {
      m_dropped_rows++;
      m_spare_row = std::move(c.values);
    }
  }

  void push_row(const std::vector<ossia::value>& row)
  {
    const auto n = std::min(row.size(), m_play_nodes.size());
    for(std::size_t i = 0; i < n; i++)
    {
      auto& v = row[i];
      if(!v.valid())
        continue;
      if(auto p = m_play_nodes[i] ? m_play_nodes[i]->get_parameter() : nullptr)
      {
        if(auto t = p->get_value_type(); v.get_type() != t)
          p->push_value(ossia::convert(v, t));
        else
          p->push_value(v);
      }
    }
  }

  void play(int64_t time_ns, bool loops)
  {
    // The file read last for the current configuration
    std::unique_ptr<table> t;
    while(m_files->tables.try_dequeue(t))
    {
      if(t->generation == m_generation)
      {
        retire(std::move(m_table));
        m_table = std::move(t);
        map_addresses(m_table->columns, roots, m_play_nodes);
        m_play_index = 0;
        m_play_origin_ns = time_ns;
      }
      else
      {
        retire(std::move(t));
      }
    }
    if(!m_table)
      return;

    if(m_table->timestamped)
    {
      auto& rows = m_table->timed;
      if(rows.empty())
        return;
      int64_t ms = (time_ns - m_play_origin_ns) / 1'000'000;
      if(const auto length = rows.rbegin()->first + 1; loops && length > 0)
        ms %= length;
      // The last row at or before now; none before the first
      auto it = rows.upper_bound(ms);
      if(it == rows.begin())
        return;
      push_row(std::prev(it)->second);
    }
    else
    {
      auto& rows = m_table->untimed;
      if(loops && m_play_index >= std::ssize(rows))
        m_play_index = 0;
      if(m_play_index < std::ssize(rows))
        push_row(rows[m_play_index++]);
    }
  }

  void operator()(const halp::tick_musical& tk)
  {
    int64_t elapsed_ns = 0.;
    if(!first_message_sent_pos)
      first_message_sent_pos = tk.position_in_nanoseconds;
    if(last_message_sent_pos)
      elapsed_ns = tk.position_in_nanoseconds - *last_message_sent_pos;

    if(elapsed_ns > 0 && elapsed_ns < inputs.time.value * 1e9)
      return;
    last_message_sent_pos = tk.position_in_nanoseconds;

    if(m_paths.empty() || !m_files)
      return;

    if(!std::exchange(started, true))
    {
      inputs.pattern.reprocess();
      roots_changed = false;
      configure();
    }
    else if(inputs.pattern.observer.dirty || std::exchange(roots_changed, false))
    {
      if(inputs.pattern.observer.dirty)
        inputs.pattern.reprocess();
      remap();
    }
    flush();

    const auto now = int64_t(tk.position_in_nanoseconds);
    switch(inputs.mode)
    {
      case mode_type::None:
        break;
      case mode_type::Record:
        record(now);
        break;
      case mode_type::Playback:
      case mode_type::Loop:
        play(now, inputs.mode == mode_type::Loop);
        break;
    }
  }

  const score::DocumentContext* ossia_document_context{};
  std::shared_ptr<files> m_files;
  std::optional<int64_t> first_message_sent_pos;
  std::optional<int64_t> last_message_sent_pos;
  bool started{};
  bool roots_changed{};

  //! Execution thread. Each configuration has a new generation: a file read
  //! for a former one is not played.
  uint64_t m_generation{};
  std::optional<command> m_pending_config;
  std::vector<std::unique_ptr<table>> m_to_retire;

  //! The header of the file recorded, and the node of each column now
  std::vector<std::string> m_rec_columns;
  std::vector<ossia::net::node_base*> m_rec_nodes;
  //! A row that found no room in the queue, filled again next time
  std::vector<ossia::value> m_spare_row;
  //! Rows made by configure(), for the ticks to fill
  std::vector<std::vector<ossia::value>> m_rows;
  //! Rows not recorded as the queue was full
  int64_t m_dropped_rows{};

  //! What the file played was read for
  bool m_playing{};
  Separator m_play_separator{};
  bool m_play_timestamped{};
  std::string m_play_path;

  //! The file played, and the node of each of its columns now
  std::unique_ptr<table> m_table;
  std::vector<ossia::net::node_base*> m_play_nodes;
  int64_t m_play_index{};
  int64_t m_play_origin_ns{};
};
}
