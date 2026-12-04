#ifndef NETWORK_TCP_CLIENT_HPP
#define NETWORK_TCP_CLIENT_HPP

#include "network/tcp_framing.hpp"

#include <asio.hpp>

#include <chrono>
#include <cstdint>
#include <string>
#include <string_view>

namespace ai_coord::net {

class TcpClient {
public:
    TcpClient();
    ~TcpClient();

    TcpClient(const TcpClient&) = delete;
    TcpClient& operator=(const TcpClient&) = delete;

    IoResult<void> connect(
        std::string_view host,
        std::uint16_t port,
        std::chrono::milliseconds timeout);

    void close() noexcept;
    [[nodiscard]]
    bool is_open() const noexcept;
    
    IoResult<void> send_frame(
        std::string_view payload,
        std::chrono::milliseconds timeout,
        std::uint32_t max_frame_size = kMaxFrameSize
    );

    IoResult<std::string> recv_frame(
        std::chrono::milliseconds timeout,
        std::uint32_t max_frame_size = kMaxFrameSize
    );

    IoResult<void> send_line(
        std::string_view line,
        std::chrono::milliseconds timeout
    );

    IoResult<std::string> recv_line(
        std::chrono::milliseconds timeout,
        std::size_t max_line_size = kMaxFrameSize
    );

private:
    asio::io_context io_;
    asio::ip::tcp::socket socket_;
    std::string line_buffer_;
};

} // namespace ai_coord::net

#endif // NETWORK_TCP_CLIENT_HPP