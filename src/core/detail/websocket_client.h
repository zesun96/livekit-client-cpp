/**
 *
 * Copyright (c) 2025 sunze
 *
 *Licensed under the Apache License, Version 2.0 (the "License");
 *you may not use this file except in compliance with the License.
 *You may obtain a copy of the License at
 *
 *    http://www.apache.org/licenses/LICENSE-2.0
 *
 *Unless required by applicable law or agreed to in writing, software
 *distributed under the License is distributed on an "AS IS" BASIS,
 *WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 *See the License for the specific language governing permissions and
 *limitations under the License.
 */

#pragma once

#ifndef _LKC_CORE_DETAIL_WEBSOCKET_CLIENT_H_
#define _LKC_CORE_DETAIL_WEBSOCKET_CLIENT_H_

#include "websocket_data.h"
#include "websocket_uri.h"

#ifndef __APPLE__
#include <libwebsockets.h>
#endif

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <queue>
#include <string>
#include <thread>
#include <vector>

namespace livekit {
namespace core {

struct WebsocketConnectionOptions {
	int retry_backoff_random_range_s = 0;
	int retry_backoff_repeat_times = 0;
	int retry_backoff_wait_minimum_s = 1;
	int max_connection_attempts = 0;
	int ping_interval_s = 24;
	std::string ping_payload;
	int pong_timeout_s = 52;
};

class WebsocketClient {
public:
	WebsocketClient(const WebsocketConnectionOptions& connection_options, std::string uri);
	~WebsocketClient();

	void connect();
	void disconnect();
	void send(WebsocketData message);
	bool flush(std::chrono::milliseconds timeout);
	void service();
	void set_recv_cb(const std::function<void(const WebsocketData&)>& cb);
	void set_event_cb(const std::function<void(enum EventCode, EventReason)>& cb);

private:
	friend class SignalClientTest;

#ifdef __APPLE__
	struct AppleSocket;
	std::shared_ptr<AppleSocket> socket_;
#else
	static int callback_wrapper(struct lws* wsi, enum lws_callback_reasons reason, void* user,
	                            void* in, size_t len);

	void run_service_loop();

	int handle_callback(struct lws* wsi, enum lws_callback_reasons reason, void* in, size_t len);

	struct lws_protocols protocols[2] = {
	    {
	        .name = "",
	        .callback = WebsocketClient::callback_wrapper, // make sure to set
	                                                       // lws_protocols.user to `this`
	                                                       //.callback = callback_websocket_1,
	                                                       //.per_session_data_size = 0,
	                                                       //.rx_buffer_size = 4096 * 10,
	        .id = 0,                                       // ignored by lws, i dont use it
	        .user = this                                   // idk where this even comes out
	    },
	    {NULL, NULL, 0, 0} // terminator
	};

	WebsocketConnectionOptions connection_options_;
	std::string uri_;
	size_t reconnect_attempts_ = 0;
	std::optional<std::chrono::time_point<std::chrono::steady_clock>> restart_after_ = std::nullopt;
	std::queue<WebsocketData> msg_tx_queue_;
	std::vector<std::uint8_t> rx_message_buffer_;
	WebsocketDataType rx_message_type_ = WebsocketDataType::Unknown;
	std::atomic<bool> conn_established_ = false;
#if defined(LLLF_LOG_CONTEXT_AWARE) && LWS_MAX_SMP == 1
	lws_log_cx_t log_context_{};
#endif
	struct lws_context* context_ = nullptr;
	struct lws* wsi_ = nullptr;
	std::atomic<bool> stop_ = false;
	mutable std::mutex lock_;
	std::condition_variable tx_condition_;
	bool write_in_progress_ = false;
	std::function<void(const WebsocketData&)> func_recv_cb_ = nullptr;
	std::function<void(enum EventCode, EventReason)> func_event_cb_ = nullptr;
	// websocket sending and receiving thread
	std::thread service_thread_;
	WebsocketUri ws_uri_;
#endif
};

} // namespace core
} // namespace livekit

#endif // _LKC_CORE_DETAIL_WEBSOCKET_CLIENT_H_
