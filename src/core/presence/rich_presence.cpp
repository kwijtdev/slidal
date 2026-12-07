#include "core/presence/rich_presence.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <utility>

#if defined(_WIN32)
#include <process.h>
#else
#include <unistd.h>
#endif

namespace slidal::presence
{

namespace
{

constexpr std::uint32_t k_op_handshake = 0;
constexpr std::uint32_t k_op_frame = 1;
constexpr std::uint32_t k_op_close = 2;
constexpr std::uint32_t k_op_ping = 3;
constexpr std::uint32_t k_op_pong = 4;

// Discord truncates (and some clients reject) longer strings outright.
constexpr std::size_t k_max_field = 128;
constexpr auto k_retry_delay = std::chrono::seconds(15);
constexpr auto k_ping_interval = std::chrono::seconds(30);
// Longest we wait for Discord's READY before setting the card regardless.
constexpr auto k_ready_grace = std::chrono::milliseconds(1500);
// Text fields must satisfy Discord's 2..128 character validation or the whole
// SET_ACTIVITY is rejected with a 4000 "invalid payload".
constexpr std::size_t k_min_field = 2;
constexpr auto k_activity_throttle = std::chrono::seconds(4);

std::string json_escape(std::string_view text, std::size_t limit = k_max_field)
{
    std::string out;
    out.reserve(text.size() + 8);
    for (char raw : text) {
        if (out.size() >= limit * 2)
            break;
        const auto character = static_cast<unsigned char>(raw);
        switch (character) {
        case '"':
            out += "\\\"";
            break;
        case '\\':
            out += "\\\\";
            break;
        case '\n':
            out += "\\n";
            break;
        case '\r':
            out += "\\r";
            break;
        case '\t':
            out += "\\t";
            break;
        default:
            if (character < 0x20) {
                char escaped[8] = {};
                std::snprintf(escaped, sizeof(escaped), "\\u%04x", character);
                out += escaped;
            } else {
                out += raw;
            }
            break;
        }
    }

    // Truncate on a UTF-8 boundary so Discord never receives half a code point.
    if (out.size() > limit) {
        std::size_t cut = limit;
        while (cut > 0 && (static_cast<unsigned char>(out[cut]) & 0xc0) == 0x80)
            --cut;
        out.resize(cut);
    }
    return out;
}

std::int64_t process_id()
{
#if defined(_WIN32)
    return static_cast<std::int64_t>(_getpid());
#else
    return static_cast<std::int64_t>(getpid());
#endif
}

// Extracts the top-level "event" value with a minimal scan; the IPC payloads we
// care about are flat and this avoids pulling a JSON DOM into the hot path.
std::string field(std::string_view json, std::string_view key)
{
    const std::string needle = "\"" + std::string{key} + "\":";
    std::size_t position = json.find(needle);
    if (position == std::string_view::npos)
        return {};
    position += needle.size();
    while (position < json.size() && (json[position] == ' ' || json[position] == '\t'))
        ++position;
    if (position >= json.size() || json[position] != '"')
        return {};
    ++position;
    std::string out;
    while (position < json.size() && json[position] != '"') {
        if (json[position] == '\\' && position + 1 < json.size()) {
            ++position;
            if (json[position] == 'n' || json[position] == 'r' || json[position] == 't') {
                out += json[position];
                ++position;
                continue;
            }
        }
        out += json[position++];
    }
    return out;
}

} // namespace

std::string activity_payload(std::uint64_t nonce, const Activity &activity)
{
    std::string assets;
    bool has_assets = false;
    const auto usable = [](const std::string &value) {
        return value.size() >= k_min_field;
    };
    const auto add_asset = [&](const char *name, const std::string &value) {
        if (!usable(value))
            return;
        if (has_assets)
            assets += ",";
        assets += "\"" + std::string{name} + "\":\"" + json_escape(value) + "\"";
        has_assets = true;
    };
    add_asset("large_image", activity.large_image);
    add_asset("large_text", activity.large_text);
    add_asset("small_image", activity.small_image);
    add_asset("small_text", activity.small_text);

    std::string timestamps;
    if (activity.start_ms > 0)
        timestamps = "\"start\":" + std::to_string(activity.start_ms);
    if (activity.end_ms && *activity.end_ms > 0) {
        if (!timestamps.empty())
            timestamps += ",";
        timestamps += "\"end\":" + std::to_string(*activity.end_ms);
    }

    std::string body;
    body += "{\"cmd\":\"SET_ACTIVITY\",\"nonce\":\"" + std::to_string(nonce) + "\",\"args\":{";
    body += "\"pid\":" + std::to_string(process_id()) + ",";
    body += "\"activity\":{";
    body += "\"type\":2,";
    if (usable(activity.details))
        body += "\"details\":\"" + json_escape(activity.details) + "\",";
    if (usable(activity.state))
        body += "\"state\":\"" + json_escape(activity.state) + "\",";
    if (!timestamps.empty())
        body += "\"timestamps\":{" + timestamps + "},";
    if (has_assets)
        body += "\"assets\":{" + assets + "},";
    // Must be a JSON boolean: Discord rejects the whole SET_ACTIVITY with
    // "instance must be a boolean" when this is sent as 1/0, which silently
    // killed every update the client ever sent.
    body += "\"instance\":";
    body += activity.instance > 0 ? "true" : "false";
    body += "}}}";
    return body;
}

RichPresenceClient::RichPresenceClient(Config config) : config_(std::move(config)) {}

RichPresenceClient::~RichPresenceClient() = default;

void RichPresenceClient::set_on_state_changed(StateListener listener)
{
    on_state_changed_ = std::move(listener);
}

void RichPresenceClient::try_connect()
{
    if (connected_ || config_.application_id.empty())
        return;

    const auto now = Clock::now();
    if (now < next_attempt_)
        return;

    transport_ = IpcTransport::connect();
    if (!transport_) {
        next_attempt_ = now + k_retry_delay;
        return;
    }

    connected_ = true;
    ready_ = false;
    connected_at_ = now;
    incoming_.clear();
    announced_.reset();

    send_frame(k_op_handshake, "{\"v\":1,\"client_id\":\"" + json_escape(config_.application_id, 64) +
                                   "\"}");
    next_ping_ = now + k_ping_interval;

    if (on_state_changed_)
        on_state_changed_(true);
}

void RichPresenceClient::disconnect()
{
    if (transport_) {
        transport_->close();
        transport_.reset();
    }
    incoming_.clear();
    announced_.reset();
    ready_ = false;

    const bool was_connected = connected_;
    connected_ = false;
    next_attempt_ = Clock::now() + k_retry_delay;
    if (was_connected && on_state_changed_)
        on_state_changed_(false);
}

void RichPresenceClient::send_frame(std::uint32_t opcode, const std::string &json)
{
    if (!transport_)
        return;
    const std::vector<std::uint8_t> frame = encode_frame(opcode, json);

    if (!transport_->send(frame))
        disconnect();
}

void RichPresenceClient::handle_frame(std::uint32_t opcode, const std::string &payload)
{
    switch (opcode) {
    case k_op_ping:
        send_frame(k_op_pong, payload);
        return;
    case k_op_close:
        disconnect();
        return;
    case k_op_frame:
        break;
    default:
        return;
    }

    const std::string event = field(payload, "event");
    if (event == "READY" || event.empty())
        ready_ = true;
}

void RichPresenceClient::pump()
{
    if (!transport_)
        return;

    std::vector<std::uint8_t> chunk;
    if (!transport_->receive(chunk)) {
        disconnect();
        return;
    }
    if (chunk.empty())
        return;

    incoming_.insert(incoming_.end(), chunk.begin(), chunk.end());
    drain_frames(incoming_, [this](std::uint32_t opcode, std::string payload) {
        handle_frame(opcode, payload);
    });
}

void RichPresenceClient::apply(const std::optional<Activity> &activity)
{
    if (!activity) {
        if (connected_ && announced_) {
            send_frame(k_op_frame, "{\"cmd\":\"SET_ACTIVITY\",\"nonce\":\"" +
                                       std::to_string(++nonce_) +
                                       "\",\"args\":{\"pid\":" + std::to_string(process_id()) +
                                       ",\"activity\":null}}");
            announced_.reset();
        }
        return;
    }

    if (announced_ && *announced_ == *activity)
        return;

    send_frame(k_op_frame, activity_payload(++nonce_, *activity));
    announced_ = *activity;
}

void RichPresenceClient::update(bool enabled, const std::optional<Activity> &activity)
{
    if (!enabled) {
        if (enabled_ || connected_)
            shutdown();
        return;
    }
    enabled_ = true;

    if (!connected_)
        try_connect();
    if (!connected_)
        return;

    pump();
    if (!connected_)
        return;

    const auto now = Clock::now();
    if (ready_ && now >= next_ping_) {
        send_frame(k_op_ping, "{\"cmd\":\"PING\",\"nonce\":\"" + std::to_string(++nonce_) + "\"}");
        next_ping_ = now + k_ping_interval;
    }

    // Being connected is enough to set a card. Waiting for READY here used to
    // strand the client for good whenever the READY dispatch was not the first
    // frame off the pipe (Discord does not guarantee that ordering, and the very
    // first read often carries something else), which showed up as a status dot
    // that said "connected" while Discord never received anything.
    if (!ready_ && now - connected_at_ < k_ready_grace)
        return;

    // A paused track still has to stop counting, so only re-push when the card
    // actually changed; the throttle keeps seek spam from flooding the pipe.
    // Only throttle a *changed* card once one has been announced. The first
    // push after launch must never wait on a throttle window that started at
    // epoch (that was a permanent no-op rather than a delay).
    const bool changed = announced_.has_value() && *announced_ != activity;
    if (activity && changed && now - last_apply_ < k_activity_throttle)
        return;

    if (!changed && !(activity.has_value() != announced_.has_value()))
        return;
    last_apply_ = now;
    apply(activity);
}

void RichPresenceClient::shutdown()
{
    if (connected_)
        apply(std::nullopt);
    enabled_ = false;
    disconnect();
}

} // namespace slidal::presence