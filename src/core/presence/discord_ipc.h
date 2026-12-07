#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace slidal::presence
{

// Blocking, line-free byte stream over a Discord IPC endpoint. Reads are
// non-blocking so the owner can poll them from its own loop; writes block until
// the frame is drained because frames are tiny (a few hundred bytes).
class IpcTransport
{
  public:
    virtual ~IpcTransport() = default;

    // Returns false on a hard error, which the owner treats as "disconnected".
    [[nodiscard]] virtual bool send(const std::vector<std::uint8_t> &bytes) = 0;

    // Reads whatever is available. Returns false only on a terminal error; an
    // empty result with a true return means "nothing pending right now".
    [[nodiscard]] virtual bool receive(std::vector<std::uint8_t> &out) = 0;

    virtual void close() = 0;

    // Tries the well-known endpoints (pipes on Windows, sockets elsewhere) and
    // returns null when the Discord client is not running.
    static std::unique_ptr<IpcTransport> connect();
};

// Builds the 8-byte little-endian header (opcode, payload length) plus payload.
[[nodiscard]] std::vector<std::uint8_t> encode_frame(std::uint32_t opcode, const std::string &json);

// Appends raw bytes to a buffer and pops every complete frame it contains.
void drain_frames(std::vector<std::uint8_t> &buffer,
                  const std::function<void(std::uint32_t opcode, std::string payload)> &on_frame);

} // namespace slidal::presence