#include "network/tcp_client.hpp"

namespace ai_coord::net {

TcpClient::TcpClient() : socket_(io_){}

TcpClient::~TcpClient() {
    close();
}

IoResult<void> TcpClient::connect(
    std::string_view host,
    std::uint16_t port,
    std::chrono::milliseconds timeout
){
    close();
    line_buffer_.clear();

    return connect_with_timeout(io_, socket_, host, port, timeout);
}

void TcpClient::close() noexcept {
    if(is_open()){
        asio::error_code ec;
        socket_.shutdown(asio::ip::tcp::socket::shutdown_both, ec);
        socket_.close();
    }
}

bool TcpClient::is_open() const noexcept {
    return socket_.is_open();
}

IoResult<void> TcpClient::send_frame(
    std::string_view payload,
    std::chrono::milliseconds timeout,
    std::uint32_t max_frame_size
) {
    return write_length_prefixed(io_, socket_, payload, timeout, max_frame_size);
}

IoResult<std::string> TcpClient::recv_frame(
    std::chrono::milliseconds timeout,
    std::uint32_t max_frame_size
) {
    return read_length_prefixed(io_, socket_, timeout, max_frame_size);
}

IoResult<void> TcpClient::send_line(
    std::string_view line,
    std::chrono::milliseconds timeout
) {
    return write_line(io_, socket_, line, timeout);
}

IoResult<std::string> TcpClient::recv_line(
    std::chrono::milliseconds timeout,
    std::size_t max_line_size
) {
    return read_line(io_, socket_, line_buffer_, timeout, max_line_size);
}

} // namespace ai_coord::net
