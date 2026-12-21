#pragma once
#include <array>
#include <cstdint>
#include <vector>

namespace Protocols::MIDIDevices
{
/**
 * What a channel message addresses, as a table rather than a hash map.
 *
 * A channel message (0x80 to 0xE0) addresses at most 7 statuses x 16 channels
 * x 128 numbers. The table has one page of 128 slots per (status, channel)
 * that some binding uses, and each slot names the bucket of bindings that
 * message reaches: a lookup is two indexed loads, with no hashing or probing,
 * and a controller that uses one channel costs one 256-byte page.
 *
 * Anything else, a status outside 0x80-0xEF, a channel outside 1-16 or a
 * number outside 0-127, addresses nothing: no message on the wire carries it.
 *
 * Filled while the device is built, read by the input callback; it is not
 * changed while the input port is open.
 */
template <typename T>
class midi_message_index
{
public:
  using bucket = std::vector<T*>;

  void add(int status, int channel, int number, T* value)
  {
    const unsigned s = unsigned(status - 0x80) >> 4;
    const unsigned c = unsigned(channel - 1);
    if(s >= 7 || c >= 16 || unsigned(number) >= 128)
      return;

    auto& page = m_page[s * 16 + c];
    if(page == 0)
    {
      m_pages.emplace_back();
      page = uint16_t(m_pages.size());
    }

    auto& slot = m_pages[page - 1][number];
    if(slot == 0)
    {
      slot = uint16_t(m_buckets.size());
      m_buckets.emplace_back();
    }
    m_buckets[slot].push_back(value);
  }

  //! The bindings the message reaches, or nullptr for none.
  const bucket* find(int status, int channel, int number) const noexcept
  {
    const unsigned s = unsigned(status - 0x80) >> 4;
    const unsigned c = unsigned(channel - 1);
    if(s >= 7 || c >= 16 || unsigned(number) >= 128)
      return nullptr;

    // A (status, channel) that nothing uses is the common miss: one load.
    const uint16_t page = m_page[s * 16 + c];
    if(page == 0)
      return nullptr;
    const uint16_t slot = m_pages[page - 1][number];
    return slot ? &m_buckets[slot] : nullptr;
  }

  //! How many distinct messages reach a binding.
  std::size_t size() const noexcept { return m_buckets.size() - 1; }

private:
  // 0: no page; else the page's index + 1. 7 * 16 pages at most.
  std::array<uint16_t, 7 * 16> m_page{};
  std::vector<std::array<uint16_t, 128>> m_pages;
  // Bucket 0 is never used, so that a slot is the index of its bucket.
  // 7 * 16 * 128 buckets at most: a uint16_t slot always fits.
  std::vector<bucket> m_buckets{bucket{}};
};
}
