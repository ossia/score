#pragma once
#include <State/Address.hpp>

#include <Process/TimeValue.hpp>

#include <ossia/network/value/value.hpp>

#include <QPoint>

#include <score_plugin_automation_export.h>

#include <optional>

class QWidget;
namespace Device
{
struct AddressSettings;
}
namespace Explorer
{
class AddressValueWidget;
}
namespace score
{
struct DocumentContext;
}

namespace Messages
{
//! A message as it is typed in: the address is asked for when it is not set
struct MessageForm
{
  State::AddressAccessor address;
  TimeVal date{};
  ossia::value value;
};

//! The parameter of an address, when a device has it
const Device::AddressSettings*
settingsOf(const score::DocumentContext& ctx, const State::AddressAccessor& addr);

//! The editor of a value sent to an address; none for an impulse
//! For a new message: what the address has, or the first of the scenes it launches
SCORE_PLUGIN_AUTOMATION_EXPORT ossia::value newValue(
    const score::DocumentContext& ctx, const State::AddressAccessor& addr,
    const ossia::value& current);

SCORE_PLUGIN_AUTOMATION_EXPORT Explorer::AddressValueWidget* makeValueEditor(
    const score::DocumentContext& ctx, const State::AddressAccessor& addr,
    const ossia::value& value, QWidget* parent);

//! Nothing when it is given up
std::optional<MessageForm>
askMessage(const score::DocumentContext& ctx, const MessageForm& before, QPoint pos);
}
