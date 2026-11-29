#pragma once
#include <Sync/EndpointFactory.hpp>

#include <ossia/sync/smpte.hpp>

namespace Sync
{
//! The MTC / Art-Net rates, as the Choice option stores them
SCORE_PLUGIN_SYNC_EXPORT ossia::sync::frame_rate timecodeRate(const QString& value) noexcept;
SCORE_PLUGIN_SYNC_EXPORT Option timecodeRateOption();

#define SCORE_SYNC_ENDPOINT(Name, Uuid)                                          \
  class Name final : public EndpointFactory                                      \
  {                                                                              \
    SCORE_CONCRETE(Uuid)                                                         \
  public:                                                                        \
    QString kind() const override;                                               \
    QString prettyName() const override;                                         \
    QString shortName() const override;                                          \
    bool isClock() const override;                                               \
    ossia::sync::time_domain domain() const override;                            \
    bool supports(const UuidKey<Device::ProtocolFactory>& p) const override;     \
    bool canReceive(const UuidKey<Device::ProtocolFactory>& p) const override;   \
    bool canSend(const UuidKey<Device::ProtocolFactory>& p) const override;      \
    std::vector<Option> options() const override;                                \
    QString nodeName() const override;                                           \
    ossia::sync::command_families commands() const override;                     \
    std::shared_ptr<ossia::sync::endpoint>                                       \
    make(Device::DeviceInterface& dev, const Device::SyncEndpointSettings& s)    \
        const override;                                                          \
  };

SCORE_SYNC_ENDPOINT(MtcEndpointFactory, "5a7c2f1e-8b3d-4e6a-9c1f-0d2b4e6f8a13")
SCORE_SYNC_ENDPOINT(MidiClockEndpointFactory, "6b8d3a2f-9c4e-4f7b-8d2a-1e3c5f7a9b24")
SCORE_SYNC_ENDPOINT(MmcEndpointFactory, "7c9e4b3a-0d5f-4a8c-9e3b-2f4d6a8b0c35")
SCORE_SYNC_ENDPOINT(MscEndpointFactory, "8d0f5c4b-1e6a-4b9d-8f4c-3a5e7b9c1d46")
SCORE_SYNC_ENDPOINT(ArtnetTimecodeEndpointFactory, "9e1a6d5c-2f7b-4cae-9a5d-4b6f8c0d2e57")
SCORE_SYNC_ENDPOINT(ArtnetTriggerEndpointFactory, "af2b7e6d-3a8c-4dbf-8b6e-5c7a9d1e3f68")
SCORE_SYNC_ENDPOINT(OscCommandsEndpointFactory, "b03c8f7e-5c9d-4e0a-9d7f-6d8b0e2f4a80")
SCORE_SYNC_ENDPOINT(OscPositionEndpointFactory, "c14d9a8f-6dae-4f1b-8e80-7e9c1f3a5b91")
SCORE_SYNC_ENDPOINT(JackTransportEndpointFactory, "d25eab90-7ebf-4a2c-9f91-8fad2a4b6ca2")

#undef SCORE_SYNC_ENDPOINT
}
