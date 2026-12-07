#include "core/presence/discord_ipc.h"

#include <windows.h>

#include <algorithm>
#include <cstring>

namespace slidal::presence
{

namespace
{

constexpr int k_endpoint_count = 10;
constexpr const char *k_pipe_prefix = "\\\\.\\pipe\\discord-ipc-";

// Discord exposes one pipe per running client: discord-ipc-0 through -9. The
// first one that opens successfully is the live client.
class PipeTransport final : public IpcTransport
{
  public:
    explicit PipeTransport(HANDLE pipe) : pipe_(pipe) {}

    ~PipeTransport() override { close(); }

    bool send(const std::vector<std::uint8_t> &bytes) override
    {
        std::size_t sent = 0;
        while (sent < bytes.size()) {
            DWORD written = 0;
            if (!WriteFile(pipe_, bytes.data() + sent, static_cast<DWORD>(bytes.size() - sent),
                           &written, nullptr) ||
                written == 0)
                return false;
            sent += written;
        }
        return true;
    }

    bool receive(std::vector<std::uint8_t> &out) override
    {
        out.clear();
        std::uint8_t chunk[4096];
        for (;;) {
            DWORD available = 0;
            if (!PeekNamedPipe(pipe_, nullptr, 0, nullptr, &available, nullptr))
                return false;
            if (available == 0)
                return true;

            DWORD read = 0;
            const DWORD request = std::min<DWORD>(available, static_cast<DWORD>(sizeof(chunk)));
            if (!ReadFile(pipe_, chunk, request, &read, nullptr))
                return false;
            if (read == 0)
                return false;
            out.insert(out.end(), chunk, chunk + read);
        }
    }

    void close() override
    {
        if (pipe_ != INVALID_HANDLE_VALUE) {
            CloseHandle(pipe_);
            pipe_ = INVALID_HANDLE_VALUE;
        }
    }

  private:
    HANDLE pipe_{INVALID_HANDLE_VALUE};
};

} // namespace

std::unique_ptr<IpcTransport> IpcTransport::connect()
{
    for (int index = 0; index < k_endpoint_count; ++index) {
        const std::string path = std::string{k_pipe_prefix} + std::to_string(index);
        HANDLE pipe = CreateFileA(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr,
                                  OPEN_EXISTING, 0, nullptr);
        if (pipe != INVALID_HANDLE_VALUE)
            return std::make_unique<PipeTransport>(pipe);
    }
    return nullptr;
}

} // namespace slidal::presence