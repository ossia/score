#pragma once
#include <Library/ExternalSettings.hpp>

namespace Freesound
{
class Auth;
//! Lets Settings observe an account owned by an open Freesound panel.
void observeAccount(Auth& account);

class ClientPreferencesFactory final : public Library::External::TabFactory
{
  SCORE_CONCRETE("13b918bb-80e0-4877-a77a-f81f4c92c0db")
public:
  QString name() const override;
  Library::External::Tab* make(const score::ApplicationContext&, QWidget*) const override;
};
}
