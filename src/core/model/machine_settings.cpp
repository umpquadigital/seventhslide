#include "seventhslide/model/machine_settings.hpp"

#include "seventhslide/json/read.hpp"
#include "seventhslide/util/enum_names.hpp"
#include "seventhslide/util/strings.hpp"

#include <algorithm>

namespace seventhslide::model {
namespace {

constexpr util::Named<NdiTransport> k_ndi_transport_names[] = {
    {NdiTransport::Automatic, "auto"},
    {NdiTransport::ReliableUdp, "rudp"},
    {NdiTransport::Udp, "udp"},
    {NdiTransport::MultiTcp, "multi_tcp"},
    {NdiTransport::SingleTcp, "tcp"},
};

}  // namespace

bool remote_pin_allowed(std::string_view pin) noexcept
{
    return pin.empty()
           || (pin.size() >= k_shortest_remote_pin && std::ranges::all_of(pin, util::is_digit));
}

std::string_view ndi_transport_key(NdiTransport transport) noexcept
{
    return util::name_of(k_ndi_transport_names, transport);
}

NdiTransport ndi_transport_from_key(std::string_view key) noexcept
{
    return util::value_of(k_ndi_transport_names, key);
}

nlohmann::json MachineSettings::to_json() const
{
    nlohmann::json j = nlohmann::json::object();
    j[std::string(k_setting_remote_enabled)] = remote_enabled;
    j[std::string(k_setting_web_remote_enabled)] = web_remote_enabled;
    j[std::string(k_setting_remote_pin)] = remote_pin;
    j[std::string(k_setting_remote_port)] = remote_port;
    j[std::string(k_setting_sync_pause_live)] = sync_pause_live;
    j[std::string(k_setting_ndi_transport)] = std::string(ndi_transport_key(ndi_transport));
    j[std::string(k_setting_take_fade_ms)] = take_fade_ms;
    j[std::string(k_setting_listen_device)] = listen_device;
    j[std::string(k_setting_listen_device_name)] = listen_device_name;
    j[std::string(k_setting_listen_off)] = listen_off;
    return j;
}

MachineSettings MachineSettings::from_json(const nlohmann::json& j)
{
    MachineSettings s;
    // The constants name string literals, so ``data()`` is NUL-terminated.
    s.remote_enabled = json::bool_or(j, k_setting_remote_enabled.data(), false);
    s.web_remote_enabled = json::bool_or(j, k_setting_web_remote_enabled.data(), true);
    s.remote_pin = util::trim(json::str_or(j, k_setting_remote_pin.data()));
    s.remote_port = normalize_remote_port(
        json::int_or(j, k_setting_remote_port.data(), k_default_remote_port));
    s.sync_pause_live = json::bool_or(j, k_setting_sync_pause_live.data(), true);
    s.ndi_transport =
        ndi_transport_from_key(util::trim(json::str_or(j, k_setting_ndi_transport.data())));
    s.take_fade_ms = normalize_take_fade_ms(
        json::int_or(j, k_setting_take_fade_ms.data(), k_default_take_fade_ms));
    // A device's id is the system's own, kept as it was given.
    s.listen_device = json::str_or(j, k_setting_listen_device.data());
    s.listen_device_name = json::str_or(j, k_setting_listen_device_name.data());
    s.listen_off = json::bool_or(j, k_setting_listen_off.data(), false);
    return s;
}

}  // namespace seventhslide::model
