#include "controllers/presence_controller.h"

#include "core/tidal/json_api.h"

#include <algorithm>
#include <chrono>
#include <utility>

namespace slidal
{

namespace
{

[[nodiscard]] std::int64_t now_ms()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

// The card is drawn at up to ~300px, so ask for a deliberately large variant:
// Discord downsamples it and a 1080px source stays sharp on any display.
constexpr int k_large_artwork_target = 1080;

} // namespace

PresenceController::PresenceController(slint::ComponentHandle<AppWindow> window,
                                       SettingsStore &settings)
    : window_(std::move(window)),
      settings_(settings),
      presence_(presence::RichPresenceClient::Config{
          k_discord_application_id,
          k_small_image_key,
          "Slidal",
      })
{
    presence_.set_on_state_changed(
        [this](bool connected) { publish_connection(connected); });
}

void PresenceController::set_rich_presence_enabled(bool enabled)
{
    settings_.set_rich_presence(enabled);
    if (!enabled) {
        presence_.update(false, std::nullopt);
        publish_connection(false);
        return;
    }
    presence_.update(true, build_activity());
}

void PresenceController::publish_connection(bool connected)
{
    // Discord reports "connected" independently of our handshake; the settings
    // page shows it as a live status dot next to the toggle.
    window_->global<PresenceView>().set_discord_connected(connected);
}

std::string PresenceController::artist_names() const
{
    const auto track = window_->global<Player>().get_current_track();
    std::string names;
    if (!track.artists)
        return names;
    const auto count = static_cast<std::size_t>(track.artists->row_count());
    for (std::size_t index = 0; index < count; ++index) {
        if (index > 0)
            names += ", ";
        names += std::string{track.artists->row_data(index).value().name};
    }
    return names;
}

bool PresenceController::has_small_image_asset() const
{
    // Discord's asset registry is not queryable without a bot token, so this is
    // an explicit opt-in: the build ships without the badge, and a user whose
    // application has an Art Asset named k_small_image_key can enable it.
    return settings_.get().discord_asset_badge;
}

std::optional<presence::Activity> PresenceController::build_activity() const
{
    const auto &player = window_->global<Player>();
    const auto track = player.get_current_track();
    if (track.id == 0)
        return std::nullopt;

    presence::Activity activity;
    const std::string title = std::string{track.title};
    const std::string version = std::string{track.version};
    activity.details = version.empty() ? title : title + " (" + version + ")";

    // Discord validates every text field at 2..128 characters and rejects the
    // whole SET_ACTIVITY with a 4000 otherwise, so an unknown artist or album
    // must never leave a field empty or one character long.
    const std::string artists = artist_names();
    activity.state = artists.empty() ? "Unknown artist" : artists;
    activity.large_text = std::string{track.album}.empty() ? activity.details
                                                           : std::string{track.album};

    // The artwork URL goes to Discord as a PLAIN https:// URL. Discord rewrites
    // external images into its own "mp:external/<hash>/https/..." form and
    // loads them from there; if we prefix "mp:" ourselves it strips the field
    // entirely and the card shows no artwork at all.
    const std::string cover_url = std::string{track.cover_url};
    if (!cover_url.empty())
        activity.large_image = tidal::upscale_cover_url(cover_url, k_large_artwork_target);

    // The small badge resolves against an uploaded Art Asset whose key must
    // match exactly. Until that asset exists on the application Discord drops
    // the unknown key (taking large_text with it), so the key is only sent when
    // the application is configured for it.
    if (has_small_image_asset())
        activity.small_image = k_small_image_key;
    activity.small_text = "Slidal";

    // Player.duration is in SECONDS (the UI renders it through
    // Format.track-duration, which divides by 60), while Discord wants every
    // timestamp in milliseconds.
    const auto duration_s = static_cast<std::int64_t>(player.get_duration());
    const auto duration = duration_s * 1000;
    const auto elapsed = static_cast<std::int64_t>(
        std::clamp(player.get_progress(), 0.0f, 1.0f) * static_cast<float>(duration));
    const auto now = now_ms();

    // Paused: keep the elapsed position frozen and drop the end timestamp so
    // Discord stops counting (and shows no progress bar).
    if (!player.get_is_playing()) {
        activity.start_ms = now - elapsed;
        return activity;
    }

    activity.start_ms = now - elapsed;
    if (duration > 0)
        activity.end_ms = activity.start_ms + duration;
    return activity;
}

void PresenceController::tick()
{
    const bool enabled = settings_.get().rich_presence;
    presence_.update(enabled, enabled ? build_activity() : std::nullopt);
    publish_connection(presence_.connected());
}

void PresenceController::sign_out_reset()
{
    presence_.update(false, std::nullopt);
    publish_connection(false);
}

} // namespace slidal
