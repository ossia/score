#pragma once

#include <ossia/network/value/value.hpp>
#include <ossia/network/value/value_conversion.hpp>

#include <halp/controls.hpp>
#include <halp/meta.hpp>

#include <algorithm>
#include <optional>
#include <utility>
#include <vector>

namespace avnd_tools
{

struct Table1D
{
  halp_meta(name, "Table (1D)")
  halp_meta(author, "ossia team")
  halp_meta(category, "Control/Data Processing")
  halp_meta(description, "Store arbitrary data in a 1-dimensional table")
  halp_meta(c_name, "avnd_table_1d")
  halp_meta(uuid, "a7b3c1d2-4e5f-6789-abcd-ef0123456781")
  halp_meta(manual_url, "https://ossia.io/score-docs/processes/table.html")
  halp_flag(process_exec);

  using value_type = ossia::value;

  // Edits (Set to Fill, Clear) are ignored while Lock is held. Front, Back,
  // Size and All are sent when the content changes, when the process starts
  // and on Dump; Output when a Read finds a cell, and on Dump. The content is
  // kept when the process restarts, and is not saved in the document.
  struct
  {
    struct : halp::val_port<"Read", std::optional<int64_t>>
    {
      void update(Table1D& t)
      {
        if(value)
          t.read(*value);
      }
    } read;

    struct : halp::val_port<"Set", std::pair<int64_t, ossia::value>>
    {
      void update(Table1D& t)
      {
        if(!t.inputs.lock)
          t.set(value.first, value.second);
      }
    } set;

    struct : halp::val_port<"Prepend", ossia::value>
    {
      void update(Table1D& t)
      {
        if(!t.inputs.lock)
          t.prepend(value);
      }
    } prepend;

    struct : halp::val_port<"Append", ossia::value>
    {
      void update(Table1D& t)
      {
        if(!t.inputs.lock)
          t.append(value);
      }
    } append;

    struct : halp::val_port<"Insert", std::pair<int64_t, ossia::value>>
    {
      void update(Table1D& t)
      {
        if(!t.inputs.lock)
          t.insert(value.first, value.second);
      }
    } insert;

    struct : halp::val_port<"Erase", int64_t>
    {
      void update(Table1D& t)
      {
        if(!t.inputs.lock)
          t.erase(value);
      }
    } erase;

    struct : halp::val_port<"Pop front", bool>
    {
      void update(Table1D& t)
      {
        if(value && !t.inputs.lock)
          t.pop_front();
      }
    } pop_front;

    struct : halp::val_port<"Pop back", bool>
    {
      void update(Table1D& t)
      {
        if(value && !t.inputs.lock)
          t.pop_back();
      }
    } pop_back;

    struct : halp::val_port<"Resize", int64_t>
    {
      void update(Table1D& t)
      {
        if(!t.inputs.lock)
          t.resize(value);
      }
    } resize;

    struct : halp::val_port<"Fill", ossia::value>
    {
      void update(Table1D& t)
      {
        if(!t.inputs.lock)
          t.fill(value);
      }
    } fill_port;

    halp::maintained_button<"Clear"> clear;
    halp::maintained_button<"Lock"> lock;
    struct : halp::impulse_button<"Dump">
    {
      void update(Table1D& t)
      {
        t.read_result = t.buffer;
        t.changed = true;
      }
    } dump;
  } inputs;

  struct
  {
    halp::val_port<"Output", std::optional<ossia::value>> output;
    halp::val_port<"Front", std::optional<ossia::value>> front;
    halp::val_port<"Back", std::optional<ossia::value>> back;
    halp::val_port<"Size", std::optional<int64_t>> size;
    halp::val_port<"All", std::optional<std::vector<ossia::value>>> all;
  } outputs;

  std::vector<value_type> buffer;
  std::optional<ossia::value> read_result;
  bool changed{true};

  void start() { changed = true; }

  void read(int64_t index)
  {
    if(index < 0)
      return;

    const std::size_t idx = static_cast<std::size_t>(index);
    if(idx >= buffer.size())
      return;

    read_result = buffer[idx];
  }

  void set(int64_t index, const value_type& value)
  {
    if(index < 0 || index >= INT_MAX)
      return;

    const std::size_t idx = static_cast<std::size_t>(index);

    if(idx >= buffer.size())
      buffer.resize(idx + 1);

    buffer[idx] = value;
    changed = true;
  }

  void prepend(const value_type& value)
  {
    buffer.insert(buffer.begin(), value);
    changed = true;
  }

  void append(const value_type& value)
  {
    buffer.push_back(value);
    changed = true;
  }

  void insert(int64_t index, const value_type& value)
  {
    if(index < 0)
      return;

    const std::size_t idx = static_cast<std::size_t>(index);

    if(idx >= buffer.size())
    {
      set(index, value);
      return;
    }

    buffer.insert(buffer.begin() + idx, value);
    changed = true;
  }

  void erase(int64_t index)
  {
    if(index < 0)
      return;

    const std::size_t idx = static_cast<std::size_t>(index);

    if(idx >= buffer.size())
      return;

    buffer.erase(buffer.begin() + idx);
    changed = true;
  }

  void pop_front()
  {
    if(buffer.empty())
      return;
    buffer.erase(buffer.begin());
    changed = true;
  }

  void pop_back()
  {
    if(buffer.empty())
      return;
    buffer.pop_back();
    changed = true;
  }

  void resize(int64_t new_size)
  {
    if(new_size < 0 || std::size_t(new_size) == buffer.size())
      return;
    buffer.resize(static_cast<std::size_t>(new_size));
    changed = true;
  }

  void fill(const value_type& value)
  {
    if(buffer.empty())
      return;
    std::fill(buffer.begin(), buffer.end(), value);
    changed = true;
  }

  void do_clear()
  {
    if(buffer.empty())
      return;
    buffer.clear();
    changed = true;
  }

  void operator()()
  {
    outputs.output.value = std::exchange(read_result, std::nullopt);

    if(inputs.clear && !inputs.lock)
      do_clear();

    if(!std::exchange(changed, false))
    {
      outputs.size.value.reset();
      outputs.front.value.reset();
      outputs.back.value.reset();
      outputs.all.value.reset();
      return;
    }

    const std::size_t sz = buffer.size();
    outputs.size.value = static_cast<int64_t>(sz);
    // An empty table has no front nor back: an empty value, sent as nothing.
    outputs.front.value = sz > 0 ? buffer.front() : ossia::value{};
    outputs.back.value = sz > 0 ? buffer.back() : ossia::value{};
    outputs.all.value = buffer;
  }
};

} // namespace avnd_tools
