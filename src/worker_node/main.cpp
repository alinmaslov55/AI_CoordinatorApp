#include "worker_server.hpp"

#include <asio.hpp>

#include <csignal>
#include <iostream>
#include <string>
#include <string_view>

namespace {

void print_usage(const char* prog) {
    std::cerr << "Usage: " << prog
              << " [--host 127.0.0.1] [--port 9001] [--name node_1]"
              << " [--protocol openai|text|compact] [--latency-ms 150]"
              << " [--jitter-ms 30] [--quality 0.85] [--fail-rate 0.0]\n";
}

} // namespace

int main(int argc, char* argv[]){
    ai_coord::worker::WorkerNodeOptions opts;

    try {
        for (int i = 1; i < argc; ++i) {
            const std::string_view arg = argv[i];
            auto next_value = [&](std::string_view flag) -> std::string {
                if (i + 1 >= argc) {
                    throw std::invalid_argument("Missing value for " + std::string(flag));
                }
                return argv[++i];
            };

            if (arg == "--help" || arg == "-h") {
                print_usage(argv[0]);
                return 0;
            } else if (arg == "--host") {
                opts.host = next_value(arg);
            } else if (arg == "--port") {
                opts.port = static_cast<std::uint16_t>(std::stoul(next_value(arg)));
            } else if (arg == "--name") {
                opts.name = next_value(arg);
            } else if (arg == "--protocol") {
                opts.protocol = ai_coord::worker::parse_protocol(next_value(arg));
            } else if (arg == "--latency-ms") {
                opts.latency_ms = static_cast<std::uint32_t>(std::stoul(next_value(arg)));
            } else if (arg == "--jitter-ms") {
                opts.jitter_ms = static_cast<std::uint32_t>(std::stoul(next_value(arg)));
            } else if (arg == "--quality") {
                opts.quality = std::stod(next_value(arg));
            } else if (arg == "--fail-rate") {
                opts.fail_rate = std::stod(next_value(arg));
            } else {
                throw std::invalid_argument("Unknown argument: " + std::string(arg));
            }
        }
    } catch(std::exception& e){
        std::cerr << "Argument error: " << e.what() << "\n";
        print_usage(argv[0]);
        return 1;
    }

    try {
        ai_coord::worker::WorkerNodeServer server(opts);
        server.start();

        std::cout << "[worker_node] '" << opts.name << "' listening on "
                  << opts.host << ":" << server.bound_port()
                  << " protocol=" << ai_coord::worker::to_string(opts.protocol)
                  << " latency=" << opts.latency_ms << "ms"
                  << " quality=" << opts.quality
                  << " fail_rate=" << opts.fail_rate << std::endl;

        asio::io_context signal_io;
        asio::signal_set signals(signal_io, SIGINT, SIGTERM);
        signals.async_wait([&](const asio::error_code&, int sig) {
            std::cout << "\n[worker_node] Received signal " << sig
                      << ", shutting down..." << std::endl;
        });
        signal_io.run();

        server.stop();
        std::cout << "[worker_node] Stopped cleanly. Requests served: "
                  << server.requests_served() << std::endl;
    } catch (const std::exception& ex) {
        std::cerr << "[worker_node] Fatal error: " << ex.what() << "\n";
        return 1;
    }
}