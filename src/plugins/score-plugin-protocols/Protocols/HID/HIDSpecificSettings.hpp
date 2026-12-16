#pragma once
#include <QString>

#include <cstdint>

#include <verdigris>

namespace Protocols
{
enum class HIDDefault : int8_t
{
  None,
  Keyboard,
  Mouse
};

struct HIDSpecificSettings
{
  QString path;
  QString serial;
  QString product;
  int vendorId{};
  int productId{};
  int interfaceNumber{-1};
  int usagePage{};
  int usage{};
  HIDDefault defaultDevice{HIDDefault::None};
};
}

Q_DECLARE_METATYPE(Protocols::HIDSpecificSettings)
W_REGISTER_ARGTYPE(Protocols::HIDSpecificSettings)
