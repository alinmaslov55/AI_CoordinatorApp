#include "network/tcp_framing.hpp"

#include <array>
#include <utility>

namespace ai_coord::net {

namespace {

using Clock = std::chrono::steady_clock;

std::array<std::uint8_t, 4> encode_be32(std::uint32_t value) noexcept {
    return {
        static_cast<std::uint8_t>((value >> 24U) & 0xFFU),
        static_cast<std::uint8_t>((value >> 16U) & 0xFFU),
        static_cast<std::uint8_t>((value >> 8U) & 0xFFU),
        static_cast<std::uint8_t>(value & 0xFFU)
    };
}

std::uint32_t decode_be32(const std::array<std::uint8_t, 4>& bytes) noexcept {
    return (static_cast<std::uint32_t>(bytes[0]) << 24U) |
           (static_cast<std::uint32_t>(bytes[1]) << 16U) |
           (static_cast<std::uint32_t>(bytes[2]) << 8U)  |
           static_cast<std::uint32_t>(bytes[3]);
}

IoError map_asio_error(const asio::error_code& ec) noexcept {
    if(!ec) {
        return IoError::None;
    }
    if (ec == asio::error::timed_out || ec == asio::error::operation_aborted) {
        return IoError::Timeout;
    }
    if (ec == asio::error::connection_refused) {
        return IoError::ConnectionRefused;
    }
    if (ec == asio::error::eof || ec == asio::error::connection_reset || ec == asio::error::broken_pipe) {
        return IoError::Eof;
    }
    return IoError::NetworkError;
}

template<typename StartAsyncOp>
asio::error_code run_with_timeout(
    asio::io_context& io,
    asio::ip::tcp::socket& socket,
    std::chrono::milliseconds timeout,
    StartAsyncOp&& start_op
){
    if(timeout.count() <= 0){
        return asio::error::timed_out;
    }

    asio::error_code op_ec;
    bool completed{false};

    start_op([&](const asio::error_code& ec){
        op_ec = ec;
        completed = true;
    });

    io.restart();
    io.run_for(timeout);

    if(!completed){
        asio::error_code cancel_ec;
        socket.cancel(cancel_ec);
        io.run();
        if (op_ec == asio::error::operation_aborted) {
            return asio::error::timed_out;
        }
        return op_ec;
    }

    return op_ec;
}

std::chrono::milliseconds remaining_time(Clock::time_point deadline){
    const auto now = Clock::now();
    if(now >= deadline){
        return std::chrono::milliseconds{0};
    }
    return std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now);
}

} // namespace

std::string to_string(IoError err) {
    switch (err) {
        case IoError::None:              return "NONE";
        case IoError::Timeout:           return "TIMEOUT";
        case IoError::ConnectionRefused: return "CONNECTION_REFUSED";
        case IoError::Eof:               return "EOF";
        case IoError::FrameTooLarge:     return "FRAME_TOO_LARGE";
        case IoError::NetworkError:      return "NETWORK_ERROR";
    }
    return "NETWORK_ERROR";
}

IoResult<void> connect_with_timeout(
    asio::io_context& io,
    asio::ip::tcp::socket& socket,
    std::string_view host,
    std::uint16_t port,
    std::chrono::milliseconds timeout)
{
    asio::error_code resolve_ec;
    asio::ip::tcp::resolver resolver(io);
    const auto endpoints = resolver.resolve(std::string(host), std::to_string(port), resolve_ec);
    if (resolve_ec) {
        return IoResult<void>::failure(map_asio_error(resolve_ec), resolve_ec.message());
    }

    const auto ec = run_with_timeout(io, socket, timeout, [&](auto done){
        asio::async_connect(
            socket,
            endpoints,
            [done](const asio::error_code& connect_ec, const asio::ip::tcp::endpoint&){
                done(connect_ec);
            });
    });

    if(ec){
        return IoResult<void>::failure(map_asio_error(ec), ec.message());
    }

    asio::error_code nodelay_ec;
    socket.set_option(asio::ip::tcp::no_delay(true), nodelay_ec);
    return IoResult<void>::success();
}

