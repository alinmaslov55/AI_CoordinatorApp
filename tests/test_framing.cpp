#include <gtest/gtest.h>

#include "core/concepts.hpp"
#include "core/types.hpp"
#include "network/tcp_client.hpp"
#include "network/tcp_framing.hpp"

#include <asio.hpp>

#include <array>
#include <chrono>
#include <future>
#include <string>
#include <thread>

using namespace std::chrono_literals;
using namespace ai_coord::core;
using namespace ai_coord::net;

namespace {

class DummyModel final : public IAIModel {
public:
    explicit DummyModel(const NodeConfig& cfg) : cfg_(cfg) {}

    AIResponse generate(const AIRequest& req) override {
        AIResponse res;
        res.request_id = req.request_id;
        res.status = ResponseStatus::Ok;
        res.model_used = cfg_.name;
        res.output = "dummy";
        return res;
    }

    ModelMetadata metadata() const override {
        return ModelMetadata{cfg_.name, cfg_.adapter_type, cfg_.host, cfg_.priority};
    }

private:
    NodeConfig cfg_;
};

static_assert(AIModelLike<DummyModel>);
static_assert(ConfigurableAIModel<DummyModel>);
static_assert(!AIModelLike<IAIModel>);

TEST(CoreTypesTest, RequestAndResponseJsonRoundTrip) {
    AIRequest req;
    req.request_id = "req-42";
    req.client_id  = "client_1";
    req.strategy   = "broadcast_best";
    req.prompt     = "Explică RAII\npe două linii";
    req.timeout_ms = 1500;

    const nlohmann::json j_req = req;
    const auto decoded_req = j_req.get<AIRequest>();
    EXPECT_EQ(decoded_req.request_id, req.request_id);
    EXPECT_EQ(decoded_req.client_id, req.client_id);
    EXPECT_EQ(decoded_req.strategy, req.strategy);
    EXPECT_EQ(decoded_req.prompt, req.prompt);
    EXPECT_EQ(decoded_req.timeout_ms, req.timeout_ms);

    AIResponse res;
    res.request_id    = "req-42";
    res.status        = ResponseStatus::Ok;
    res.model_used    = "node_accurate";
    res.strategy_used = "broadcast_best";
    res.latency_ms    = 320;
    res.quality_score = 0.94;
    res.output        = "Răspuns generat cu diacritice: șțăîâ";

    const nlohmann::json j_res = res;
    const auto decoded_res = j_res.get<AIResponse>();
    EXPECT_EQ(decoded_res.status, ResponseStatus::Ok);
    EXPECT_EQ(decoded_res.model_used, res.model_used);
    EXPECT_DOUBLE_EQ(decoded_res.quality_score, 0.94);
    EXPECT_EQ(decoded_res.output, res.output);
}

TEST(TcpFramingTest, LengthPrefixedEchoWithUtf8AndNewlines) {
    asio::io_context server_io;
    asio::ip::tcp::acceptor acceptor(
        server_io,
        asio::ip::tcp::endpoint(asio::ip::make_address_v4("127.0.0.1"), 0));
    const auto port = acceptor.local_endpoint().port();

    std::jthread server_thread([&]() {
        asio::ip::tcp::socket peer(server_io);
        acceptor.accept(peer);
        auto in = read_length_prefixed(server_io, peer, 1000ms);
        ASSERT_TRUE(in.ok());
        auto out = write_length_prefixed(server_io, peer, in.value, 1000ms);
        ASSERT_TRUE(out.ok());
    });

    TcpClient client;
    ASSERT_TRUE(client.connect("127.0.0.1", port, 1000ms).ok());

    const std::string payload = "Linia 1: ăîâșț\nLinia 2: {\"key\": \"val\"}";
    ASSERT_TRUE(client.send_frame(payload, 1000ms).ok());

    const auto reply = client.recv_frame(1000ms);
    ASSERT_TRUE(reply.ok());
    EXPECT_EQ(reply.value, payload);
}

TEST(TcpFramingTest, FragmentedTcpStreamIsReassembledCorrectly) {
    asio::io_context server_io;
    asio::ip::tcp::acceptor acceptor(
        server_io,
        asio::ip::tcp::endpoint(asio::ip::make_address_v4("127.0.0.1"), 0));
    const auto port = acceptor.local_endpoint().port();

    const std::string expected = "Fragmented-Payload-1234567890";

    std::jthread server_thread([&]() {
        asio::ip::tcp::socket peer(server_io);
        acceptor.accept(peer);

        const auto len = static_cast<std::uint32_t>(expected.size());
        const std::array<std::uint8_t, 4> hdr{
            static_cast<std::uint8_t>((len >> 24U) & 0xFFU),
            static_cast<std::uint8_t>((len >> 16U) & 0xFFU),
            static_cast<std::uint8_t>((len >> 8U)  & 0xFFU),
            static_cast<std::uint8_t>(len & 0xFFU)
        };

        // Trimite header-ul în 2 bucăți și payload-ul în 3 bucăți
        asio::write(peer, asio::buffer(hdr.data(), 2));
        std::this_thread::sleep_for(10ms);
        asio::write(peer, asio::buffer(hdr.data() + 2, 2));
        std::this_thread::sleep_for(10ms);
        asio::write(peer, asio::buffer(expected.data(), 5));
        std::this_thread::sleep_for(10ms);
        asio::write(peer, asio::buffer(expected.data() + 5, 10));
        std::this_thread::sleep_for(10ms);
        asio::write(peer, asio::buffer(expected.data() + 15, expected.size() - 15));
    });

    TcpClient client;
    ASSERT_TRUE(client.connect("127.0.0.1", port, 1000ms).ok());

    const auto reply = client.recv_frame(1000ms);
    ASSERT_TRUE(reply.ok());
    EXPECT_EQ(reply.value, expected);
}

TEST(TcpFramingTest, RejectsFrameLargerThanLimit) {
    asio::io_context server_io;
    asio::ip::tcp::acceptor acceptor(
        server_io,
        asio::ip::tcp::endpoint(asio::ip::make_address_v4("127.0.0.1"), 0));
    const auto port = acceptor.local_endpoint().port();

    std::jthread server_thread([&]() {
        asio::ip::tcp::socket peer(server_io);
        acceptor.accept(peer);
        // Trimite un header care declară 1024 octeți
        const std::array<std::uint8_t, 4> hdr{0x00, 0x00, 0x04, 0x00};
        asio::write(peer, asio::buffer(hdr));
    });

    TcpClient client;
    ASSERT_TRUE(client.connect("127.0.0.1", port, 1000ms).ok());

    // Limităm citirea la maxim 64 octeți
    const auto reply = client.recv_frame(1000ms, 64U);
    EXPECT_FALSE(reply.ok());
    EXPECT_EQ(reply.error, IoError::FrameTooLarge);
}

TEST(TcpFramingTest, ReadTimeoutTriggersPromptly) {
    asio::io_context server_io;
    asio::ip::tcp::acceptor acceptor(
        server_io,
        asio::ip::tcp::endpoint(asio::ip::make_address_v4("127.0.0.1"), 0));
    const auto port = acceptor.local_endpoint().port();

    std::promise<void> release_server;
    auto release_future = release_server.get_future();

    std::jthread server_thread([&]() {
        asio::ip::tcp::socket peer(server_io);
        acceptor.accept(peer);
        // Nu trimite nimic până când clientul nu termină testul de timeout
        release_future.wait();
    });

    TcpClient client;
    ASSERT_TRUE(client.connect("127.0.0.1", port, 1000ms).ok());

    const auto start = std::chrono::steady_clock::now();
    const auto reply = client.recv_frame(120ms);
    const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - start);

