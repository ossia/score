#pragma once
#include <score/tools/std/Optional.hpp>

#include <ossia/network/value/destination.hpp>

#include <score_lib_process_export.h>

namespace State
{
struct Address;
struct AddressAccessor;
}
namespace ossia
{
struct execution_state;
class value;
}
namespace LocalTree
{
class ScriptableTreeBase;
}
namespace ossia::net
{
class node_base;
}
namespace Execution
{

SCORE_LIB_PROCESS_EXPORT
ossia::net::node_base*
findNode(const ossia::execution_state& st, const State::Address& addr);

//! While it exists, findNode does not find `root` nor what is under it, which are
//! about to be destroyed. UI thread.
class SCORE_LIB_PROCESS_EXPORT LeavingNode
{
public:
  explicit LeavingNode(const ossia::net::node_base& root) noexcept;
  ~LeavingNode();
  LeavingNode(const LeavingNode&) = delete;
  LeavingNode& operator=(const LeavingNode&) = delete;

private:
  const ossia::net::node_base* m_previous{};
};

SCORE_LIB_PROCESS_EXPORT
std::optional<ossia::destination> makeDestination(
    const ossia::execution_state& devices, const State::AddressAccessor& addr);

//! Where a message of the document goes when it plays, from a State or from a
//! Messages process. An address of a port a process does not have yet is
//! reserved in `tree`, when there is one, with `sample` as its first value.
SCORE_LIB_PROCESS_EXPORT
std::optional<ossia::destination> messageDestination(
    const ossia::execution_state& devices, LocalTree::ScriptableTreeBase* tree,
    const State::AddressAccessor& addr, const ossia::value& sample);
}
