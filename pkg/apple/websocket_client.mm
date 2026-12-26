// Copyright (c) 2026 sunze
// SPDX-License-Identifier: Apache-2.0
#import <Foundation/Foundation.h>

#include "websocket_client.h"

#include <stdexcept>
#include <utility>

namespace livekit::core {

// NSURLSession serializes completion handlers on this socket's own delegate
// queue. A weak capture keeps pending reads from extending the lifetime of the
// client.
struct WebsocketClient::AppleSocket
    : std::enable_shared_from_this<AppleSocket> {
	NSURL *url = nil;
	NSOperationQueue *queue = [NSOperationQueue new];
	NSURLSession *session = nil;
	NSURLSessionWebSocketTask *task = nil;
	std::mutex mutex;
	std::condition_variable drained;
	size_t pending = 0;
	bool stopped = false;
	bool connected = false;
	std::function<void(const WebsocketData &)> receive;
	std::function<void(EventCode, EventReason)> event;

	void Fail(NSError *error) {
		{
			std::lock_guard lock(mutex);
			if (stopped)
				return;
			stopped = true;
		}
		drained.notify_all();
		// NSError may contain the complete URL, including the access token.
		if (event)
			event(EventCode::Disconnected,
			      "WebSocket error " + std::to_string(error.code));
	}

	void Read() {
		auto weak = weak_from_this();
		NSURLSessionWebSocketTask *current;
		{
			std::lock_guard lock(mutex);
			if (stopped)
				return;
			current = task;
		}
		[current receiveMessageWithCompletionHandler:^(
		             NSURLSessionWebSocketMessage *msg, NSError *error) {
		  auto state = weak.lock();
		  if (!state)
			  return;
		  if (error || !msg) {
			  state->Fail(error);
			  return;
		  }
		  bool first;
		  {
			  std::lock_guard lock(state->mutex);
			  if (state->stopped)
				  return;
			  first = !std::exchange(state->connected, true);
		  }
		  const bool binary = msg.type == NSURLSessionWebSocketMessageTypeData;
		  NSData *bytes =
			  binary ? msg.data
			         : [msg.string dataUsingEncoding:NSUTF8StringEncoding];
		  try {
			  if (first && state->event)
				  state->event(EventCode::Connected, {});
			  if (state->receive)
				  state->receive(WebsocketData(bytes.bytes, bytes.length,
					                           binary
					                               ? WebsocketDataType::Binary
					                               : WebsocketDataType::Text));
			  state->Read();
		  } catch (...) {
			  state->Fail(nil);
		  }
		}];
	}
};

WebsocketClient::WebsocketClient(const WebsocketConnectionOptions &,
                                 std::string uri)
    : socket_(std::make_shared<AppleSocket>()) {
	@autoreleasepool {
		const auto parsed = WebsocketUri::parse_and_validate(uri);
		uri.replace(0, uri.find(':'), parsed.is_secure() ? "wss" : "ws");
		socket_->url =
		    [NSURL URLWithString:[NSString stringWithUTF8String:uri.c_str()]];
		if (!socket_->url)
			throw std::invalid_argument("Invalid WebSocket URL");
		socket_->queue.maxConcurrentOperationCount = 1;
	}
}

WebsocketClient::~WebsocketClient() { disconnect(); }

void WebsocketClient::connect() {
	@autoreleasepool {
		auto config = [NSURLSessionConfiguration ephemeralSessionConfiguration];
		config.timeoutIntervalForRequest = 20;
		config.HTTPCookieStorage = nil;
		config.URLCredentialStorage = nil;
		std::lock_guard lock(socket_->mutex);
		if (socket_->task || socket_->stopped)
			throw std::logic_error("WebSocket already used");
		socket_->session =
		    [NSURLSession sessionWithConfiguration:config
		                                  delegate:nil
		                             delegateQueue:socket_->queue];
		socket_->task = [socket_->session webSocketTaskWithURL:socket_->url];
		socket_->task.maximumMessageSize = 16 * 1024 * 1024;
	}
}

void WebsocketClient::service() {
	@autoreleasepool {
		{
			std::lock_guard lock(socket_->mutex);
			if (socket_->stopped || !socket_->task)
				return;
			[socket_->task resume];
		}
		socket_->Read();
	}
}

void WebsocketClient::disconnect() {
	@autoreleasepool {
		auto state = socket_;
		NSURLSession *session;
		{
			std::lock_guard lock(state->mutex);
			state->stopped = true;
			session = state->session;
			state->task = nil;
			state->session = nil;
		}
		state->drained.notify_all();
		[session invalidateAndCancel];
		if ([NSOperationQueue currentQueue] != state->queue)
			[state->queue waitUntilAllOperationsAreFinished];
	}
}

void WebsocketClient::send(WebsocketData message) {
	@autoreleasepool {
		NSData *data = [NSData dataWithBytes:message.data()
		                              length:message.size()];
		NSURLSessionWebSocketMessage *frame;
		if (message.type() == WebsocketDataType::Text) {
			NSString *text =
			    [[NSString alloc] initWithData:data
			                          encoding:NSUTF8StringEncoding];
			if (!text)
				return;
			frame = [[NSURLSessionWebSocketMessage alloc] initWithString:text];
		} else {
			frame = [[NSURLSessionWebSocketMessage alloc] initWithData:data];
		}
		std::lock_guard lock(socket_->mutex);
		if (!socket_->connected || socket_->stopped)
			return;
		++socket_->pending;
		auto weak = socket_->weak_from_this();
		[socket_->task sendMessage:frame
		         completionHandler:^(NSError *error) {
			       if (auto state = weak.lock()) {
				       {
					       std::lock_guard guard(state->mutex);
					       --state->pending;
				       }
				       state->drained.notify_all();
				       if (error)
					       state->Fail(error);
			       }
		         }];
	}
}

bool WebsocketClient::flush(std::chrono::milliseconds timeout) {
	std::unique_lock lock(socket_->mutex);
	socket_->drained.wait_for(lock, timeout, [&] {
		return socket_->pending == 0 || socket_->stopped;
	});
	return socket_->pending == 0 && !socket_->stopped;
}

void WebsocketClient::set_recv_cb(
    const std::function<void(const WebsocketData &)> &cb) {
	socket_->receive = cb;
}
void WebsocketClient::set_event_cb(
    const std::function<void(EventCode, EventReason)> &cb) {
	socket_->event = cb;
}

} // namespace livekit::core
