#ifndef WORKER_NODE_HPP
#define WORKER_NODE_HPP

#include <asio.hpp>

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace ai_coord::worker {

enum class WorkerProtocol {
    OpenAI,
    DelimitedText,
    CompactJson
};

WorkerProtocol parse_protocol(std::string_view value);
std::string to_string(WorkerProtocol value);

struct WorkerNodeOptions {
    std::string host{"127.0.0.1"};
    std::uint16_t port{9001};
    std::string name{"worker_node"};
    WorkerProtocol protocol{WorkerProtocol::OpenAI};
    std::uint32_t latency_ms{150};
    std::uint32_t jitter_ms{30};
    double quality{0.85};
    double fail_rate{0.0};
};

class WorkerNodeServer {
public:
    explicit WorkerNodeServer(WorkerNodeOptions options);
    ~WorkerNodeServer();
    
    WorkerNodeServer(const WorkerNodeServer&) = delete;
    WorkerNodeServer& operator=(const WorkerNodeServer&) = delete;

    void start();
    void stop();

    [[nodiscard]]
    std::uint16_t bound_port() const noexcept { return bound_port_; }
    [[nodiscard]]
    std::uint64_t requests_served() const noexcept {
        return requests_served_.load(std::memory_order_relaxed);
    }
private:
    void start_accept();
    void handle_connection(
        std::shared_ptr<asio::io_context> conn_io,
        std::shared_ptr<asio::ip::tcp::socket> socket
    );
    bool simulate_inference(std::string_view prompt, std::string& out_text, double& out_score);
    void sleep_interruptible(std::uint32_t duration_ms) const;

    WorkerNodeOptions options_;
    asio::io_context accept_io_;
    asio::ip::tcp::acceptor acceptor_;
    std::uint16_t bound_port_{0};

    std::atomic<bool> running_{false};
    std::atomic<std::uint64_t> requests_served_{0};

    std::jthread accept_thread_;
    std::mutex threads_mutex_;
    std::vector<std::jthread> connection_threads_;
};

} // namespace ai_coord::worker

#endif // WORKER_NODE_HPP