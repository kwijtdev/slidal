#include "core/presence/discord_ipc.h"

#include <algorithm>
#include <cstddef>

namespace slidal::presence
{

// 4-byte little-endian opcode, 4-byte little-endian payload length, then UTF-8 JSON.
std::vector<std::uint8_t> encode_frame(std::uint32_t opcode, const std::string &json)
{
    std::vector<std::uint8_t> frame(8 + json.size());
    for (int index = 0; index < 4; ++index) {
        frame[std::size_t(index)] = static_cast<std::uint8_t>((opcode >> (8 * index)) & 0xff);
        frame[std::size_t(4 + index)] =
            static_cast<std::uint8_t>((json.size() >> (8 * index)) & 0xff);
    }
    std::copy(json.begin(), json.end(), frame.begin() + 8);
    return frame;
}

void drain_frames(std::vector<std::uint8_t> &buffer,
                  const std::function<void(std::uint32_t opcode, std::string payload)> &on_frame)
{
    std::size_t consumed = 0;
    while (buffer.size() - consumed >= 8) {
        const auto *header = buffer.data() + consumed;
        std::uint32_t opcode = 0;
        std::uint32_t length = 0;
        for (int index = 0; index < 4; ++index) {
            opcode |= std::uint32_t(header[index]) << (8 * index);
            length |= std::uint32_t(header[4 + index]) << (8 * index);
        }

        // A truncated or hostile length must not make us wait forever for bytes
        // that will never arrive.
        if (length > (1u << 20)) {
            buffer.clear();
            return;
        }
        if (buffer.size() - consumed - 8 < length)
            break;

        on_frame(opcode, std::string(reinterpret_cast<const char *>(buffer.data() + consumed + 8), length));
        consumed += 8 + length;
    }

    if (consumed > 0)
        buffer.erase(buffer.begin(), buffer.begin() + std::ptrdiff_t(consumed));
}

} // namespace slidal::presence