IoResult<void> write_length_prefixed(
    asio::io_context& io,
    asio::ip::tcp::socket& socket,
    std::string_view payload,
    std::chrono::milliseconds timeout,
    std::uint32_t max_frame_size)
{
    if (payload.size() > static_cast<std::size_t>(max_frame_size)) {
        return IoResult<void>::failure(
            IoError::FrameTooLarge,
            "Outgoing payload exceeds max frame size");
    }

    const auto header = encode_be32(static_cast<std::uint32_t>(payload.size()));
    const std::array<asio::const_buffer, 2> buffers{
        asio::buffer(header),
        asio::buffer(payload.data(), payload.size())
    };

    const auto ec = run_with_timeout(io, socket, timeout, [&](auto done) {
        asio::async_write(
            socket,
            buffers,
            [done](const asio::error_code& write_ec, std::size_t) {
                done(write_ec);
            });
    });

    if (ec) {
        return IoResult<void>::failure(map_asio_error(ec), ec.message());
    }

    return IoResult<void>::success();
}

IoResult<std::string> read_length_prefixed(
    asio::io_context& io,
    asio::ip::tcp::socket& socket,
    std::chrono::milliseconds timeout,
    std::uint32_t max_frame_size) {

    const auto deadline = Clock::now() + timeout;
    std::array<std::uint8_t, 4> header{};

    const auto header_ec = run_with_timeout(io, socket, timeout, [&](auto done) {
        asio::async_read(
            socket,
            asio::buffer(header),
            [done](const asio::error_code& read_ec, std::size_t) {
                done(read_ec);
            });
    });

    if (header_ec) {
        return IoResult<std::string>::failure(map_asio_error(header_ec), header_ec.message());
    }

    const std::uint32_t payload_len = decode_be32(header);
    if (payload_len > max_frame_size) {
        return IoResult<std::string>::failure(
            IoError::FrameTooLarge,
            "Incoming frame length " + std::to_string(payload_len) + " exceeds limit");
    }

    if (payload_len == 0U) {
        return IoResult<std::string>::success(std::string{});
    }

    std::string payload(static_cast<std::size_t>(payload_len), '\0');
    const auto body_ec = run_with_timeout(io, socket, remaining_time(deadline), [&](auto done) {
        asio::async_read(
            socket,
            asio::buffer(payload.data(), payload.size()),
            [done](const asio::error_code& read_ec, std::size_t) {
                done(read_ec);
            });
    });

    if (body_ec) {
        return IoResult<std::string>::failure(map_asio_error(body_ec), body_ec.message());
    }
    return IoResult<std::string>::success(std::move(payload));
}

IoResult<void> write_line(
    asio::io_context& io,
    asio::ip::tcp::socket& socket,
    std::string_view line,
    std::chrono::milliseconds timeout) {

    std::string wire;
    wire.reserve(line.size() + 1U);
    wire.append(line);
    if (wire.empty() || wire.back() != '\n') {
        wire.push_back('\n');
    }

    const auto ec = run_with_timeout(io, socket, timeout, [&](auto done) {
        asio::async_write(
            socket,
            asio::buffer(wire),
            [done](const asio::error_code& write_ec, std::size_t) {
                done(write_ec);
            });
    });

    if (ec) {
        return IoResult<void>::failure(map_asio_error(ec), ec.message());
    }
    return IoResult<void>::success();
}

IoResult<std::string> read_line(
    asio::io_context& io,
    asio::ip::tcp::socket& socket,
    std::string& persistent_buffer,
    std::chrono::milliseconds timeout,
    std::size_t max_line_size) {

    std::size_t bytes_transferred = 0;

    const auto ec = run_with_timeout(io, socket, timeout, [&](auto done) {
        asio::async_read_until(
            socket,
            asio::dynamic_buffer(persistent_buffer, max_line_size),
            '\n',
            [done, &bytes_transferred](const asio::error_code& read_ec, std::size_t n) {
                bytes_transferred = n;
                done(read_ec);
            });
    });

    if (ec == asio::error::not_found) {
        return IoResult<std::string>::failure(
            IoError::FrameTooLarge,
            "Line exceeds max_line_size without newline delimiter");
    }
    if (ec) {
        return IoResult<std::string>::failure(map_asio_error(ec), ec.message());
    }

    std::string line = persistent_buffer.substr(0, bytes_transferred);
    persistent_buffer.erase(0, bytes_transferred);

    if (!line.empty() && line.back() == '\n') {
        line.pop_back();
    }
    if (!line.empty() && line.back() == '\r') {
        line.pop_back();
    }

    return IoResult<std::string>::success(std::move(line));
}

} // namespace ai_coord::net