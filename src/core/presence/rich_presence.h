#pragma once

#include "core/presence/discord_ipc.h"

#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace slidal::presence
{

// Everything Discord needs to render the "Listening to ..." card. Times are
// absolute so that a paused/resumed track keeps a stable clock.
struct Activity {
    std::string details;
    std::string state;
    std::string large_image;
    std::string large_text;
    std::string small_image;
    std::string small_text;
    std::int64_t start_ms{0};
    std::optional<std::int64_t> end_ms;
    std::int64_t instance{0};

    [[nodiscard]] bool operator==(const Activity &other) const
    {
        return details == other.details && state == other.state && large_image == other.large_image &&
               large_text == other.large_text && small_image == other.small_image &&
               small_text == other.small_text && start_ms == other.start_ms && end_ms == other.end_ms;
    }
    [[nodiscard]] bool operator!=(const Activity &other) const { return !(*this == other); }
};

// Serialises the SET_ACTIVITY payload. Exposed for tests.
[[nodiscard]] std::string activity_payload(std::uint64_t nonce, const Activity &activity);

// Minimal Discord IPC client: handshake, SET_ACTIVITY, liveness via PING/PONG and
// automatic reconnection. All calls happen on the owning thread; the class never
// blocks for longer than a local pipe write.
class RichPresenceClient
{
  public:
    struct Config {
        std::string application_id;
        std::string small_image_key;
        std::string small_image_text;
    };

    using StateListener = std::function<void(bool connected)>;

    explicit RichPresenceClient(Config config);
    ~RichPresenceClient();

    RichPresenceClient(const RichPresenceClient &) = delete;
    RichPresenceClient &operator=(const RichPresenceClient &) = delete;

    void set_on_state_changed(StateListener listener);

    // Called from the UI tick: connects when enabled, polls the socket, and pushes
    // the activity when it differs from what Discord was last told.
    void update(bool enabled, const std::optional<Activity> &activity);

    // Clears the card (e.g. when the setting is switched off) and disconnects.
    void shutdown();

    [[nodiscard]] bool connected() const { return connected_; }

  private:
    using Clock = std::chrono::steady_clock;

    void pump();
    void try_connect();
    void send_frame(std::uint32_t opcode, const std::string &json);
    void handle_frame(std::uint32_t opcode, const std::string &payload);
    void apply(const std::optional<Activity> &activity);
    void disconnect();

    Config config_;
    std::unique_ptr<IpcTransport> transport_;
    std::vector<std::uint8_t> incoming_;
    StateListener on_state_changed_;

    bool enabled_{false};
    bool connected_{false};
    Clock::time_point connected_at_{};
    bool ready_{false};
    std::uint64_t nonce_{0};
    Clock::time_point next_attempt_{};
    Clock::time_point last_apply_{};
    Clock::time_point next_ping_{};
    std::optional<Activity> current_;
    std::optional<Activity> announced_;
    std::string pid_text_;
};

} // namespace slidal::presence