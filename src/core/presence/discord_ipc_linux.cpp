#include "core/presence/discord_ipc.h"

#include <fcntl.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace slidal::presence
{

namespace
{

constexpr int k_endpoint_count = 10;

// Discord puts its socket in the first runtime/temp directory that exists, and
// clients may be started with a sandboxed HOME/TMPDIR, so every plausible base is
// tried in the same order the official SDKs use.
std::vector<std::string> base_dirs()
{
    std::vector<std::string> dirs;
    for (const char *name : {"XDG_RUNTIME_DIR", "TMPDIR", "TMP", "TEMP"}) {
        if (const char *value = std::getenv(name); value && *value)
            dirs.emplace_back(value);
    }
    dirs.emplace_back("/tmp");
    return dirs;
}

class SocketTransport final : public IpcTransport
{
  public:
    explicit SocketTransport(int fd) : fd_(fd) {}

    ~SocketTransport() override { close(); }

    bool send(const std::vector<std::uint8_t> &bytes) override
    {
        std::size_t sent = 0;
        while (sent < bytes.size()) {
            const ssize_t written = ::send(fd_, bytes.data() + sent, bytes.size() - sent,
                                           MSG_NOSIGNAL);
            if (written <= 0)
                return false;
            sent += static_cast<std::size_t>(written);
        }
        return true;
    }

    bool receive(std::vector<std::uint8_t> &out) override
    {
        out.clear();
        std::uint8_t chunk[4096];
        for (;;) {
            const ssize_t read = ::recv(fd_, chunk, sizeof(chunk), MSG_DONTWAIT);
            if (read > 0) {
                out.insert(out.end(), chunk, chunk + read);
                continue;
            }
            if (read == 0)
                return false;
            if (errno == EAGAIN || errno == EWOULDBLOCK)
                return true;
            if (errno == EINTR)
                continue;
            return false;
        }
    }

    void close() override
    {
        if (fd_ >= 0) {
            ::close(fd_);
            fd_ = -1;
        }
    }

  private:
    int fd_{-1};
};

} // namespace

std::unique_ptr<IpcTransport> IpcTransport::connect()
{
    for (const auto &base : base_dirs()) {
        for (int index = 0; index < k_endpoint_count; ++index) {
            const std::string path = base + "/discord-ipc-" + std::to_string(index);

            sockaddr_un address{};
            address.sun_family = AF_UNIX;
            if (path.size() >= sizeof(address.sun_path))
                continue;
            std::memcpy(address.sun_path, path.c_str(), path.size() + 1);

            const int fd = ::socket(AF_UNIX, SOCK_STREAM, 0);
            if (fd < 0)
                return nullptr;
            if (::connect(fd, reinterpret_cast<sockaddr *>(&address), sizeof(address)) == 0)
                return std::make_unique<SocketTransport>(fd);
            ::close(fd);
        }
    }
    return nullptr;
}

} // namespace slidal::presence