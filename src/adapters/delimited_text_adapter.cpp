#include "adapters/delimited_text_adapter.hpp"
#include "adapters/text_protocol_codec.hpp"
#include "network/tcp_client.hpp"

#include <algorithm>
#include <chrono>
#include <sstream>
#include <unordered_map>
#include <vector>

namespace ai_coord::adapters {

namespace {

std::chrono::milliseconds effective_io_timeout(
    const core::NodeConfig& cfg,
    const core::AIRequest& req) {

    const std::uint32_t ms = (req.timeout_ms > 0U)
        ? std::min(cfg.io_timeout_ms, req.timeout_ms)
        : cfg.io_timeout_ms;
    return std::chrono::milliseconds{ms};
}

core::ResponseStatus map_io_error(net::IoError err) {
    return (err == net::IoError::Timeout)
        ? core::ResponseStatus::Timeout
        : core::ResponseStatus::Error;
}

std::vector<std::string> split_pipe(std::string_view line) {
    std::vector<std::string> parts;
    std::size_t start = 0;
    while (start <= line.size()) {
        const auto pos = line.find('|', start);
        if (pos == std::string_view::npos) {
            parts.emplace_back(line.substr(start));
            break;
        }
        parts.emplace_back(line.substr(start, pos - start));
        start = pos + 1U;
    }
    return parts;
}

std::unordered_map<std::string, std::string> parse_kv_fields(
    const std::vector<std::string>& parts,
    std::size_t first_index) {

    std::unordered_map<std::string, std::string> fields;
    for (std::size_t i = first_index; i < parts.size(); ++i) {
        const auto eq = parts[i].find('=');
        if (eq != std::string::npos) {
            fields.emplace(parts[i].substr(0, eq), parts[i].substr(eq + 1U));
        }
    }
    return fields;
}

} // namespace

DelimitedTextAdapter::DelimitedTextAdapter(const core::NodeConfig& config)
    : config_(config) {}

core::ModelMetadata DelimitedTextAdapter::metadata() const {
    return core::ModelMetadata{
        config_.name,
        config_.adapter_type,
        config_.host + ":" + std::to_string(config_.port),
        config_.priority
    };
}

core::AIResponse DelimitedTextAdapter::generate(const core::AIRequest& request) {
    using Clock = std::chrono::steady_clock;
    const auto start = Clock::now();

    core::AIResponse response;
    response.request_id = request.request_id;
    response.model_used = config_.name;

    auto finish = [&](core::ResponseStatus status, std::string err_msg = {}) {
        response.status = status;
        response.error = std::move(err_msg);
        response.latency_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
            Clock::now() - start).count();
        return response;
    };

    const auto io_timeout = effective_io_timeout(config_, request);
    const auto connect_timeout = std::min(
        std::chrono::milliseconds{config_.connect_timeout_ms},
        io_timeout);

    net::TcpClient client;
    if (const auto conn = client.connect(config_.host, config_.port, connect_timeout); !conn.ok()) {
        return finish(map_io_error(conn.error), "Connect failed: " + conn.message);
    }

    const std::string wire_line =
        "GEN|id=" + text_proto::escape_field(request.request_id) +
        "|prompt=" + text_proto::escape_field(request.prompt);

    if (const auto sent = client.send_line(wire_line, io_timeout); !sent.ok()) {
        return finish(map_io_error(sent.error), "Send failed: " + sent.message);
    }

    const auto recv = client.recv_line(io_timeout);
    if (!recv.ok()) {
        return finish(map_io_error(recv.error), "Recv failed: " + recv.message);
    }

    const auto parts = split_pipe(recv.value);
    if (parts.empty()) {
        return finish(core::ResponseStatus::Error, "Empty text protocol response");
    }

    const auto fields = parse_kv_fields(parts, 1U);
    if (parts[0] == "OK") {
        const auto text_it = fields.find("text");
        if (text_it == fields.end()) {
            return finish(core::ResponseStatus::Error, "Missing 'text' field in text response");
        }
        response.output = text_proto::unescape_field(text_it->second);

        if (const auto score_it = fields.find("score"); score_it != fields.end()) {
            try {
                response.quality_score = std::stod(score_it->second);
            } catch (...) {
                response.quality_score = 0.0;
            }
        }
        return finish(core::ResponseStatus::Ok);
    }

    if (parts[0] == "ERR") {
        const auto msg_it = fields.find("msg");
        const std::string msg = (msg_it != fields.end())
            ? text_proto::unescape_field(msg_it->second)
            : "Unknown worker error";
        return finish(core::ResponseStatus::Error, msg);
    }

    return finish(core::ResponseStatus::Error, "Unrecognized text protocol status: " + parts[0]);
}

} // namespace ai_coord::adapters