    EXPECT_FALSE(reply.ok());
    EXPECT_EQ(reply.error, IoError::Timeout);
    EXPECT_GE(elapsed.count(), 100);
    EXPECT_LT(elapsed.count(), 1000);

    release_server.set_value();
}

TEST(TcpFramingTest, LineProtocolHandlesMultipleBackToBackLines) {
    asio::io_context server_io;
    asio::ip::tcp::acceptor acceptor(
        server_io,
        asio::ip::tcp::endpoint(asio::ip::make_address_v4("127.0.0.1"), 0));
    const auto port = acceptor.local_endpoint().port();

    std::jthread server_thread([&]() {
        asio::ip::tcp::socket peer(server_io);
        acceptor.accept(peer);
        // Trimite două linii lipite într-un singur pachet TCP
        const std::string coalesced = "OK|score=0.91|text=First\nOK|score=0.95|text=Second\r\n";
        asio::write(peer, asio::buffer(coalesced));
    });

    TcpClient client;
    ASSERT_TRUE(client.connect("127.0.0.1", port, 1000ms).ok());

    const auto line1 = client.recv_line(1000ms);
    const auto line2 = client.recv_line(1000ms);

    ASSERT_TRUE(line1.ok());
    ASSERT_TRUE(line2.ok());
    EXPECT_EQ(line1.value, "OK|score=0.91|text=First");
    EXPECT_EQ(line2.value, "OK|score=0.95|text=Second");
}

} // namespace