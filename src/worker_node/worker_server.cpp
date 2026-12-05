#include "worker_server.hpp"

#include "adapters/text_protocol_codec.hpp"
#include "network/tcp_framing.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <iomanip>
#include <random>
#include <sstream>
#include <stdexcept>

namespace ai_coord::worker {

namespace {

std::mt19937& thread_rng() {
    static std::atomic<std::uint64_t> seed_counter{1};
    thread_local std::mt19937 rng{
        static_cast<std::mt19937::result_type>(
            std::random_device{}() ^
            (seed_counter.fetch_add(1, std::memory_order_relaxed) * 0x9E3779B9U))
    };
    return rng;
}

std::string format_score(double score) {
    std::ostringstream oss;
    oss << std::fixed << std::setprecision(4) << score;
    return oss.str();
}

} // namespace

WorkerProtocol parse_protocol(std::string_view value){
    if(value == "openai")
    return WorkerProtocol::OpenAI;
    if(value == "delimited_text" || value == "text")
    return WorkerProtocol::DelimitedText;
    if (value == "compact" || value == "compact_json")
    return WorkerProtocol::CompactJson;
    throw std::invalid_argument("Unsupported worker protocol: " + std::string(value));
}

std::string to_string(WorkerProtocol proto) {
    switch (proto) {
        case WorkerProtocol::OpenAI:        return "openai";
        case WorkerProtocol::DelimitedText: return "delimited_text";
        case WorkerProtocol::CompactJson:   return "compact_json";
    }
    return "openai";
}

WorkerNodeServer::WorkerNodeServer(WorkerNodeOptions options):
    options_(std::move(options)),
    acceptor_(accept_io_)
{
    options_.quality = std::clamp(options_.quality, 0.0, 1.0);
    options_.fail_rate = std::clamp(options_.fail_rate, 0.0, 1.0);
}

WorkerNodeServer::~WorkerNodeServer(){
    stop();
}

void WorkerNodeServer::start(){
    if(running_.exchange(true)){
        return;
    }

    const auto addr = asio::ip::make_address(options_.host);
    const asio::ip::tcp::endpoint endpoint(addr, options_.port);

    acceptor_.open(endpoint.protocol());
    acceptor_.set_option(asio::ip::tcp::acceptor::reuse_address(true));
    acceptor_.bind(endpoint);
    acceptor_.listen();
    bound_port_ = acceptor_.local_endpoint().port();

    start_accept();
    accept_thread_ = std::jthread([this](){
        accept_io_.run();
    });
}

void WorkerNodeServer::stop(){
    if(!running_.exchange(false)){
        return;
    }

    asio::post(accept_io_, [this](){
        asio::error_code ec;
        acceptor_.close(ec);
    });

    if(accept_thread_.joinable()){
        accept_thread_.join();
    }

    std::vector<std::jthread> to_join;
    {
        std::lock_guard<std::mutex> lock(threads_mutex_);
        to_join.swap(connection_threads_);
    }
}

void WorkerNodeServer::start_accept(){
    auto conn_io = std::make_shared<asio::io_context>();
    auto peer = std::make_shared<asio::ip::tcp::socket>(*conn_io);

    acceptor_.async_accept(*peer, [this, conn_io, peer](const asio::error_code& ec){
        if(!ec && running_.load(std::memory_order_relaxed)){
            std::lock_guard<std::mutex> lock(threads_mutex_);
            connection_threads_.emplace_back([this, conn_io, peer](){
                handle_connection(conn_io, peer);
            });
        }

        if(running_.load(std::memory_order_relaxed) && acceptor_.is_open()){
            start_accept();
        }
    });
}

void WorkerNodeServer::sleep_interruptible(std::uint32_t duration_ms) const {
    using Clock = std::chrono::steady_clock;
    const auto end_time = Clock::now() + std::chrono::milliseconds{duration_ms};

    while (running_.load(std::memory_order_relaxed) && Clock::now() < end_time) {
        const auto rem = std::chrono::duration_cast<std::chrono::milliseconds>(
            end_time - Clock::now());
        const auto step = std::min(rem, std::chrono::milliseconds{20});
        if (step.count() > 0) {
            std::this_thread::sleep_for(step);
        }
    }
}

bool WorkerNodeServer::simulate_inference(
    std::string_view prompt,
    std::string& out_text,
    double& out_score) {

    auto& rng = thread_rng();

    std::uint32_t delay = options_.latency_ms;
    if (options_.jitter_ms > 0U) {
        std::uniform_int_distribution<int> jitter_dist(
            -static_cast<int>(options_.jitter_ms),
            static_cast<int>(options_.jitter_ms));
        const int adjusted = static_cast<int>(options_.latency_ms) + jitter_dist(rng);
        delay = static_cast<std::uint32_t>(std::max(0, adjusted));
    }

    sleep_interruptible(delay);
    if (!running_.load(std::memory_order_relaxed)) {
        return false;
    }

    requests_served_.fetch_add(1, std::memory_order_relaxed);

    if (options_.fail_rate > 0.0) {
        std::uniform_real_distribution<double> fail_dist(0.0, 1.0);
        if (fail_dist(rng) < options_.fail_rate) {
            return false;
        }
    }

    out_score = options_.quality;
    out_text = "[" + options_.name + " | " + to_string(options_.protocol) +
               "] Generated response for: " + std::string(prompt);
    return true;
}

void WorkerNodeServer::handle_connection(
    std::shared_ptr<asio::io_context> conn_io,
    std::shared_ptr<asio::ip::tcp::socket> socket
) {
    using namespace std::chrono_literals;
    constexpr auto kIoTimeout = 1500ms;

    if (options_.protocol == WorkerProtocol::OpenAI) {
        const auto frame = net::read_length_prefixed(*conn_io, *socket, kIoTimeout);
        if (!frame.ok()) {
            return;
        }

        nlohmann::json reply;
        try {
            const auto req = nlohmann::json::parse(frame.value);
            const std::string prompt = req.at("messages").at(0).at("content").get<std::string>();

            std::string generated;
            double score = 0.0;
            if (simulate_inference(prompt, generated, score)) {
                reply = {
                    {"choices", nlohmann::json::array({
                        {{"text", generated}, {"confidence", score}}
                    })}
                };
            } else {
                reply = {{"error", "Simulated model failure on " + options_.name}};
            }
        } catch (const std::exception& ex) {
            reply = {{"error", std::string("Bad OpenAI request: ") + ex.what()}};
        }

        (void)net::write_length_prefixed(*conn_io, *socket, reply.dump(), kIoTimeout);
        return;
    }

    if (options_.protocol == WorkerProtocol::DelimitedText) {
        std::string buffer;
        const auto line = net::read_line(*conn_io, *socket, buffer, kIoTimeout);
        if (!line.ok()) {
            return;
        }

        const auto pos = line.value.find("|prompt=");
        if (pos == std::string::npos) {
            (void)net::write_line(*conn_io, *socket, "ERR|code=400|msg=Missing prompt field", kIoTimeout);
            return;
        }

        const std::string raw_prompt = line.value.substr(pos + 8U);
        const std::string prompt = adapters::text_proto::unescape_field(raw_prompt);

        std::string generated;
        double score = 0.0;
        std::string reply_line;
        if (simulate_inference(prompt, generated, score)) {
            reply_line = "OK|score=" + format_score(score) +
                         "|text=" + adapters::text_proto::escape_field(generated);
        } else {
            reply_line = "ERR|code=503|msg=" +
                         adapters::text_proto::escape_field("Simulated model failure on " + options_.name);
        }

        (void)net::write_line(*conn_io, *socket, reply_line, kIoTimeout);
        return;
    }

    if (options_.protocol == WorkerProtocol::CompactJson) {
        const auto frame = net::read_length_prefixed(*conn_io, *socket, kIoTimeout);
        if (!frame.ok()) {
            return;
        }

        nlohmann::json reply;
        try {
            const auto req = nlohmann::json::parse(frame.value);
            const std::string prompt = req.at("q").get<std::string>();

            std::string generated;
            double score = 0.0;
            if (simulate_inference(prompt, generated, score)) {
                reply = {{"ans", generated}, {"sc", score}, {"ec", 0}};
            } else {
                reply = {{"ec", 503}, {"em", "Simulated model failure on " + options_.name}};
            }
        } catch (const std::exception& ex) {
            reply = {{"ec", 400}, {"em", std::string("Bad compact request: ") + ex.what()}};
        }

        (void)net::write_length_prefixed(*conn_io, *socket, reply.dump(), kIoTimeout);
    }
}

} // namespace ai_coord::worker