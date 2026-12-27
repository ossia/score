#pragma once
#include <State/Address.hpp>

#include <ossia/network/value/value.hpp>

#include <QString>

#include <score_lib_process_export.h>

#include <cstdint>
#include <functional>
#include <optional>
#include <utility>
#include <vector>

class QObject;
namespace score
{
class Command;
}

namespace LocalTree
{
using AddressMapping
    = std::function<std::optional<::State::AddressAccessor>(const ::State::AddressAccessor&)>;

//! An object which stores addresses out of ports: they are followed as those of
//! states and ports are
struct SCORE_LIB_PROCESS_EXPORT AddressHolder
{
  virtual ~AddressHolder();

  virtual void
  forEachAddress(const std::function<void(const ::State::AddressAccessor&)>& f) const
      = 0;
  //! Not an edit: what the addresses point to was renamed or copied
  virtual void mapAddresses(const AddressMapping& map) = 0;
  virtual void onAddressesChanged(QObject& receiver, std::function<void()> f) = 0;

  //! The edit, by hand, which mapAddresses is not. Null when nothing changes.
  virtual score::Command* changeAddresses(const AddressMapping& map) const = 0;
  //! How the user knows it
  virtual QString holderName() const = 0;

  //! The values sent to the addresses, each with its place
  virtual void forEachValue(
      const std::function<
          void(int64_t, const ::State::AddressAccessor&, const ossia::value&)>& f) const;
  using PlacedValues = std::vector<std::pair<int64_t, ossia::value>>;
  //! For commands: other values at some of the places forEachValue gives
  virtual void setValues(const PlacedValues& values);
};
}
