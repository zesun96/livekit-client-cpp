#include "signal_client.h"

#include <gtest/gtest.h>

#include <chrono>
#include <future>

namespace livekit::core {

class SignalClientTest : public ::testing::Test {
protected:
	static std::future<livekit::JoinResponse> ReceiveJoin(SignalClient& client,
	                                                      const WebsocketData& frame) {
		client.state_ = SignalClient::SignalConnectionState::CONNECTING;
		auto result = client.promise_.get_future();
		client.onWsMessage(frame);
		return result;
	}

#if defined(LLLF_LOG_CONTEXT_AWARE) && LWS_MAX_SMP == 1
	static lws_log_cx_t* LogContextFor(WebsocketClient& client) {
		return lwsl_context_get_cx(client.context_);
	}
#endif
};

TEST_F(SignalClientTest, DecodesBinaryJoinResponseInsideSdk) {
	// SignalResponse { join { room { name: "demo" } } }. Use the actual SDK receive path
	// because a test executable may bind to a different Protobuf runtime than the shared SDK.
	constexpr unsigned char bytes[] = {0x0a, 0x08, 0x0a, 0x06, 0x12, 0x04, 'd', 'e', 'm', 'o'};
	SignalClient client("http://127.0.0.1/rtc", "offline-test", {});
	const WebsocketData frame(bytes, sizeof(bytes), WebsocketDataType::Binary);
	auto result = ReceiveJoin(client, frame);
	ASSERT_EQ(result.wait_for(std::chrono::seconds::zero()), std::future_status::ready);
	auto join = result.get();
	// The const accessors reference Protobuf default-instance data that a Windows DLL
	// does not export. An absent room also fails the nonempty name check.
	EXPECT_EQ(join.mutable_room()->name(), "demo");
}

#if defined(LLLF_LOG_CONTEXT_AWARE) && LWS_MAX_SMP == 1
TEST_F(SignalClientTest, KeepsLogReferenceCountsSeparateAcrossRooms) {
	WebsocketClient first({}, "ws://127.0.0.1/rtc");
	WebsocketClient second({}, "ws://127.0.0.1/rtc");
	ASSERT_NE(LogContextFor(first), nullptr);
	ASSERT_NE(LogContextFor(second), nullptr);
	EXPECT_NE(LogContextFor(first), LogContextFor(second));
}
#endif

} // namespace livekit::core
