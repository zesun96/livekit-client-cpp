/**
 *
 * Copyright (c) 2024 sunze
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

#include "signal_client.h"
#include "livekit_models.pb.h"
#include "livekit_rtc.pb.h"
#include "logging.h"
#include "signal_url.h"
#include "tracing.h"
#include "utils.h"
#include "websocket_uri.h"

#include <chrono>
#include <functional>
#include <iomanip>
#include <limits>
#include <string>
#include <string_view>

namespace {

std::string serialize_sdp_error(webrtc::SdpParseError error) {
	std::stringstream ss;
	ss << std::hex << std::setfill('0');
	ss << std::setw(8) << (uint32_t)error.line.length();
	ss << std::dec << std::setw(1) << error.line;
	ss << std::dec << std::setw(1) << error.description;
	return ss.str();
}

std::unique_ptr<webrtc::SessionDescriptionInterface>
fromProtoSessionDescription(const livekit::SessionDescription& desc) {
	const std::string sdp = desc.sdp();
	if (sdp.empty()) {
		return nullptr;
	}
	webrtc::SdpType type = webrtc::SdpType::kOffer;
	std::string proto_type = desc.type();
	if (proto_type == "offer") {
		type = webrtc::SdpType::kOffer;
	} else if (proto_type == "pranswer") {
		type = webrtc::SdpType::kPrAnswer;
	} else if (proto_type == "answer") {
		type = webrtc::SdpType::kAnswer;
	} else if (proto_type == "rollback") {
		type = webrtc::SdpType::kRollback;
	}

	webrtc::SdpParseError error;
	std::unique_ptr<webrtc::SessionDescriptionInterface> sessionDescription =
	    webrtc::CreateSessionDescription(type, sdp, &error);
	if (sessionDescription == nullptr) {
		throw std::runtime_error(serialize_sdp_error(error));
	}
	return sessionDescription;
}

livekit::SessionDescription
toProtoSessionDescription(std::string mode,
                          std::unique_ptr<webrtc::SessionDescriptionInterface> desc) {
	if (desc == nullptr) {
		throw std::runtime_error("desc is null");
	}
	livekit::SessionDescription proto_desc;
	auto description = desc->description();
	std::string str_desc;
	desc->ToString(&str_desc);
	proto_desc.set_sdp(str_desc);
	proto_desc.set_type(mode);
	return proto_desc;
}
} // namespace

namespace livekit {
namespace core {

SignalClient::SignalClient(std::string url, std::string token, SignalOptions option)
    : url_(url), token_(token), option_(option), state_(SignalConnectionState::DISCONNECTED),
      rtt_(0) {
	std::string request = detail::BuildSignalUrl(url_, token_, option_);
	WebsocketConnectionOptions ws_option;
	wsc_ = std::make_unique<WebsocketClient>(ws_option, request);

	return;
}

SignalClient::~SignalClient() {
	LKC_LOG_DEBUG << "signal client shutdown";
	Close(false);
}

bool SignalClient::init() {

	wsc_->set_recv_cb(std::bind(&SignalClient::onWsMessage, this, std::placeholders::_1));
	wsc_->set_event_cb(
	    std::bind(&SignalClient::onWsEvent, this, std::placeholders::_1, std::placeholders::_2));

	return true;
}

void SignalClient::AddObserver(SignalClientObserver* observer) {
	std::lock_guard<std::mutex> guard(lock_);
	observer_ = observer;
}

void SignalClient::RemoveObserver() {
	std::lock_guard<std::mutex> guard(lock_);
	observer_ = nullptr;
}

livekit::JoinResponse SignalClient::Connect() {
	LKC_TRACE_SPAN(livekit::core::TraceCategory::Signaling, "signal.connect");
	{
		std::lock_guard<std::mutex> guard(lock_);
		if (join_response_resolved_) {
			promise_ = std::promise<livekit::JoinResponse>();
			join_response_resolved_ = false;
		}
		state_ = SignalConnectionState::CONNECTING;
	}

	wsc_->connect();
	wsc_->service();
	std::future<livekit::JoinResponse> future = promise_.get_future();
	try {
		livekit::JoinResponse response = future.get();
		return response;
	} catch (const std::exception& e) {
		LKC_LOG_ERROR << "signal connection failed: " << e.what();
	}
	return livekit::JoinResponse();
}

bool SignalClient::Resume() {
	LKC_TRACE_SPAN(livekit::core::TraceCategory::Signaling, "signal.resume");
	{
		std::lock_guard<std::mutex> guard(lock_);
		if (resume_resolved_) {
			resume_promise_ = std::promise<bool>();
			resume_resolved_ = false;
		}
		state_ = SignalConnectionState::RECONNECTING;
	}

	auto future = resume_promise_.get_future();
	wsc_->connect();
	wsc_->service();
	try {
		return future.get();
	} catch (const std::exception& e) {
		LKC_LOG_ERROR << "signal resume failed: " << e.what();
	}
	return false;
}

void SignalClient::SetPingConfig(int timeout_seconds, int interval_seconds) {
	ping_timeout_duration_ = timeout_seconds;
	ping_interval_duration_ = interval_seconds;
}

livekit::ReconnectResponse SignalClient::ReconnectResponseSnapshot() const {
	std::lock_guard<std::mutex> guard(lock_);
	return reconnect_response_;
}

void SignalClient::Close(bool update_state) {
	LKC_TRACE_SPAN(livekit::core::TraceCategory::Signaling, "signal.close");
	if (update_state) {
		state_ = SignalConnectionState::DISCONNECTING;
	}
	clearPingInterval();
	if (wsc_) {
		wsc_->disconnect();
	}
	if (update_state) {
		state_ = SignalConnectionState::DISCONNECTED;
	}
}

void SignalClient::SimulateDisconnectForTesting() {
	clearPingInterval();
	if (wsc_) {
		wsc_->disconnect();
	}
	handleOnClose("simulated signal disconnect");
}

void SignalClient::SendOffer(std::unique_ptr<webrtc::SessionDescriptionInterface> offer) {
	livekit::SignalRequest request;
	auto* offer_msg = request.mutable_offer();
	auto proto_offer = toProtoSessionDescription("offer", std::move(offer));
	offer_msg->CopyFrom(proto_offer);
	sendRequest(request);
	return;
}

void SignalClient::SendAnswer(std::unique_ptr<webrtc::SessionDescriptionInterface> answer) {
	livekit::SignalRequest request;
	auto* answer_msg = request.mutable_answer();
	auto proto_answer = toProtoSessionDescription("answer", std::move(answer));
	answer_msg->CopyFrom(proto_answer);
	sendRequest(request);
	return;
}

void SignalClient::SendIceCandidate(std::string& candidate, livekit::SignalTarget target) {
	livekit::SignalRequest request;
	auto* trickle_msg = request.mutable_trickle();
	trickle_msg->set_candidateinit(candidate);
	trickle_msg->set_target(target);
	sendRequest(request);
	return;
}

void SignalClient::SendMuteTrack(const std::string& track_sid, bool muted) {
	livekit::SignalRequest request;
	auto* mute_msg = request.mutable_mute();
	mute_msg->set_sid(track_sid);
	mute_msg->set_muted(muted);
	sendRequest(request);
	return;
}

void SignalClient::SendAddTrack(const livekit::AddTrackRequest& request) {
	livekit::SignalRequest req;
	auto* add_track_msg = req.mutable_add_track();
	add_track_msg->CopyFrom(request);
	LKC_LOG_DEBUG << "sending add-track request: source=" << add_track_msg->source()
	              << ", kind=" << add_track_msg->type() << ", cid=" << add_track_msg->cid();
	sendRequest(req);
	return;
}

void SignalClient::SendUpdateLocalMetadata(const std::string& metadata, const std::string& name,
                                           const std::map<std::string, std::string> attributes) {
	const uint32_t request_id = NextRequestId();
	livekit::SignalRequest req;
	auto* update_msg = req.mutable_update_metadata();
	update_msg->set_request_id(request_id);
	update_msg->set_metadata(metadata);
	update_msg->set_name(name);
	for (const auto& attr : attributes) {
		update_msg->mutable_attributes()->insert({attr.first, attr.second});
	}
	sendRequest(req);
	return;
}

void SignalClient::SendUpdateTrackSettings(const livekit::UpdateTrackSettings& seetings) {
	livekit::SignalRequest req;
	auto* update_msg = req.mutable_track_setting();
	update_msg->CopyFrom(seetings);
	sendRequest(req);
	return;
}

void SignalClient::SendUpdateSubscription(const livekit::UpdateSubscription& subscription) {
	livekit::SignalRequest req;
	auto* update_msg = req.mutable_subscription();
	update_msg->CopyFrom(subscription);
	sendRequest(req);
	return;
}

void SignalClient::SendSyncState(const livekit::SyncState& sync) {
	livekit::SignalRequest req;
	auto* update_msg = req.mutable_sync_state();
	update_msg->CopyFrom(sync);
	sendRequest(req);
	return;
}

void SignalClient::SendUpdateVideoLayers(const std::string& track_sid,
                                         const std::vector<livekit::VideoLayer>& layers) {
	livekit::SignalRequest req;
	auto* update_msg = req.mutable_update_layers();
	update_msg->set_track_sid(track_sid);
	for (const auto& layer : layers) {
		update_msg->mutable_layers()->Add()->CopyFrom(layer);
	}
	sendRequest(req);
	return;
}

void SignalClient::SendUpdateSubscriptionPermissions(
    bool all_participants, const std::vector<livekit::TrackPermission>& track_permissions) {
	livekit::SignalRequest req;
	auto* update_msg = req.mutable_subscription_permission();
	update_msg->set_all_participants(all_participants);
	for (const auto& permission : track_permissions) {
		update_msg->mutable_track_permissions()->Add()->CopyFrom(permission);
	}
	sendRequest(req);
	return;
}

void SignalClient::SendSimulateScenario(const livekit::SimulateScenario& scenario) {
	livekit::SignalRequest req;
	auto* update_msg = req.mutable_simulate();
	update_msg->CopyFrom(scenario);
	sendRequest(req);
	return;
}

void SignalClient::SendPing() {
	// livekit::SignalRequest req;
	// req.set_ping(utils::GetCurrentTimeMs());
	// sendRequest(req);

	livekit::SignalRequest ping_req;
	auto* ping_msg = ping_req.mutable_ping_req();
	auto rtt = this->rtt();
	ping_msg->set_rtt(rtt);
	ping_msg->set_timestamp(utils::GetCurrentTimeMs());
	sendRequest(ping_req);
	return;
}

void SignalClient::SendUpdateLocalAudioTrack(
    const std::string& track_sid, const std::vector<livekit::AudioTrackFeature>& features) {
	livekit::SignalRequest req;
	auto* update_msg = req.mutable_update_audio_track();
	update_msg->set_track_sid(track_sid);
	for (const auto& feature : features) {
		update_msg->add_features(feature);
	}
	sendRequest(req);
	return;
}

void SignalClient::SendLeave() {
	livekit::SignalRequest request;
	auto* leave = request.mutable_leave();
	leave->set_reason(livekit::DisconnectReason::CLIENT_INITIATED);
	leave->set_action(livekit::LeaveRequest::DISCONNECT);
	sendRequest(request);
	// Match the official clients' short grace period so the leave frame reaches the server before
	// the WebSocket service thread is stopped.
	wsc_->flush(std::chrono::milliseconds(250));
}

void SignalClient::SendPublishDataTrack(const livekit::PublishDataTrackRequest& request) {
	livekit::SignalRequest signal_request;
	signal_request.mutable_publish_data_track_request()->CopyFrom(request);
	sendRequest(signal_request);
}

void SignalClient::SendUnpublishDataTrack(uint32_t publisher_handle) {
	livekit::SignalRequest signal_request;
	signal_request.mutable_unpublish_data_track_request()->set_pub_handle(publisher_handle);
	sendRequest(signal_request);
}

void SignalClient::SendUpdateDataSubscription(const std::string& track_sid, bool subscribe,
                                              std::optional<uint32_t> target_fps) {
	livekit::SignalRequest signal_request;
	auto* update = signal_request.mutable_update_data_subscription()->add_updates();
	update->set_track_sid(track_sid);
	update->set_subscribe(subscribe);
	if (subscribe && target_fps) {
		update->mutable_options()->set_target_fps(*target_fps);
	}
	sendRequest(signal_request);
}

void SignalClient::SendStoreDataBlob(const livekit::StoreDataBlobRequest& request) {
	livekit::SignalRequest signal_request;
	signal_request.mutable_store_data_blob_request()->CopyFrom(request);
	sendRequest(signal_request);
}

void SignalClient::SendGetDataBlob(const livekit::GetDataBlobRequest& request) {
	livekit::SignalRequest signal_request;
	signal_request.mutable_get_data_blob_request()->CopyFrom(request);
	sendRequest(signal_request);
}

void SignalClient::onWsMessage(const WebsocketData& data) {
	if (data.type() == WebsocketDataType::Binary) {
		LKC_LOG_TRACE << "received WebSocket binary message, bytes=" << data.size();
		handleWsBinaryMessage(data);
	} else {
		const auto text =
		    data.empty()
		        ? std::string_view{}
		        : std::string_view(reinterpret_cast<const char*>(data.data()), data.size());
		LKC_LOG_DEBUG << "received unexpected WebSocket text message, bytes=" << text.size();
	}

	return;
}

void SignalClient::onWsEvent(enum EventCode code, EventReason reason) {
	LKC_LOG_DEBUG << "WebSocket event: code=" << int(code) << ", reason=" << reason;
	if (code == EventCode::Connected) {

	} else if (code == EventCode::Disconnected) {
		this->handleOnClose(reason);
	}
	return;
}

void SignalClient::handleWsBinaryMessage(const WebsocketData& data) {
	std::lock_guard<std::mutex> guard(lock_);
	if (data.size() > static_cast<std::size_t>((std::numeric_limits<int>::max)())) {
		LKC_LOG_ERROR << "WebSocket signal message is too large";
		return;
	}
	livekit::SignalResponse resp{};
	bool ret = resp.ParseFromArray(data.data(), static_cast<int>(data.size()));
	if (ret) {
		LKC_LOG_TRACE << "received signal response, case=" << resp.message_case();
		if (state_ != SignalConnectionState::CONNECTED) {
			bool should_process_message = false;
			switch (resp.message_case()) {
			case livekit::SignalResponse::MessageCase::kJoin:
				state_ = SignalConnectionState::CONNECTED;

				ping_timeout_duration_ = resp.join().ping_timeout();
				ping_interval_duration_ = resp.join().ping_interval();

				if (ping_timeout_duration_ > 0) {
					LKC_LOG_DEBUG << "received ping configuration: timeout="
					              << ping_timeout_duration_
					              << ", interval=" << ping_interval_duration_;
					this->startPingInterval();
				}

				resolveJoinResponse(resp.join());
				break;
			case livekit::SignalResponse::MessageCase::kLeave:
				if (isEstablishingConnection()) {
					if (state_ == SignalConnectionState::RECONNECTING) {
						resolveResume(false);
					} else {
						resolveJoinResponse(livekit::JoinResponse());
					}
					should_process_message = true;
				}
				break;
			default:
				if (state_ == SignalConnectionState::RECONNECTING) {
					state_ = SignalConnectionState::CONNECTED;
					this->startPingInterval();
					if (resp.message_case() == livekit::SignalResponse::MessageCase::kReconnect) {
						reconnect_response_.CopyFrom(resp.reconnect());
						resolveResume(true);
					} else {
						resolveResume(false);
						should_process_message = true;
					}
				} else if (!option_.reconnect) {

					break;
				}
			}
			if (!should_process_message) {
				return;
			}
		}

		this->handleSignalResponse(resp);
	} else {
		LKC_LOG_WARNING << "failed to parse WebSocket signal protobuf, bytes=" << data.size();
	}

	return;
}

bool SignalClient::isEstablishingConnection() {
	return (state_ == SignalConnectionState::CONNECTING ||
	        state_ == SignalConnectionState::RECONNECTING);
}

void SignalClient::handleSignalResponse(livekit::SignalResponse& resp) {
	bool ping_handled = false;
	switch (resp.message_case()) {
	case livekit::SignalResponse::MessageCase::kAnswer: {
		std::unique_ptr<webrtc::SessionDescriptionInterface> sd = nullptr;
		try {
			sd = fromProtoSessionDescription(resp.answer());
		} catch (const std::exception& e) {
			LKC_LOG_ERROR << "failed to parse signal answer: " << e.what();
		}
		if (sd == nullptr) {
			LKC_LOG_ERROR << "failed to parse signal answer";
			return;
		}
		if (observer_) {
			observer_->OnAnswer(std::move(sd));
		}
		break;
	}
	case livekit::SignalResponse::MessageCase::kOffer: {
		std::unique_ptr<webrtc::SessionDescriptionInterface> sd = nullptr;
		try {
			sd = fromProtoSessionDescription(resp.offer());
		} catch (const std::exception& e) {
			LKC_LOG_ERROR << "failed to parse signal offer: " << e.what();
		}
		if (sd == nullptr) {
			LKC_LOG_ERROR << "failed to parse signal offer";
			return;
		}
		if (observer_) {
			observer_->OnOffer(std::move(sd), {resp.offer().mid_to_track_id().begin(),
			                                   resp.offer().mid_to_track_id().end()});
		}
		break;
	}
	case livekit::SignalResponse::MessageCase::kTrickle: {
		std::string candidate = resp.trickle().candidateinit();
		auto target = resp.trickle().target();
		if (observer_) {
			observer_->OnTrickle(candidate, target);
		}
		break;
	}
	case livekit::SignalResponse::MessageCase::kUpdate: {
		if (observer_) {
			std::vector<livekit::ParticipantInfo> vec_participants;
			auto& proto_participants = resp.update().participants();
			for (auto& participant : proto_participants) {
				vec_participants.emplace_back(participant);
			}
			observer_->OnParticipantUpdate(vec_participants);
		}
		break;
	}
	case livekit::SignalResponse::MessageCase::kTrackPublished: {
		if (observer_) {
			auto& track_published = resp.track_published();
			observer_->OnLocalTrackPublished(track_published);
		}
		break;
	}
	case livekit::SignalResponse::MessageCase::kSpeakersChanged: {
		if (observer_) {
			std::vector<livekit::SpeakerInfo> vec_speakers;
			auto& proto_speakers = resp.speakers_changed().speakers();
			for (auto& speaker : proto_speakers) {
				vec_speakers.emplace_back(speaker);
			}
			observer_->OnSpeakersChanged(vec_speakers);
		}
		break;
	}
	case livekit::SignalResponse::MessageCase::kLeave: {
		if (observer_) {
			auto& leave_reauest = resp.leave();
			observer_->OnLeave(leave_reauest);
		}
		break;
	}
	case livekit::SignalResponse::MessageCase::kMute: {
		if (observer_) {
			auto& mute_request = resp.mute();
			observer_->OnRemoteMuteChanged(mute_request.sid(), mute_request.muted());
		}
		break;
	}
	case livekit::SignalResponse::MessageCase::kRoomUpdate: {
		if (observer_) {
			auto& room_update = resp.room_update();
			observer_->OnRoomUpdate(room_update.room());
		}
		break;
	}
	case livekit::SignalResponse::MessageCase::kConnectionQuality: {
		if (observer_) {
			std::vector<livekit::ConnectionQualityInfo> vec_quality_updates;
			auto& proto_updates = resp.connection_quality().updates();
			for (auto& update : proto_updates) {
				vec_quality_updates.emplace_back(update);
			}
			observer_->OnConnectionQuality(vec_quality_updates);
		}
		break;
	}
	case livekit::SignalResponse::MessageCase::kStreamStateUpdate: {
		if (observer_) {
			std::vector<livekit::StreamStateInfo> vec_stream_states;
			auto& proto_stream_states = resp.stream_state_update().stream_states();
			for (auto& stream_state : proto_stream_states) {
				vec_stream_states.emplace_back(stream_state);
			}
			observer_->OnStreamStateUpdate(vec_stream_states);
		}
		break;
	}
	case livekit::SignalResponse::MessageCase::kSubscribedQualityUpdate: {
		if (observer_) {
			auto& proto_subscribed_quality_updates = resp.subscribed_quality_update();
			observer_->OnSubscribedQualityUpdate(proto_subscribed_quality_updates);
		}
		break;
	}
	case livekit::SignalResponse::MessageCase::kSubscriptionPermissionUpdate: {
		if (observer_) {
			auto& proto_subscription_permission_updates = resp.subscription_permission_update();
			observer_->OnSubscriptionPermissionUpdate(proto_subscription_permission_updates);
		}
		break;
	}
	case livekit::SignalResponse::MessageCase::kRefreshToken: {
		const auto& refresh_token = resp.refresh_token();
		if (!refresh_token.empty()) {
			token_ = refresh_token;
			if (observer_) {
				observer_->OnTokenRefresh(token_);
			}
		}
		break;
	}
	case livekit::SignalResponse::MessageCase::kRoomMoved: {
		const auto& moved = resp.room_moved();
		LKC_LOG_DEBUG << "received room move response: has_room=" << moved.has_room()
		              << ", room=" << (moved.has_room() ? moved.room().name() : std::string{})
		              << ", room_sid=" << (moved.has_room() ? moved.room().sid() : std::string{})
		              << ", has_participant=" << moved.has_participant();
		if (!moved.token().empty()) {
			token_ = moved.token();
			if (observer_) {
				observer_->OnTokenRefresh(token_);
			}
		}
		if (observer_) {
			observer_->OnRoomMoved(moved);
		}
		break;
	}
	case livekit::SignalResponse::MessageCase::kTrackUnpublished: {
		if (observer_) {
			auto& track_unpublished = resp.track_unpublished();
			observer_->OnLocalTrackUnpublished(track_unpublished);
		}
		break;
	}
	case livekit::SignalResponse::MessageCase::kSubscriptionResponse: {
		if (observer_) {
			auto& subscription_response = resp.subscription_response();
			observer_->OnSubscriptionError(subscription_response);
		}
		break;
	}
	case livekit::SignalResponse::MessageCase::kPong: {
		this->resetPingTimeout();
		ping_handled = true;
		break;
	}
	case livekit::SignalResponse::MessageCase::kPongResp: {
		auto lastPingTimestamp = resp.pong_resp().last_ping_timestamp();
		int64_t now = utils::GetCurrentTimeMs();
		this->rtt_.store(now - lastPingTimestamp);
		this->resetPingTimeout();
		ping_handled = true;
		break;
	}
	case livekit::SignalResponse::MessageCase::kRequestResponse: {
		if (observer_) {
			auto& request_response = resp.request_response();
			observer_->OnRequestResponse(request_response);
		}
		break;
	}
	case livekit::SignalResponse::MessageCase::kTrackSubscribed: {
		if (observer_) {
			auto& track_sid = resp.track_subscribed().track_sid();
			observer_->OnLocalTrackSubscribed(track_sid);
		}
		break;
	}
	case livekit::SignalResponse::MessageCase::kPublishDataTrackResponse: {
		if (observer_) {
			observer_->OnDataTrackPublished(resp.publish_data_track_response());
		}
		break;
	}
	case livekit::SignalResponse::MessageCase::kUnpublishDataTrackResponse: {
		if (observer_) {
			observer_->OnDataTrackUnpublished(resp.unpublish_data_track_response());
		}
		break;
	}
	case livekit::SignalResponse::MessageCase::kDataTrackSubscriberHandles: {
		if (observer_) {
			observer_->OnDataTrackSubscriberHandles(resp.data_track_subscriber_handles());
		}
		break;
	}
	case livekit::SignalResponse::MessageCase::kStoreDataBlobResponse: {
		if (observer_) {
			observer_->OnDataBlobStored(resp.store_data_blob_response());
		}
		break;
	}
	case livekit::SignalResponse::MessageCase::kGetDataBlobResponse: {
		if (observer_) {
			observer_->OnDataBlobReceived(resp.get_data_blob_response());
		}
		break;
	}
	default: {
		LKC_LOG_WARNING << "unsupported signal response, case=" << resp.message_case();
	}
	}

	if (!ping_handled) {
		this->resetPingTimeout();
	}
}

void SignalClient::handleOnClose(std::string reason) {
	LKC_LOG_WARNING << "WebSocket closed, reason=" << reason;
	SignalClientObserver* observer = nullptr;
	bool notify_observer = false;
	{
		std::lock_guard<std::mutex> guard(lock_);
		const auto previous_state = state_.exchange(SignalConnectionState::DISCONNECTED);
		notify_observer = previous_state != SignalConnectionState::DISCONNECTED;
		if (previous_state == SignalConnectionState::CONNECTING ||
		    previous_state == SignalConnectionState::RECONNECTING) {
			if (previous_state == SignalConnectionState::RECONNECTING) {
				resolveResume(false);
			} else {
				resolveJoinResponse(livekit::JoinResponse());
			}
		}
		observer = observer_;
	}
	clearPingInterval();
	if (notify_observer && observer) {
		observer->OnClose();
	}
	return;
}

void SignalClient::resolveJoinResponse(const livekit::JoinResponse& response) {
	if (join_response_resolved_) {
		return;
	}
	join_response_resolved_ = true;
	promise_.set_value(response);
}

void SignalClient::resolveResume(bool connected) {
	if (resume_resolved_) {
		return;
	}
	resume_resolved_ = true;
	resume_promise_.set_value(connected);
}

void SignalClient::resetPingTimeout() {
	this->clearPingTimeout();
	if (!this->ping_timeout_duration_) {
		LKC_LOG_TRACE << "ping timeout disabled";
		return;
	}

	std::lock_guard<std::mutex> guard(ping_timeout_timer_lock_);
	ping_timeout_timer_count_.fetch_add(1);
	ping_timeout_timer_ = std::make_shared<Timer>();
	ping_timeout_timer_->SetTimeout(
	    [this]() {
		    LKC_LOG_WARNING << "signal ping timed out";
		    this->handleOnClose("ping timeout");
	    },
	    this->ping_timeout_duration_ * 1000);

	return;
}

void SignalClient::clearPingTimeout() {
	std::lock_guard<std::mutex> guard(ping_timeout_timer_lock_);
	if (ping_timeout_timer_) {
		LKC_LOG_TRACE << "clearing ping timeout";
		ping_timeout_timer_count_.fetch_sub(1);
		ping_timeout_timer_->Stop();
		ping_timeout_timer_ = nullptr;
	}
	return;
}

void SignalClient::startPingInterval() {
	this->clearPingInterval();
	this->resetPingTimeout();
	if (!this->ping_interval_duration_) {
		LKC_LOG_TRACE << "ping interval disabled";
		return;
	}

	std::lock_guard<std::mutex> guard(ping_interval_timer_lock_);
	ping_interval_timer_ = std::make_shared<Timer>();
	ping_interval_timer_->SetInterval(
	    [this]() {
		    LKC_LOG_TRACE << "sending signal ping";
		    this->SendPing();
	    },
	    this->ping_interval_duration_ * 1000);

	return;
}

void SignalClient::clearPingInterval() {
	clearPingTimeout();
	std::lock_guard<std::mutex> guard(ping_interval_timer_lock_);
	if (ping_interval_timer_) {
		LKC_LOG_TRACE << "clearing ping interval";
		ping_interval_timer_->Stop();
		ping_interval_timer_ = nullptr;
	}
	return;
}

void SignalClient::sendRequest(livekit::SignalRequest& request, bool from_queue) {
	std::string serialized_request;
	request.SerializeToString(&serialized_request);

	LKC_LOG_TRACE << "sending signal request, case=" << request.message_case()
	              << ", bytes=" << serialized_request.size();
	wsc_->send(WebsocketData(serialized_request.data(), serialized_request.size(),
	                         WebsocketDataType::Binary));
	return;
}

uint32_t SignalClient::NextRequestId() {
	auto request_id = static_cast<uint32_t>(++request_id_);
	if (request_id == 0) {
		request_id = static_cast<uint32_t>(++request_id_);
	}
	return request_id;
}

int64_t SignalClient::rtt() const { return rtt_.load(); }

std::unique_ptr<SignalClient> SignalClient::Create(std::string url, std::string token,
                                                   SignalOptions option) {
	auto signal_client = std::make_unique<SignalClient>(url, token, option);
	if (!signal_client->init()) {
		return nullptr;
	}
	return signal_client;
}

} // namespace core
} // namespace livekit
