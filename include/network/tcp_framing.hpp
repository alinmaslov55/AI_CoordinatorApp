#ifndef NETWORK_TCP_FRAMING_HPP
#define NETWORK_TCP_FRAMING_HPP

#include <asio.hpp>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace ai_coord::net {

inline constexpr std::uint32_t kMaxFrameSize = 1024U * 1024U;

enum class IoError {
    None,
    Timeout,
    ConnectionRefused,
    Eof,
    FrameTooLarge,
    NetworkError
};

std::string to_string(IoError err);

template <typename T>
struct IoResult {
    T value{};
    IoError error{IoError::None};
    std::string message;

    [[nodiscard]]
    bool ok() const noexcept { return error == IoError::None; }

    static IoResult success(T val){
        return IoResult{std::move(val), IoError::None, {}};
    }

    static IoResult failure(IoError err, std::string msg = ""){
        return IoResult{T{}, err, std::move(msg)};
    }
};

template <>
struct IoResult<void> {
    IoError error{IoError::None};
    std::string message;

    [[nodiscard]] bool ok() const noexcept { return error == IoError::None; }

    static IoResult success() {
        return IoResult{IoError::None, {}};
    }

    static IoResult failure(IoError err, std::string msg = {}) {
        return IoResult{err, std::move(msg)};
    }
};

IoResult<void> connect_with_timeout(
    asio::io_context& io,
    asio::ip::tcp::socket& socket,
    std::string_view host,
    std::uint16_t port,
    std::chrono::milliseconds timeout);

IoResult<void> write_length_prefixed(
    asio::io_context& io,
    asio::ip::tcp::socket& socket,
    std::string_view payload,
    std::chrono::milliseconds timeout,
    std::uint32_t max_frame_size = kMaxFrameSize);

IoResult<std::string> read_length_prefixed(
    asio::io_context& io,
    asio::ip::tcp::socket& socket,
    std::chrono::milliseconds timeout,
    std::uint32_t max_frame_size = kMaxFrameSize);

IoResult<void> write_line(
    asio::io_context& io,
    asio::ip::tcp::socket& socket,
    std::string_view line,
    std::chrono::milliseconds timeout);

IoResult<std::string> read_line(
    asio::io_context& io,
    asio::ip::tcp::socket& socket,
    std::string& persistent_buffer,
    std::chrono::milliseconds timeout,
    std::size_t max_line_size = kMaxFrameSize);

} // namespace ai_coord::net

#endif // NETWORK_TCP_FRAMING_HPP