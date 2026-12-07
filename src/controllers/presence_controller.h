#pragma once

#include "app-window.h"

#include "core/presence/rich_presence.h"
#include "core/settings/settings_store.h"

#include <optional>
#include <string>

namespace slidal
{

// Publishes the track that is currently playing to the local Discord client.
// It is strictly additive: it observes the Player global and never touches
// playback or audio.
class PresenceController
{
  public:
    PresenceController(slint::ComponentHandle<AppWindow> window, SettingsStore &settings);

    // Discord only accepts a client id for an application that exists on the
    // Developer Portal (an unknown one is answered with "Invalid Client ID"),
    // so this is a build-time default. The small image has the same story: it
    // resolves only against art assets uploaded to that same application.
    static constexpr const char *k_discord_application_id = "1579278318119952508";
    static constexpr const char *k_small_image_key = "slidal";

    [[nodiscard]] bool has_small_image_asset() const;

    // Driven by the settings toggle and by the initial settings snapshot.
    void set_rich_presence_enabled(bool enabled);

    // Called from the player tick: keeps the card alive and moves the "end"
    // timestamp while seeking.
    void tick();

    void sign_out_reset();

  private:
    [[nodiscard]] std::optional<presence::Activity> build_activity() const;
    [[nodiscard]] std::string artist_names() const;
    void publish_connection(bool connected);

    slint::ComponentHandle<AppWindow> window_;
    SettingsStore &settings_;
    presence::RichPresenceClient presence_;
};

} // namespace slidal
