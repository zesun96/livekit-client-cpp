#include "livekit/capi/livekit.h"
#include "livekit/core/livekit_client.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace {

lk_rpc_handler_result_t EchoRpc(void*, const lk_rpc_invocation_t* invocation) {
	return {invocation->payload, 0, nullptr, nullptr};
}

void TextStream(void*, lk_room_t*, const lk_text_stream_event_t*) {}
void ByteStream(void*, lk_room_t*, const lk_byte_stream_event_t*) {}

lk_status_t EmptyTokenSource(void* user_data, const lk_token_source_fetch_options_t* options,
                             int force_refresh, lk_token_source_response_t* response) {
	auto* calls = static_cast<int*>(user_data);
	++*calls;
	EXPECT_NE(options, nullptr);
	EXPECT_STREQ(options->room_name, "token-room");
	EXPECT_EQ(force_refresh, 0);
	EXPECT_NE(response, nullptr);
	EXPECT_EQ(response->struct_size, sizeof(*response));
	return LK_STATUS_OK;
}

lk_status_t ThrowingTokenSource(void*, const lk_token_source_fetch_options_t*, int,
                                lk_token_source_response_t*) {
	throw 1;
}

struct CapturedLog {
	size_t struct_size;
	lk_log_level_t level;
	lk_log_source_t source;
	std::string message;
	std::string file;
	int32_t line;
};

struct LogCapture {
	std::mutex mutex;
	std::vector<CapturedLog> records;
};

void CaptureLog(void* user_data, const lk_log_record_t* record) {
	auto* capture = static_cast<LogCapture*>(user_data);
	if (capture == nullptr || record == nullptr) {
		return;
	}
	std::lock_guard<std::mutex> guard(capture->mutex);
	capture->records.push_back({record->struct_size, record->level, record->source,
	                            record->message == nullptr ? "" : record->message,
	                            record->file == nullptr ? "" : record->file, record->line});
}

class CLogCallbackGuard {
public:
	~CLogCallbackGuard() { lk_log_set_callback(nullptr, nullptr); }
};

struct CapturedTrace {
	size_t struct_size;
	lk_trace_phase_t phase;
	lk_trace_category_t category;
	std::string name;
	uint64_t timestamp_us;
	uint64_t thread_id;
	uint64_t correlation_id;
};

struct TraceCapture {
	std::mutex mutex;
	std::vector<CapturedTrace> records;
};

void CaptureTrace(void* user_data, const lk_trace_record_t* record) {
	auto* capture = static_cast<TraceCapture*>(user_data);
	if (capture == nullptr || record == nullptr) {
		return;
	}
	std::lock_guard<std::mutex> guard(capture->mutex);
	capture->records.push_back({record->struct_size, record->phase, record->category,
	                            record->name == nullptr ? "" : record->name, record->timestamp_us,
	                            record->thread_id, record->correlation_id});
}

class CTraceCallbackGuard {
public:
	~CTraceCallbackGuard() {
		lk_trace_stop();
		lk_trace_options_t options;
		lk_trace_options_init(&options);
		lk_trace_set_options(&options);
	}
};

struct AsyncRpcCompletion {
	std::mutex mutex;
	std::condition_variable condition;
	bool called = false;
	int ok = 0;
	uint32_t error_code = 0;
	lk_status_t clone_status = LK_STATUS_OPERATION_FAILED;
	lk_rpc_result_t* cloned_result = nullptr;
};

void RpcCompleted(void* user_data, lk_room_t*, const lk_rpc_result_t* result) {
	auto* completion = static_cast<AsyncRpcCompletion*>(user_data);
	{
		std::lock_guard<std::mutex> guard(completion->mutex);
		completion->called = true;
		completion->ok = lk_rpc_result_ok(result);
		completion->error_code = lk_rpc_result_error_code(result);
		completion->clone_status = lk_rpc_result_clone(result, &completion->cloned_result);
	}
	completion->condition.notify_one();
}

TEST(CApiTest, ExposesVersionAndOptionDefaults) {
	lk_error_info_t error_info;
	lk_error_info_init(&error_info);
	EXPECT_EQ(error_info.struct_size, sizeof(error_info));
	EXPECT_EQ(error_info.domain, LK_ERROR_DOMAIN_NONE);
	EXPECT_EQ(error_info.code, 0);
	EXPECT_EQ(error_info.message_size, 0u);

	const auto required = lk_version(nullptr, 0);
	ASSERT_GT(required, 1u);
	std::vector<char> version(required);
	EXPECT_EQ(lk_version(version.data(), version.size()), required);
	EXPECT_EQ(version.data(), livekit::core::Version());

	std::array<char, 3> truncated{};
	EXPECT_EQ(lk_version(truncated.data(), truncated.size()), required);
	EXPECT_EQ(std::string(truncated.data()), livekit::core::Version().substr(0, 2));

	lk_audio_source_options_t audio;
	lk_audio_source_options_init(&audio);
	EXPECT_EQ(audio.struct_size, sizeof(audio));
	EXPECT_EQ(audio.sample_rate, 48000u);
	EXPECT_EQ(audio.num_channels, 1u);
	EXPECT_EQ(audio.queue_size_ms, 200u);

	lk_track_publish_options_t publish;
	lk_track_publish_options_init(&publish);
	EXPECT_EQ(publish.struct_size, sizeof(publish));
	EXPECT_EQ(publish.dtx, 1);
	EXPECT_EQ(publish.red, 1);
	EXPECT_EQ(publish.simulcast, 1);
	EXPECT_EQ(publish.video_codec, LK_VIDEO_CODEC_VP8);
	ASSERT_NE(publish.scalability_mode, nullptr);
	EXPECT_STREQ(publish.scalability_mode, "L3T3_KEY");
	EXPECT_EQ(publish.backup_video_codec_enabled, 0);
	EXPECT_EQ(publish.backup_video_codec, LK_VIDEO_CODEC_VP8);
	EXPECT_EQ(publish.backup_codec_policy, LK_BACKUP_CODEC_POLICY_PREFER_REGRESSION);
	EXPECT_EQ(publish.video_encoding.struct_size, sizeof(publish.video_encoding));
	EXPECT_EQ(publish.video_encoding.max_bitrate, 0u);
	EXPECT_FLOAT_EQ(publish.video_encoding.max_framerate, 0.0F);
	EXPECT_EQ(publish.backup_video_encoding.struct_size, sizeof(publish.backup_video_encoding));
	EXPECT_EQ(publish.frame_metadata_features.struct_size, sizeof(publish.frame_metadata_features));
	EXPECT_EQ(publish.frame_metadata_features.user_timestamp, 0);
	EXPECT_EQ(publish.frame_metadata_features.frame_id, 0);
	EXPECT_EQ(publish.frame_metadata_features.user_data, 0);
	EXPECT_EQ(publish.preconnect_buffer, 0);
	EXPECT_EQ(publish.has_degradation_preference, 0);
	EXPECT_EQ(publish.degradation_preference, LK_VIDEO_DEGRADATION_PREFERENCE_BALANCED);

	lk_video_encoding_t encoding;
	lk_video_encoding_init(&encoding);
	EXPECT_EQ(encoding.struct_size, sizeof(encoding));
	EXPECT_EQ(encoding.max_bitrate, 0u);
	EXPECT_FLOAT_EQ(encoding.max_framerate, 0.0F);

	lk_e2ee_options_t e2ee;
	lk_e2ee_options_init(&e2ee);
	EXPECT_EQ(e2ee.struct_size, sizeof(e2ee));
	EXPECT_EQ(e2ee.enabled, 1);
	EXPECT_EQ(e2ee.shared_key, nullptr);
	EXPECT_EQ(e2ee.shared_key_size, 0u);
	EXPECT_EQ(e2ee.ratchet_salt, nullptr);
	EXPECT_EQ(e2ee.ratchet_window_size, 16u);
	EXPECT_EQ(e2ee.failure_tolerance, -1);
	EXPECT_EQ(e2ee.key_ring_size, 16u);
	EXPECT_EQ(e2ee.key_derivation, LK_E2EE_KEY_DERIVATION_PBKDF2_SHA256);

	lk_ice_server_t ice_server;
	lk_ice_server_init(&ice_server);
	EXPECT_EQ(ice_server.struct_size, sizeof(ice_server));
	EXPECT_EQ(ice_server.urls, nullptr);
	EXPECT_EQ(ice_server.url_count, 0u);
	EXPECT_EQ(ice_server.username, nullptr);
	EXPECT_EQ(ice_server.password, nullptr);

	lk_room_connect_options_t connect;
	lk_room_connect_options_init(&connect);
	EXPECT_EQ(connect.struct_size, sizeof(connect));
	EXPECT_EQ(connect.auto_subscribe, 1);
	EXPECT_EQ(connect.adaptive_stream, 0);
	EXPECT_EQ(connect.dynacast, 0);
	EXPECT_EQ(connect.join_retries, 3u);
	EXPECT_EQ(connect.reconnect_timeout_ms, 15000u);
	EXPECT_EQ(connect.ice_servers, nullptr);
	EXPECT_EQ(connect.ice_server_count, 0u);
	EXPECT_EQ(connect.continual_gathering_policy, LK_CONTINUAL_GATHERING_POLICY_GATHER_CONTINUALLY);
	EXPECT_EQ(connect.ice_transport_type, LK_ICE_TRANSPORT_TYPE_ALL);
	EXPECT_EQ(connect.reconnect_policy, nullptr);
	EXPECT_EQ(connect.reconnect_policy_user_data, nullptr);
	EXPECT_EQ(connect.e2ee_options, nullptr);

	lk_frame_cryptor_info_t cryptor;
	lk_frame_cryptor_info_init(&cryptor);
	EXPECT_EQ(cryptor.struct_size, sizeof(cryptor));
	EXPECT_EQ(cryptor.kind, LK_TRACK_KIND_UNKNOWN);
	EXPECT_EQ(cryptor.direction, LK_FRAME_CRYPTOR_DIRECTION_SENDER);
	EXPECT_EQ(cryptor.state, LK_FRAME_CRYPTOR_STATE_NEW);

	lk_data_track_schema_id_t schema_id;
	lk_data_track_schema_id_init(&schema_id);
	EXPECT_EQ(schema_id.struct_size, sizeof(schema_id));
	EXPECT_EQ(schema_id.encoding, LK_DATA_TRACK_SCHEMA_ENCODING_UNSPECIFIED);

	lk_data_track_publish_options_t data_track;
	lk_data_track_publish_options_init(&data_track);
	EXPECT_EQ(data_track.struct_size, sizeof(data_track));
	EXPECT_FALSE(data_track.has_frame_encoding);
	EXPECT_FALSE(data_track.has_schema);
	EXPECT_EQ(data_track.schema.struct_size, sizeof(data_track.schema));

	lk_data_track_subscription_options_t data_subscription;
	lk_data_track_subscription_options_init(&data_subscription);
	EXPECT_EQ(data_subscription.struct_size, sizeof(data_subscription));
	EXPECT_EQ(data_subscription.buffer_capacity, 16u);
	EXPECT_EQ(data_subscription.max_partial_frames, 1u);
	lk_media_stream_options_t media_stream;
	lk_media_stream_options_init(&media_stream);
	EXPECT_EQ(media_stream.struct_size, sizeof(media_stream));
	EXPECT_EQ(media_stream.capacity, 16u);

	lk_data_track_snapshot_info_t data_track_info;
	lk_data_track_snapshot_info_init(&data_track_info);
	EXPECT_EQ(data_track_info.struct_size, sizeof(data_track_info));
	EXPECT_FALSE(data_track_info.has_frame_encoding);
	EXPECT_FALSE(data_track_info.has_schema);
	EXPECT_FALSE(data_track_info.is_published);

	lk_file_send_options_t file;
	lk_file_send_options_init(&file);
	EXPECT_EQ(file.struct_size, sizeof(file));
	EXPECT_STREQ(file.topic, "files");
	EXPECT_STREQ(file.mime_type, "application/octet-stream");
	EXPECT_EQ(file.chunk_size, 15000u);
	EXPECT_EQ(file.compress, 0);

	lk_text_send_options_t text;
	lk_text_send_options_init(&text);
	EXPECT_EQ(text.struct_size, sizeof(text));
	EXPECT_EQ(text.chunk_size, 15000u);
	EXPECT_EQ(text.compress, 0);

	lk_byte_send_options_t bytes;
	lk_byte_send_options_init(&bytes);
	EXPECT_EQ(bytes.struct_size, sizeof(bytes));
	EXPECT_STREQ(bytes.mime_type, "application/octet-stream");
	EXPECT_EQ(bytes.chunk_size, 15000u);
	EXPECT_EQ(bytes.compress, 0);

	lk_stream_text_options_t stream_text;
	lk_stream_text_options_init(&stream_text);
	EXPECT_EQ(stream_text.struct_size, sizeof(stream_text));
	EXPECT_EQ(stream_text.chunk_size, 15000u);
	EXPECT_EQ(stream_text.compress, 0);
	EXPECT_EQ(stream_text.on_complete, nullptr);
	EXPECT_EQ(stream_text.completion_user_data, nullptr);

	lk_stream_bytes_options_t stream_bytes;
	lk_stream_bytes_options_init(&stream_bytes);
	EXPECT_EQ(stream_bytes.struct_size, sizeof(stream_bytes));
	EXPECT_STREQ(stream_bytes.mime_type, "application/octet-stream");
	EXPECT_STREQ(stream_bytes.name, "unknown");
	EXPECT_EQ(stream_bytes.chunk_size, 15000u);
	EXPECT_EQ(stream_bytes.compress, 0);
	EXPECT_EQ(stream_bytes.on_complete, nullptr);
	EXPECT_EQ(stream_bytes.completion_user_data, nullptr);

	lk_rpc_perform_options_t rpc;
	lk_rpc_perform_options_init(&rpc);
	EXPECT_EQ(rpc.struct_size, sizeof(rpc));
	EXPECT_EQ(rpc.response_timeout_ms, 15000u);

	lk_camera_capture_options_t camera;
	lk_camera_capture_options_init(&camera);
	EXPECT_EQ(camera.struct_size, sizeof(camera));
	EXPECT_EQ(camera.device_id, nullptr);
	EXPECT_EQ(camera.width, 1280u);
	EXPECT_EQ(camera.height, 720u);
	EXPECT_EQ(camera.frames_per_second, 30u);

	lk_screen_capture_options_t screen;
	lk_screen_capture_options_init(&screen);
	EXPECT_EQ(screen.struct_size, sizeof(screen));
	EXPECT_EQ(screen.source_id, nullptr);
	EXPECT_EQ(screen.frames_per_second, 15u);
	EXPECT_EQ(screen.include_cursor, 1);
	lk_video_frame_input_t video_frame;
	lk_video_frame_input_init(&video_frame);
	EXPECT_EQ(video_frame.struct_size, sizeof(video_frame));
	EXPECT_EQ(video_frame.rotation, LK_VIDEO_ROTATION_0);
	EXPECT_EQ(video_frame.format, LK_VIDEO_BUFFER_I420);
	EXPECT_EQ(video_frame.metadata, nullptr);
	lk_video_frame_metadata_t video_metadata;
	lk_video_frame_metadata_init(&video_metadata);
	EXPECT_EQ(video_metadata.struct_size, sizeof(video_metadata));
	EXPECT_EQ(video_metadata.has_user_timestamp_us, 0);
	EXPECT_EQ(video_metadata.has_frame_id, 0);
	EXPECT_EQ(video_metadata.has_user_data, 0);

	lk_microphone_capture_options_t microphone;
	lk_microphone_capture_options_init(&microphone);
	EXPECT_EQ(microphone.struct_size, sizeof(microphone));
	EXPECT_EQ(microphone.device_id, nullptr);
	EXPECT_EQ(microphone.queue_size_ms, 200u);
	EXPECT_EQ(microphone.echo_cancellation, 1);
	EXPECT_EQ(microphone.auto_gain_control, 1);
	EXPECT_EQ(microphone.noise_suppression, 1);
	lk_system_audio_capture_options_t system_audio;
	lk_system_audio_capture_options_init(&system_audio);
	EXPECT_EQ(system_audio.struct_size, sizeof(system_audio));
	EXPECT_EQ(system_audio.device_id, nullptr);
	EXPECT_EQ(system_audio.queue_size_ms, 200u);
	lk_microphone_processing_stats_t microphone_stats;
	lk_microphone_processing_stats_init(&microphone_stats);
	EXPECT_EQ(microphone_stats.struct_size, sizeof(microphone_stats));
	EXPECT_EQ(microphone_stats.capture_frames_processed, 0u);
	EXPECT_EQ(microphone_stats.render_frames_processed, 0u);
	EXPECT_EQ(microphone_stats.echo_return_loss_available, 0);
	EXPECT_DOUBLE_EQ(microphone_stats.echo_return_loss_db, 0.0);
	EXPECT_EQ(microphone_stats.echo_return_loss_enhancement_available, 0);
	EXPECT_DOUBLE_EQ(microphone_stats.echo_return_loss_enhancement_db, 0.0);
	EXPECT_EQ(microphone_stats.residual_echo_likelihood_available, 0);
	EXPECT_EQ(microphone_stats.residual_echo_likelihood_recent_max_available, 0);
	EXPECT_EQ(microphone_stats.delay_median_available, 0);
	EXPECT_EQ(microphone_stats.delay_standard_deviation_available, 0);
	EXPECT_EQ(microphone_stats.delay_available, 0);
	lk_audio_playback_stats_t playback_stats;
	lk_audio_playback_stats_init(&playback_stats);
	EXPECT_EQ(playback_stats.struct_size, sizeof(playback_stats));
	EXPECT_EQ(playback_stats.queued_frames, 0u);
	EXPECT_EQ(playback_stats.played_frames, 0u);
	EXPECT_EQ(playback_stats.dropped_frames, 0u);
	EXPECT_EQ(playback_stats.underrun_frames, 0u);
	EXPECT_EQ(playback_stats.buffered_duration_ms, 0u);
	EXPECT_EQ(playback_stats.device_latency_ms, 0u);
	EXPECT_EQ(playback_stats.estimated_delay_ms, 0u);

	lk_participant_track_permission_t permission;
	lk_participant_track_permission_init(&permission);
	EXPECT_EQ(permission.struct_size, sizeof(permission));
	EXPECT_EQ(permission.allow_all, 0);

	lk_remote_track_settings_t remote_settings;
	lk_remote_track_settings_init(&remote_settings);
	EXPECT_EQ(remote_settings.struct_size, sizeof(remote_settings));
	EXPECT_EQ(remote_settings.enabled, 1);
	EXPECT_EQ(remote_settings.has_video_quality, 0);

	lk_remote_participant_snapshot_info_t participant_snapshot_info;
	lk_remote_participant_snapshot_info_init(&participant_snapshot_info);
	EXPECT_EQ(participant_snapshot_info.struct_size, sizeof(participant_snapshot_info));
	lk_local_participant_snapshot_info_t local_participant_snapshot_info;
	lk_local_participant_snapshot_info_init(&local_participant_snapshot_info);
	EXPECT_EQ(local_participant_snapshot_info.struct_size, sizeof(local_participant_snapshot_info));
	lk_data_stream_writer_info_t writer_info;
	lk_data_stream_writer_info_init(&writer_info);
	EXPECT_EQ(writer_info.struct_size, sizeof(writer_info));
	EXPECT_EQ(writer_info.kind, LK_DATA_STREAM_WRITER_KIND_TEXT);
	lk_remote_track_publication_snapshot_info_t publication_snapshot_info;
	lk_remote_track_publication_snapshot_info_init(&publication_snapshot_info);
	EXPECT_EQ(publication_snapshot_info.struct_size, sizeof(publication_snapshot_info));
	EXPECT_EQ(publication_snapshot_info.encryption, LK_ENCRYPTION_TYPE_NONE);
	lk_remote_track_snapshot_info_t track_snapshot_info;
	lk_remote_track_snapshot_info_init(&track_snapshot_info);
	EXPECT_EQ(track_snapshot_info.struct_size, sizeof(track_snapshot_info));
	lk_rtc_track_stats_t rtc_stats;
	lk_rtc_track_stats_init(&rtc_stats);
	EXPECT_EQ(rtc_stats.struct_size, sizeof(rtc_stats));
	EXPECT_EQ(rtc_stats.direction, LK_RTC_STATS_DIRECTION_UNKNOWN);
	EXPECT_EQ(rtc_stats.bytes, 0u);
	EXPECT_EQ(rtc_stats.packets, 0u);
	EXPECT_EQ(rtc_stats.has_bitrate_bps, 0);
	EXPECT_EQ(rtc_stats.has_round_trip_time_seconds, 0);
	EXPECT_EQ(rtc_stats.has_jitter_seconds, 0);
	EXPECT_EQ(rtc_stats.has_audio_level, 0);
}

TEST(CApiTest, ReportsStructuredThreadLocalErrors) {
	EXPECT_EQ(lk_room_create(nullptr), LK_STATUS_INVALID_ARGUMENT);
	lk_error_info_t info;
	lk_error_info_init(&info);
	ASSERT_EQ(lk_last_error_info(&info), LK_STATUS_OK);
	EXPECT_EQ(info.domain, LK_ERROR_DOMAIN_STATUS);
	EXPECT_EQ(info.code, LK_STATUS_INVALID_ARGUMENT);
	ASSERT_GT(info.message_size, 1u);
	std::vector<char> message(info.message_size);
	EXPECT_EQ(lk_last_error_message(message.data(), message.size()), info.message_size);
	EXPECT_STREQ(message.data(), "room output is null");
	EXPECT_STREQ(lk_last_error(), message.data());
	std::array<char, 5> truncated{};
	EXPECT_EQ(lk_last_error_message(truncated.data(), truncated.size()), info.message_size);
	EXPECT_STREQ(truncated.data(), "room");

	lk_error_info_t worker_info;
	lk_error_info_init(&worker_info);
	std::string worker_message;
	lk_data_track_error_code_t worker_call_status = LK_DATA_TRACK_ERROR_NONE;
	lk_status_t worker_info_status = LK_STATUS_OPERATION_FAILED;
	std::thread worker([&] {
		worker_call_status =
		    lk_room_update_data_track_subscription_options(nullptr, nullptr, nullptr, nullptr);
		worker_info_status = lk_last_error_info(&worker_info);
		std::vector<char> value(worker_info.message_size);
		if (!value.empty()) {
			lk_last_error_message(value.data(), value.size());
			worker_message = value.data();
		}
	});
	worker.join();
	EXPECT_EQ(worker_call_status, LK_DATA_TRACK_ERROR_INVALID_ARGUMENT);
	EXPECT_EQ(worker_info_status, LK_STATUS_OK);
	EXPECT_EQ(worker_info.domain, LK_ERROR_DOMAIN_DATA_TRACK);
	EXPECT_EQ(worker_info.code, LK_DATA_TRACK_ERROR_INVALID_ARGUMENT);
	EXPECT_FALSE(worker_message.empty());

	lk_error_info_init(&info);
	ASSERT_EQ(lk_last_error_info(&info), LK_STATUS_OK);
	EXPECT_EQ(info.domain, LK_ERROR_DOMAIN_STATUS);
	EXPECT_EQ(info.code, LK_STATUS_INVALID_ARGUMENT);
	EXPECT_STREQ(lk_last_error(), "room output is null");

	EXPECT_GT(lk_version(nullptr, 0), 1u);
	lk_error_info_init(&info);
	ASSERT_EQ(lk_last_error_info(&info), LK_STATUS_OK);
	EXPECT_EQ(info.domain, LK_ERROR_DOMAIN_NONE);
	EXPECT_EQ(info.code, 0);
	EXPECT_EQ(info.message_size, 1u);
	EXPECT_STREQ(lk_last_error(), "");
}

TEST(CApiTest, ConfiguresAndReceivesProcessWideLogs) {
	lk_log_options_t defaults;
	lk_log_options_init(&defaults);
	EXPECT_EQ(defaults.struct_size, sizeof(defaults));
	EXPECT_EQ(defaults.livekit_level, LK_LOG_LEVEL_INFO);
	EXPECT_EQ(defaults.webrtc_level, LK_LOG_LEVEL_WARNING);
	EXPECT_EQ(defaults.websocket_level, LK_LOG_LEVEL_WARNING);
	lk_trace_options_t trace_options;
	lk_trace_options_init(&trace_options);
	EXPECT_EQ(trace_options.struct_size, sizeof(trace_options));
	EXPECT_EQ(trace_options.enabled, 0);
	EXPECT_EQ(trace_options.category_mask, static_cast<uint64_t>(LK_TRACE_CATEGORY_ALL));
	EXPECT_EQ(lk_log_get_options(nullptr), LK_STATUS_INVALID_ARGUMENT);

	lk_log_options_t invalid = defaults;
	invalid.struct_size = 0;
	EXPECT_EQ(lk_log_set_options(&invalid), LK_STATUS_INVALID_ARGUMENT);
	invalid = defaults;
	invalid.livekit_level = static_cast<lk_log_level_t>(100);
	EXPECT_EQ(lk_log_set_options(&invalid), LK_STATUS_INVALID_ARGUMENT);

	lk_log_options_t configured = defaults;
	configured.livekit_level = LK_LOG_LEVEL_TRACE;
	configured.webrtc_level = LK_LOG_LEVEL_ERROR;
	configured.websocket_level = LK_LOG_LEVEL_OFF;
	ASSERT_EQ(lk_log_set_options(&configured), LK_STATUS_OK) << lk_last_error();
	lk_log_options_t result;
	lk_log_options_init(&result);
	ASSERT_EQ(lk_log_get_options(&result), LK_STATUS_OK) << lk_last_error();
	EXPECT_EQ(result.livekit_level, configured.livekit_level);
	EXPECT_EQ(result.webrtc_level, configured.webrtc_level);
	EXPECT_EQ(result.websocket_level, configured.websocket_level);

	LogCapture capture;
	CLogCallbackGuard callback_guard;
	ASSERT_EQ(lk_log_set_callback(CaptureLog, &capture), LK_STATUS_OK) << lk_last_error();
	ASSERT_EQ(lk_init(), LK_STATUS_OK) << lk_last_error();
	EXPECT_EQ(lk_shutdown(), LK_STATUS_OK) << lk_last_error();

	size_t record_count = 0;
	{
		std::lock_guard<std::mutex> guard(capture.mutex);
		record_count = capture.records.size();
		ASSERT_GE(record_count, 2u);
		EXPECT_TRUE(
		    std::all_of(capture.records.begin(), capture.records.end(), [](const auto& log) {
			    return log.struct_size == sizeof(lk_log_record_t);
		    }));
		EXPECT_TRUE(
		    std::any_of(capture.records.begin(), capture.records.end(), [](const auto& log) {
			    return log.source == LK_LOG_SOURCE_LIVEKIT &&
			           log.message.find("initialized") != std::string::npos;
		    }));
		EXPECT_TRUE(
		    std::any_of(capture.records.begin(), capture.records.end(), [](const auto& log) {
			    return log.source == LK_LOG_SOURCE_LIVEKIT &&
			           log.message.find("shutdown complete") != std::string::npos;
		    }));
	}

	ASSERT_EQ(lk_log_set_callback(nullptr, nullptr), LK_STATUS_OK) << lk_last_error();
	ASSERT_EQ(lk_init(), LK_STATUS_OK) << lk_last_error();
	EXPECT_EQ(lk_shutdown(), LK_STATUS_OK) << lk_last_error();
	{
		std::lock_guard<std::mutex> guard(capture.mutex);
		EXPECT_EQ(capture.records.size(), record_count);
	}

	lk_log_options_init(&defaults);
	EXPECT_EQ(lk_log_set_options(&defaults), LK_STATUS_OK) << lk_last_error();
}

TEST(CApiTest, ConfiguresAndReceivesProcessWideTraces) {
	CTraceCallbackGuard restore;
	lk_trace_options_t defaults;
	lk_trace_options_init(&defaults);
	EXPECT_EQ(lk_trace_get_options(nullptr), LK_STATUS_INVALID_ARGUMENT);
	lk_trace_options_t invalid = defaults;
	invalid.struct_size = 0;
	EXPECT_EQ(lk_trace_set_options(&invalid), LK_STATUS_INVALID_ARGUMENT);
	invalid = defaults;
	invalid.category_mask = 1ULL << 63;
	EXPECT_EQ(lk_trace_set_options(&invalid), LK_STATUS_INVALID_ARGUMENT);

	TraceCapture capture;
	ASSERT_EQ(lk_trace_set_callback(CaptureTrace, &capture), LK_STATUS_OK) << lk_last_error();
	lk_trace_options_t configured;
	lk_trace_options_init(&configured);
	configured.enabled = 1;
	configured.category_mask = LK_TRACE_CATEGORY_LIFECYCLE;
	ASSERT_EQ(lk_trace_set_options(&configured), LK_STATUS_OK) << lk_last_error();
	lk_trace_options_t readback;
	lk_trace_options_init(&readback);
	ASSERT_EQ(lk_trace_get_options(&readback), LK_STATUS_OK) << lk_last_error();
	EXPECT_EQ(readback.enabled, 1);
	EXPECT_EQ(readback.category_mask, static_cast<uint64_t>(LK_TRACE_CATEGORY_LIFECYCLE));

	ASSERT_EQ(lk_init(), LK_STATUS_OK) << lk_last_error();
	EXPECT_EQ(lk_shutdown(), LK_STATUS_OK) << lk_last_error();
	{
		std::lock_guard<std::mutex> guard(capture.mutex);
		ASSERT_GE(capture.records.size(), 4u);
		EXPECT_TRUE(
		    std::all_of(capture.records.begin(), capture.records.end(), [](const auto& trace) {
			    return trace.struct_size == sizeof(lk_trace_record_t) &&
			           trace.category == LK_TRACE_CATEGORY_LIFECYCLE && trace.thread_id != 0;
		    }));
		EXPECT_TRUE(
		    std::any_of(capture.records.begin(), capture.records.end(), [](const auto& trace) {
			    return trace.phase == LK_TRACE_PHASE_DURATION_BEGIN && trace.name == "runtime.init";
		    }));
		EXPECT_TRUE(
		    std::any_of(capture.records.begin(), capture.records.end(), [](const auto& trace) {
			    return trace.phase == LK_TRACE_PHASE_DURATION_END &&
			           trace.name == "runtime.shutdown";
		    }));
	}

	EXPECT_EQ(lk_trace_start_json_file(nullptr), LK_STATUS_INVALID_ARGUMENT);
	EXPECT_EQ(lk_trace_stop(), LK_STATUS_OK);
}

TEST(CApiTest, OwnsMediaDeviceSnapshotAndValidatesIndexes) {
	lk_media_device_list_t* devices = nullptr;
	ASSERT_EQ(lk_media_device_list_create(&devices), LK_STATUS_OK);
	ASSERT_NE(devices, nullptr);
	const auto count = lk_media_device_list_count(devices);
	for (size_t index = 0; index < count; ++index) {
		lk_media_device_info_t info{};
		info.struct_size = sizeof(info);
		EXPECT_EQ(lk_media_device_list_info(devices, index, &info), LK_STATUS_OK);
		EXPECT_GE(info.kind, LK_MEDIA_DEVICE_KIND_AUDIO_INPUT);
		EXPECT_LE(info.kind, LK_MEDIA_DEVICE_KIND_VIDEO_INPUT);

		const auto id_size = lk_media_device_list_id(devices, index, nullptr, 0);
		const auto label_size = lk_media_device_list_label(devices, index, nullptr, 0);
		ASSERT_GT(id_size, 1u);
		ASSERT_GT(label_size, 1u);
		std::vector<char> id(id_size);
		std::vector<char> label(label_size);
		EXPECT_EQ(lk_media_device_list_id(devices, index, id.data(), id.size()), id_size);
		EXPECT_EQ(lk_media_device_list_label(devices, index, label.data(), label.size()),
		          label_size);
	}

	lk_media_device_info_t invalid_info{};
	invalid_info.struct_size = sizeof(invalid_info);
	EXPECT_EQ(lk_media_device_list_info(devices, count, &invalid_info), LK_STATUS_INVALID_ARGUMENT);
	EXPECT_NE(std::strlen(lk_last_error()), 0u);
	lk_media_device_list_destroy(devices);
	EXPECT_EQ(lk_media_device_list_create(nullptr), LK_STATUS_INVALID_ARGUMENT);
}

TEST(CApiTest, OwnsScreenSourceSnapshotAndValidatesIndexes) {
	lk_screen_source_list_t* sources = nullptr;
	ASSERT_EQ(lk_screen_source_list_create(&sources), LK_STATUS_OK);
	ASSERT_NE(sources, nullptr);
	const auto count = lk_screen_source_list_count(sources);
	for (size_t index = 0; index < count; ++index) {
		lk_screen_source_info_t info{};
		info.struct_size = sizeof(info);
		EXPECT_EQ(lk_screen_source_list_info(sources, index, &info), LK_STATUS_OK);
		EXPECT_GE(info.kind, LK_SCREEN_SOURCE_KIND_MONITOR);
		EXPECT_LE(info.kind, LK_SCREEN_SOURCE_KIND_WINDOW);

		const auto id_size = lk_screen_source_list_id(sources, index, nullptr, 0);
		const auto label_size = lk_screen_source_list_label(sources, index, nullptr, 0);
		ASSERT_GT(id_size, 1U);
		ASSERT_GT(label_size, 1U);
		std::vector<char> id(id_size);
		std::vector<char> label(label_size);
		EXPECT_EQ(lk_screen_source_list_id(sources, index, id.data(), id.size()), id_size);
		if (std::string(id.data()) == "portal:desktop") {
			EXPECT_EQ(info.width, 0U);
			EXPECT_EQ(info.height, 0U);
		} else {
			EXPECT_GT(info.width, 0U);
			EXPECT_GT(info.height, 0U);
		}
		EXPECT_EQ(lk_screen_source_list_label(sources, index, label.data(), label.size()),
		          label_size);
	}

	lk_screen_source_info_t invalid_info{};
	invalid_info.struct_size = sizeof(invalid_info);
	EXPECT_EQ(lk_screen_source_list_info(sources, count, &invalid_info),
	          LK_STATUS_INVALID_ARGUMENT);
	lk_screen_source_list_destroy(sources);
	EXPECT_EQ(lk_screen_source_list_create(nullptr), LK_STATUS_INVALID_ARGUMENT);
}

TEST(CApiTest, RejectsCameraOperationsForExternalVideoSource) {
	lk_video_source_t* source = nullptr;
	ASSERT_EQ(lk_video_source_create(nullptr, &source), LK_STATUS_OK);
	ASSERT_NE(source, nullptr);
	uint32_t width = 1;
	uint32_t height = 1;
	EXPECT_EQ(lk_video_source_dimensions(source, &width, &height), LK_STATUS_OK);
	EXPECT_EQ(width, 0u);
	EXPECT_EQ(height, 0u);
	EXPECT_EQ(lk_video_source_camera_start(source), LK_STATUS_INVALID_ARGUMENT);
	EXPECT_EQ(lk_video_source_camera_stop(source), LK_STATUS_INVALID_ARGUMENT);
	EXPECT_EQ(lk_video_source_camera_is_capturing(source), 0);
	EXPECT_EQ(lk_video_source_camera_device_id(source, nullptr, 0), 0u);
	EXPECT_EQ(lk_video_source_camera_switch_device(source, "missing"), LK_STATUS_INVALID_ARGUMENT);
	EXPECT_EQ(lk_video_source_screen_start(source), LK_STATUS_INVALID_ARGUMENT);
	EXPECT_EQ(lk_video_source_screen_stop(source), LK_STATUS_INVALID_ARGUMENT);
	EXPECT_EQ(lk_video_source_screen_is_capturing(source), 0);
	EXPECT_EQ(lk_video_source_screen_source_id(source, nullptr, 0), 0U);
	EXPECT_EQ(lk_video_source_screen_switch_source(source, "missing"), LK_STATUS_INVALID_ARGUMENT);
	EXPECT_EQ(lk_video_source_destroy(source), LK_STATUS_OK);

	lk_camera_capture_options_t options;
	lk_camera_capture_options_init(&options);
	options.width = 0;
	EXPECT_EQ(lk_video_source_create_camera(&options, &source), LK_STATUS_INVALID_ARGUMENT);

	lk_screen_capture_options_t screen_options;
	lk_screen_capture_options_init(&screen_options);
	EXPECT_EQ(lk_video_source_create_screen(&screen_options, &source), LK_STATUS_INVALID_ARGUMENT);
	screen_options.source_id = "monitor:missing";
	EXPECT_EQ(lk_video_source_create_screen(&screen_options, &source), LK_STATUS_OPERATION_FAILED);
}

TEST(CApiTest, RejectsMicrophoneOperationsForExternalAudioSource) {
	lk_audio_source_t* source = nullptr;
	ASSERT_EQ(lk_audio_source_create(nullptr, &source), LK_STATUS_OK);
	ASSERT_NE(source, nullptr);
	EXPECT_EQ(lk_audio_source_microphone_start(source), LK_STATUS_INVALID_ARGUMENT);
	EXPECT_EQ(lk_audio_source_microphone_stop(source), LK_STATUS_INVALID_ARGUMENT);
	EXPECT_EQ(lk_audio_source_microphone_is_capturing(source), 0);
	EXPECT_EQ(lk_audio_source_microphone_device_id(source, nullptr, 0), 0u);
	EXPECT_EQ(lk_audio_source_microphone_switch_device(source, "missing"),
	          LK_STATUS_INVALID_ARGUMENT);
	EXPECT_EQ(lk_audio_source_microphone_set_muted(source, 1), LK_STATUS_INVALID_ARGUMENT);
	EXPECT_EQ(lk_audio_source_microphone_is_muted(source), 0);
	EXPECT_EQ(lk_audio_source_microphone_set_volume(source, 0.5F), LK_STATUS_INVALID_ARGUMENT);
	EXPECT_FLOAT_EQ(lk_audio_source_microphone_volume(source), 0.0F);
	lk_audio_source_options_t processing_options;
	lk_audio_source_options_init(&processing_options);
	EXPECT_EQ(lk_audio_source_microphone_set_processing_options(source, &processing_options),
	          LK_STATUS_INVALID_ARGUMENT);
	EXPECT_EQ(lk_audio_source_microphone_processing_options(source, &processing_options),
	          LK_STATUS_INVALID_ARGUMENT);
	EXPECT_EQ(lk_audio_source_system_audio_start(source), LK_STATUS_INVALID_ARGUMENT);
	EXPECT_EQ(lk_audio_source_system_audio_stop(source), LK_STATUS_INVALID_ARGUMENT);
	EXPECT_FALSE(lk_audio_source_system_audio_is_capturing(source));
	EXPECT_EQ(lk_audio_source_system_audio_device_id(source, nullptr, 0), 0u);
	EXPECT_EQ(lk_audio_source_system_audio_switch_device(source, "missing"),
	          LK_STATUS_INVALID_ARGUMENT);
	lk_microphone_processing_stats_t stats;
	lk_microphone_processing_stats_init(&stats);
	EXPECT_EQ(lk_audio_source_microphone_processing_stats(source, &stats),
	          LK_STATUS_INVALID_ARGUMENT);
	EXPECT_EQ(lk_audio_source_microphone_processing_stats(nullptr, &stats),
	          LK_STATUS_INVALID_ARGUMENT);
	EXPECT_EQ(lk_audio_source_destroy(source), LK_STATUS_OK);

	lk_audio_source_options_t external_options;
	lk_audio_source_options_init(&external_options);
	external_options.sample_rate = 22050;
	EXPECT_EQ(lk_audio_source_create(&external_options, &source), LK_STATUS_INVALID_ARGUMENT);
	EXPECT_EQ(source, nullptr);
	external_options.sample_rate = 48000;
	external_options.queue_size_ms = 15;
	EXPECT_EQ(lk_audio_source_create(&external_options, &source), LK_STATUS_INVALID_ARGUMENT);
	EXPECT_EQ(source, nullptr);
	external_options.queue_size_ms = 200;
	external_options.num_channels = 0x80000000U;
	EXPECT_EQ(lk_audio_source_create(&external_options, &source), LK_STATUS_INVALID_ARGUMENT);
	EXPECT_EQ(source, nullptr);
	external_options.num_channels = 1;
	external_options.queue_size_ms = 3000000000U;
	EXPECT_EQ(lk_audio_source_create(&external_options, &source), LK_STATUS_INVALID_ARGUMENT);
	EXPECT_EQ(source, nullptr);

	lk_microphone_capture_options_t options;
	lk_microphone_capture_options_init(&options);
	options.queue_size_ms = 1;
	EXPECT_EQ(lk_audio_source_create_microphone(&options, &source), LK_STATUS_INVALID_ARGUMENT);
	lk_system_audio_capture_options_t system_audio_options;
	lk_system_audio_capture_options_init(&system_audio_options);
	system_audio_options.queue_size_ms = 1;
	EXPECT_EQ(lk_audio_source_create_system_audio(&system_audio_options, &source),
	          LK_STATUS_INVALID_ARGUMENT);
}

TEST(CApiTest, ControlsExternalAudioSourceQueue) {
	lk_audio_source_options_t options;
	lk_audio_source_options_init(&options);
	lk_audio_source_t* source = nullptr;
	ASSERT_EQ(lk_audio_source_create(&options, &source), LK_STATUS_OK);
	ASSERT_NE(source, nullptr);

	std::vector<int16_t> two_hundred_ms(9600, 100);
	ASSERT_EQ(lk_audio_source_capture_frame(source, two_hundred_ms.data(), 9600), LK_STATUS_OK);
	uint32_t duration_ms = 0;
	EXPECT_EQ(lk_audio_source_queued_duration_ms(source, &duration_ms), LK_STATUS_OK);
	EXPECT_GT(duration_ms, 0U);
	EXPECT_LE(duration_ms, 200U);
	EXPECT_EQ(lk_audio_source_wait_for_playout(source, 0), LK_STATUS_OPERATION_FAILED);
	EXPECT_EQ(lk_audio_source_clear_queue(source), LK_STATUS_OK);
	EXPECT_EQ(lk_audio_source_queued_duration_ms(source, &duration_ms), LK_STATUS_OK);
	EXPECT_EQ(duration_ms, 0U);
	EXPECT_EQ(lk_audio_source_wait_for_playout(source, 0), LK_STATUS_OK);

	std::vector<int16_t> twenty_ms(960, 100);
	ASSERT_EQ(lk_audio_source_capture_frame(source, twenty_ms.data(), 960), LK_STATUS_OK);
	EXPECT_EQ(lk_audio_source_wait_for_playout(source, 500), LK_STATUS_OK);
	EXPECT_EQ(lk_audio_source_destroy(source), LK_STATUS_OK);

	EXPECT_EQ(lk_audio_source_queued_duration_ms(nullptr, &duration_ms),
	          LK_STATUS_INVALID_ARGUMENT);
	EXPECT_EQ(lk_audio_source_queued_duration_ms(nullptr, nullptr), LK_STATUS_INVALID_ARGUMENT);
	EXPECT_EQ(lk_audio_source_clear_queue(nullptr), LK_STATUS_INVALID_ARGUMENT);
	EXPECT_EQ(lk_audio_source_wait_for_playout(nullptr, 0), LK_STATUS_INVALID_ARGUMENT);
}

TEST(CApiTest, ValidatesArgumentsWithoutThrowingAcrossAbi) {
	EXPECT_EQ(lk_room_create(nullptr), LK_STATUS_INVALID_ARGUMENT);
	EXPECT_NE(std::strlen(lk_last_error()), 0u);
	EXPECT_EQ(lk_room_connect(nullptr, nullptr, nullptr), LK_STATUS_INVALID_ARGUMENT);
	EXPECT_EQ(lk_room_connect_with_options(nullptr, nullptr, nullptr, nullptr),
	          LK_STATUS_INVALID_ARGUMENT);
	EXPECT_EQ(lk_room_connect_e2ee(nullptr, nullptr, nullptr, nullptr), LK_STATUS_INVALID_ARGUMENT);
	EXPECT_EQ(
	    lk_room_connect_with_token_source_and_options(nullptr, nullptr, nullptr, nullptr, nullptr),
	    LK_STATUS_INVALID_ARGUMENT);
	EXPECT_EQ(lk_audio_source_capture_frame(nullptr, nullptr, 0), LK_STATUS_INVALID_ARGUMENT);
	EXPECT_EQ(lk_video_source_capture_i420(nullptr, nullptr, 0, 0, 0, 0),
	          LK_STATUS_INVALID_ARGUMENT);
	uint32_t video_width = 0;
	uint32_t video_height = 0;
	EXPECT_EQ(lk_video_source_dimensions(nullptr, &video_width, &video_height),
	          LK_STATUS_INVALID_ARGUMENT);
	EXPECT_EQ(lk_video_source_dimensions(nullptr, nullptr, nullptr), LK_STATUS_INVALID_ARGUMENT);
	EXPECT_EQ(lk_local_track_unpublish(nullptr, 1), LK_STATUS_INVALID_ARGUMENT);
	EXPECT_EQ(lk_local_track_rtc_stats(nullptr, nullptr, 0), 0u);
	lk_error_info_t size_error;
	lk_error_info_init(&size_error);
	ASSERT_EQ(lk_last_error_info(&size_error), LK_STATUS_OK);
	EXPECT_EQ(size_error.domain, LK_ERROR_DOMAIN_STATUS);
	EXPECT_EQ(size_error.code, LK_STATUS_INVALID_ARGUMENT);
	EXPECT_EQ(lk_local_track_publish_screen_share_video(nullptr, nullptr, nullptr),
	          LK_STATUS_INVALID_ARGUMENT);
	EXPECT_EQ(lk_local_track_publish_screen_share_audio(nullptr, nullptr, nullptr),
	          LK_STATUS_INVALID_ARGUMENT);
	EXPECT_EQ(lk_room_republish_all_tracks(nullptr), LK_STATUS_INVALID_ARGUMENT);
	EXPECT_EQ(lk_room_send_text(nullptr, nullptr, nullptr), LK_STATUS_INVALID_ARGUMENT);
	EXPECT_EQ(lk_room_send_bytes(nullptr, nullptr, 0, nullptr), LK_STATUS_INVALID_ARGUMENT);
	EXPECT_EQ(lk_room_stream_text(nullptr, nullptr, nullptr), LK_STATUS_INVALID_ARGUMENT);
	EXPECT_EQ(lk_text_stream_writer_write(nullptr, nullptr, 0), LK_STATUS_INVALID_ARGUMENT);
	EXPECT_EQ(lk_text_stream_writer_id(nullptr, nullptr, 0), 0u);
	EXPECT_FALSE(lk_text_stream_writer_is_closed(nullptr));
	EXPECT_EQ(lk_room_stream_bytes(nullptr, nullptr, nullptr), LK_STATUS_INVALID_ARGUMENT);
	EXPECT_EQ(lk_byte_stream_writer_write(nullptr, nullptr, 0), LK_STATUS_INVALID_ARGUMENT);
	EXPECT_EQ(lk_byte_stream_writer_id(nullptr, nullptr, 0), 0u);
	EXPECT_FALSE(lk_byte_stream_writer_is_closed(nullptr));
	EXPECT_EQ(lk_room_register_text_stream_handler(nullptr, nullptr, nullptr, nullptr),
	          LK_STATUS_INVALID_ARGUMENT);
	EXPECT_EQ(lk_room_register_rpc_method(nullptr, nullptr, nullptr, nullptr),
	          LK_STATUS_INVALID_ARGUMENT);
	EXPECT_EQ(lk_room_perform_rpc(nullptr, nullptr, nullptr), LK_STATUS_INVALID_ARGUMENT);
	EXPECT_EQ(lk_room_perform_rpc_async(nullptr, nullptr, nullptr, nullptr),
	          LK_STATUS_INVALID_ARGUMENT);
	lk_rpc_result_t* cloned_result = reinterpret_cast<lk_rpc_result_t*>(1);
	EXPECT_EQ(lk_rpc_result_clone(nullptr, &cloned_result), LK_STATUS_INVALID_ARGUMENT);
	EXPECT_EQ(cloned_result, nullptr);
	EXPECT_EQ(lk_room_set_track_subscription_permissions(nullptr, 1, nullptr, 0),
	          LK_STATUS_INVALID_ARGUMENT);
	EXPECT_EQ(lk_room_create_remote_participant_snapshot(nullptr, nullptr),
	          LK_STATUS_INVALID_ARGUMENT);
	EXPECT_EQ(lk_room_create_local_participant_snapshot(nullptr, nullptr),
	          LK_STATUS_INVALID_ARGUMENT);
	lk_local_participant_snapshot_t* local_snapshot =
	    reinterpret_cast<lk_local_participant_snapshot_t*>(1);
	EXPECT_EQ(lk_room_create_local_participant_snapshot(nullptr, &local_snapshot),
	          LK_STATUS_INVALID_ARGUMENT);
	EXPECT_EQ(local_snapshot, nullptr);
	EXPECT_EQ(lk_local_participant_snapshot_info(nullptr, nullptr), LK_STATUS_INVALID_ARGUMENT);
	EXPECT_EQ(lk_local_participant_snapshot_identity(nullptr, nullptr, 0), 0u);
	lk_data_stream_writer_info_snapshot_t* writer_snapshot =
	    reinterpret_cast<lk_data_stream_writer_info_snapshot_t*>(1);
	EXPECT_EQ(lk_text_stream_writer_create_info_snapshot(nullptr, &writer_snapshot),
	          LK_STATUS_INVALID_ARGUMENT);
	EXPECT_EQ(writer_snapshot, nullptr);
	writer_snapshot = reinterpret_cast<lk_data_stream_writer_info_snapshot_t*>(1);
	EXPECT_EQ(lk_byte_stream_writer_create_info_snapshot(nullptr, &writer_snapshot),
	          LK_STATUS_INVALID_ARGUMENT);
	EXPECT_EQ(writer_snapshot, nullptr);
	EXPECT_EQ(lk_data_stream_writer_info_snapshot_info(nullptr, nullptr),
	          LK_STATUS_INVALID_ARGUMENT);
	EXPECT_EQ(lk_data_stream_writer_info_snapshot_stream_id(nullptr, nullptr, 0), 0u);
	EXPECT_EQ(lk_room_set_audio_output_device(nullptr, nullptr), LK_STATUS_INVALID_ARGUMENT);
	EXPECT_EQ(lk_room_audio_output_device(nullptr, nullptr, 0), 0u);
	EXPECT_EQ(lk_room_set_speaker_volume(nullptr, 0.5F), LK_STATUS_INVALID_ARGUMENT);
	EXPECT_FLOAT_EQ(lk_room_speaker_volume(nullptr), 0.0F);
	EXPECT_EQ(lk_room_set_speaker_muted(nullptr, 1), LK_STATUS_INVALID_ARGUMENT);
	EXPECT_FALSE(lk_room_speaker_is_muted(nullptr));
	EXPECT_FALSE(lk_room_e2ee_is_configured(nullptr));
	EXPECT_FALSE(lk_room_e2ee_is_enabled(nullptr));
	EXPECT_EQ(lk_room_e2ee_set_enabled(nullptr, 1), LK_STATUS_INVALID_STATE);
	EXPECT_EQ(lk_room_e2ee_set_shared_key(nullptr, nullptr, 0, 0), LK_STATUS_INVALID_STATE);
	EXPECT_EQ(lk_room_e2ee_export_shared_key(nullptr, 0, nullptr, 0), 0u);
	EXPECT_EQ(lk_room_e2ee_set_data_key_index(nullptr, 0), LK_STATUS_INVALID_STATE);
	EXPECT_EQ(lk_room_e2ee_set_frame_cryptor_enabled(nullptr, nullptr,
	                                                 LK_FRAME_CRYPTOR_DIRECTION_SENDER, 1),
	          LK_STATUS_INVALID_STATE);
	EXPECT_EQ(lk_frame_cryptor_list_create(nullptr, nullptr), LK_STATUS_INVALID_ARGUMENT);
	EXPECT_EQ(lk_room_store_data_track_schema(nullptr, nullptr, nullptr, 0),
	          LK_DATA_TRACK_ERROR_INVALID_ARGUMENT);
	EXPECT_EQ(lk_room_get_data_track_schema(nullptr, nullptr, nullptr, nullptr),
	          LK_DATA_TRACK_ERROR_INVALID_ARGUMENT);
	EXPECT_EQ(lk_room_publish_data_track(nullptr, nullptr, nullptr),
	          LK_DATA_TRACK_ERROR_INVALID_ARGUMENT);
	EXPECT_EQ(lk_local_data_track_try_push(nullptr, nullptr, 0, 0, 0),
	          LK_DATA_TRACK_ERROR_INVALID_ARGUMENT);
	EXPECT_EQ(lk_local_data_track_unpublish(nullptr), LK_DATA_TRACK_ERROR_INVALID_ARGUMENT);
	EXPECT_EQ(lk_local_data_track_destroy(nullptr), LK_DATA_TRACK_ERROR_NONE);
	EXPECT_EQ(lk_room_create_remote_data_track_snapshot(nullptr, nullptr),
	          LK_STATUS_INVALID_ARGUMENT);
	EXPECT_EQ(lk_remote_data_track_list_at(nullptr, 0, nullptr), LK_STATUS_INVALID_ARGUMENT);
	EXPECT_EQ(lk_remote_data_track_snapshot_info(nullptr, nullptr), LK_STATUS_INVALID_ARGUMENT);
	EXPECT_EQ(lk_room_subscribe_data_track(nullptr, nullptr, nullptr, nullptr, nullptr),
	          LK_DATA_TRACK_ERROR_INVALID_ARGUMENT);
	EXPECT_EQ(lk_room_update_data_track_subscription_options(nullptr, nullptr, nullptr, nullptr),
	          LK_DATA_TRACK_ERROR_INVALID_ARGUMENT);
	EXPECT_EQ(lk_data_track_reader_try_read(nullptr, nullptr), LK_DATA_TRACK_READ_INVALID_ARGUMENT);
	EXPECT_EQ(lk_data_track_schema_name(nullptr, nullptr, 0), 0u);
	EXPECT_EQ(lk_data_track_frame_data(nullptr, nullptr, 0), 0u);
	lk_audio_playback_stats_t playback_stats;
	lk_audio_playback_stats_init(&playback_stats);
	EXPECT_EQ(lk_room_audio_playback_stats(nullptr, &playback_stats), LK_STATUS_INVALID_ARGUMENT);
	EXPECT_EQ(lk_remote_participant_list_at(nullptr, 0, nullptr), LK_STATUS_INVALID_ARGUMENT);
	EXPECT_EQ(lk_remote_participant_snapshot_info(nullptr, nullptr), LK_STATUS_INVALID_ARGUMENT);
	EXPECT_EQ(lk_remote_track_publication_snapshot_info(nullptr, nullptr),
	          LK_STATUS_INVALID_ARGUMENT);
	EXPECT_EQ(lk_remote_track_snapshot_info(nullptr, nullptr), LK_STATUS_INVALID_ARGUMENT);
	lk_rtc_stats_snapshot_t* rtc_snapshot = reinterpret_cast<lk_rtc_stats_snapshot_t*>(1);
	EXPECT_EQ(lk_local_track_create_rtc_stats_snapshot(nullptr, &rtc_snapshot),
	          LK_STATUS_INVALID_ARGUMENT);
	EXPECT_EQ(rtc_snapshot, nullptr);
	rtc_snapshot = reinterpret_cast<lk_rtc_stats_snapshot_t*>(1);
	EXPECT_EQ(lk_remote_track_snapshot_create_rtc_stats_snapshot(nullptr, &rtc_snapshot),
	          LK_STATUS_INVALID_ARGUMENT);
	EXPECT_EQ(rtc_snapshot, nullptr);
	EXPECT_EQ(lk_rtc_stats_snapshot_info(nullptr, 0, nullptr), LK_STATUS_INVALID_ARGUMENT);
	EXPECT_EQ(lk_rtc_stats_snapshot_id(nullptr, 0, nullptr, 0), 0u);
	EXPECT_EQ(lk_rtc_stats_snapshot_kind(nullptr, 0, nullptr, 0), 0u);
	EXPECT_EQ(lk_rtc_stats_snapshot_count(nullptr), 0u);
	lk_rtc_stats_snapshot_destroy(nullptr);
}

TEST(CApiTest, CreatesRoomAndCapturesLocalFrames) {
	ASSERT_EQ(lk_init(), LK_STATUS_OK) << lk_last_error();

	lk_room_t* room = nullptr;
	ASSERT_EQ(lk_room_create(&room), LK_STATUS_OK) << lk_last_error();
	ASSERT_NE(room, nullptr);
	EXPECT_EQ(lk_room_state(room), LK_ROOM_STATE_DISCONNECTED);
	EXPECT_EQ(lk_room_disconnect_reason(room), LK_DISCONNECT_REASON_UNKNOWN);
	EXPECT_FALSE(lk_room_is_connected(room));
	EXPECT_EQ(lk_room_sid(room, nullptr, 0), 1u);
	lk_local_participant_snapshot_t* local_snapshot = nullptr;
	ASSERT_EQ(lk_room_create_local_participant_snapshot(room, &local_snapshot), LK_STATUS_OK)
	    << lk_last_error();
	ASSERT_NE(local_snapshot, nullptr);
	EXPECT_EQ(lk_local_participant_snapshot_sid(local_snapshot, nullptr, 0), 1u);
	EXPECT_EQ(lk_local_participant_snapshot_identity(local_snapshot, nullptr, 0), 1u);
	EXPECT_EQ(lk_local_participant_snapshot_name(local_snapshot, nullptr, 0), 1u);
	EXPECT_EQ(lk_local_participant_snapshot_metadata(local_snapshot, nullptr, 0), 1u);
	EXPECT_EQ(lk_local_participant_snapshot_attribute_count(local_snapshot), 0u);
	EXPECT_EQ(lk_local_participant_snapshot_attribute_key(local_snapshot, 0, nullptr, 0), 0u);
	lk_local_participant_snapshot_info_t local_snapshot_info;
	lk_local_participant_snapshot_info_init(&local_snapshot_info);
	ASSERT_EQ(lk_local_participant_snapshot_info(local_snapshot, &local_snapshot_info),
	          LK_STATUS_OK);
	EXPECT_EQ(local_snapshot_info.connection_quality, LK_CONNECTION_QUALITY_UNKNOWN);
	EXPECT_FALSE(local_snapshot_info.is_speaking);
	lk_participant_permissions_t local_permissions{};
	ASSERT_EQ(lk_local_participant_snapshot_permissions(local_snapshot, &local_permissions),
	          LK_STATUS_OK);
	EXPECT_FALSE(local_permissions.can_publish);
	EXPECT_EQ(local_permissions.can_publish_source_count, 0u);
	lk_local_participant_snapshot_destroy(local_snapshot);
	EXPECT_EQ(lk_room_set_audio_output_device(room, "missing"), LK_STATUS_OPERATION_FAILED);
	lk_e2ee_options_t invalid_e2ee;
	lk_e2ee_options_init(&invalid_e2ee);
	invalid_e2ee.key_ring_size = 0;
	EXPECT_EQ(lk_room_connect_e2ee(room, "http://127.0.0.1/rtc", "token", &invalid_e2ee),
	          LK_STATUS_INVALID_ARGUMENT);
	lk_room_connect_options_t connect_options;
	lk_room_connect_options_init(&connect_options);
	connect_options.struct_size = 0;
	EXPECT_EQ(lk_room_connect_with_options(room, "http://127.0.0.1/rtc", "token", &connect_options),
	          LK_STATUS_INVALID_ARGUMENT);
	lk_room_connect_options_init(&connect_options);
	connect_options.continual_gathering_policy = static_cast<lk_continual_gathering_policy_t>(99);
	EXPECT_EQ(lk_room_connect_with_options(room, "http://127.0.0.1/rtc", "token", &connect_options),
	          LK_STATUS_INVALID_ARGUMENT);
	lk_room_connect_options_init(&connect_options);
	connect_options.ice_transport_type = static_cast<lk_ice_transport_type_t>(99);
	EXPECT_EQ(lk_room_connect_with_options(room, "http://127.0.0.1/rtc", "token", &connect_options),
	          LK_STATUS_INVALID_ARGUMENT);
	lk_room_connect_options_init(&connect_options);
	connect_options.ice_server_count = 1;
	EXPECT_EQ(lk_room_connect_with_options(room, "http://127.0.0.1/rtc", "token", &connect_options),
	          LK_STATUS_INVALID_ARGUMENT);
	lk_ice_server_t invalid_ice_server;
	lk_ice_server_init(&invalid_ice_server);
	connect_options.ice_servers = &invalid_ice_server;
	EXPECT_EQ(lk_room_connect_with_options(room, "http://127.0.0.1/rtc", "token", &connect_options),
	          LK_STATUS_INVALID_ARGUMENT);
	const char* empty_ice_url = "";
	invalid_ice_server.urls = &empty_ice_url;
	invalid_ice_server.url_count = 1;
	EXPECT_EQ(lk_room_connect_with_options(room, "http://127.0.0.1/rtc", "token", &connect_options),
	          LK_STATUS_INVALID_ARGUMENT);
	lk_room_connect_options_init(&connect_options);
	connect_options.e2ee_options = &invalid_e2ee;
	EXPECT_EQ(lk_room_connect_with_options(room, "http://127.0.0.1/rtc", "token", &connect_options),
	          LK_STATUS_INVALID_ARGUMENT);
	lk_room_connect_options_init(&connect_options);
	connect_options.ice_transport_type = static_cast<lk_ice_transport_type_t>(99);
	int invalid_token_source_calls = 0;
	EXPECT_EQ(lk_room_connect_with_token_source_and_options(
	              room, EmptyTokenSource, &invalid_token_source_calls, nullptr, &connect_options),
	          LK_STATUS_INVALID_ARGUMENT);
	EXPECT_EQ(invalid_token_source_calls, 0);
	lk_room_connect_options_init(&connect_options);
	EXPECT_EQ(lk_room_connect_with_token_source_and_options(room, ThrowingTokenSource, nullptr,
	                                                        nullptr, &connect_options),
	          LK_STATUS_OPERATION_FAILED);
	lk_frame_cryptor_list_t* unconfigured_cryptors = nullptr;
	EXPECT_EQ(lk_frame_cryptor_list_create(room, &unconfigured_cryptors), LK_STATUS_INVALID_STATE);
	EXPECT_EQ(unconfigured_cryptors, nullptr);
	lk_data_track_schema_id_t data_schema_id;
	lk_data_track_schema_id_init(&data_schema_id);
	data_schema_id.name = "test.schema";
	data_schema_id.encoding = LK_DATA_TRACK_SCHEMA_ENCODING_JSON_SCHEMA;
	EXPECT_EQ(lk_room_store_data_track_schema(room, &data_schema_id, nullptr, 0),
	          LK_DATA_TRACK_ERROR_DISCONNECTED);
	lk_data_track_publish_options_t data_track_options;
	lk_data_track_publish_options_init(&data_track_options);
	data_track_options.name = "test-track";
	lk_local_data_track_t* data_track = nullptr;
	EXPECT_EQ(lk_room_publish_data_track(room, &data_track_options, &data_track),
	          LK_DATA_TRACK_ERROR_DISCONNECTED);
	EXPECT_EQ(data_track, nullptr);
	lk_data_track_reader_t* data_reader = nullptr;
	EXPECT_EQ(
	    lk_room_subscribe_data_track(room, "participant", "DT_missing", nullptr, &data_reader),
	    LK_DATA_TRACK_ERROR_DISCONNECTED);
	EXPECT_EQ(data_reader, nullptr);
	lk_audio_stream_t* audio_stream = nullptr;
	lk_video_stream_t* video_stream = nullptr;
	lk_media_stream_options_t stream_options;
	lk_media_stream_options_init(&stream_options);
	EXPECT_EQ(lk_room_create_audio_stream(room, "participant", "TR_missing", &stream_options,
	                                      &audio_stream),
	          LK_STATUS_OPERATION_FAILED);
	EXPECT_EQ(audio_stream, nullptr);
	EXPECT_EQ(lk_room_create_video_stream(room, "participant", "TR_missing", &stream_options,
	                                      &video_stream),
	          LK_STATUS_OPERATION_FAILED);
	EXPECT_EQ(video_stream, nullptr);
	stream_options.struct_size = sizeof(stream_options.struct_size);
	EXPECT_EQ(lk_room_create_audio_stream(room, "participant", "TR_missing", &stream_options,
	                                      &audio_stream),
	          LK_STATUS_OPERATION_FAILED);
	stream_options.capacity = 0;
	stream_options.struct_size = sizeof(stream_options);
	EXPECT_EQ(lk_room_create_audio_stream(room, "participant", "TR_missing", &stream_options,
	                                      &audio_stream),
	          LK_STATUS_INVALID_ARGUMENT);
	EXPECT_EQ(lk_audio_stream_try_read(nullptr, nullptr), LK_MEDIA_STREAM_READ_INVALID_ARGUMENT);
	EXPECT_EQ(lk_video_stream_read_for(nullptr, 1, nullptr), LK_MEDIA_STREAM_READ_INVALID_ARGUMENT);
	EXPECT_EQ(lk_owned_audio_frame_data(nullptr, nullptr), LK_STATUS_INVALID_ARGUMENT);
	EXPECT_EQ(lk_owned_video_frame_data(nullptr, nullptr), LK_STATUS_INVALID_ARGUMENT);
	EXPECT_EQ(lk_room_set_speaker_volume(room, -0.1F), LK_STATUS_INVALID_ARGUMENT);
	EXPECT_EQ(lk_room_set_speaker_volume(room, 1.1F), LK_STATUS_INVALID_ARGUMENT);
	lk_audio_playback_stats_t playback_stats;
	lk_audio_playback_stats_init(&playback_stats);
	EXPECT_EQ(lk_room_audio_playback_stats(room, &playback_stats), LK_STATUS_OK);
	EXPECT_EQ(playback_stats.queued_frames, 0u);
	lk_remote_participant_list_t* participant_snapshot = nullptr;
	ASSERT_EQ(lk_room_create_remote_participant_snapshot(room, &participant_snapshot),
	          LK_STATUS_OK);
	ASSERT_NE(participant_snapshot, nullptr);
	EXPECT_EQ(lk_remote_participant_list_count(participant_snapshot), 0u);
	const lk_remote_participant_snapshot_t* missing_participant = nullptr;
	EXPECT_EQ(lk_remote_participant_list_at(participant_snapshot, 0, &missing_participant),
	          LK_STATUS_INVALID_ARGUMENT);
	EXPECT_EQ(missing_participant, nullptr);
	lk_remote_participant_list_destroy(participant_snapshot);
	lk_remote_data_track_list_t* data_track_snapshot = nullptr;
	ASSERT_EQ(lk_room_create_remote_data_track_snapshot(room, &data_track_snapshot), LK_STATUS_OK);
	ASSERT_NE(data_track_snapshot, nullptr);
	EXPECT_EQ(lk_remote_data_track_list_count(data_track_snapshot), 0u);
	const lk_remote_data_track_snapshot_t* missing_data_track = nullptr;
	EXPECT_EQ(lk_remote_data_track_list_at(data_track_snapshot, 0, &missing_data_track),
	          LK_STATUS_INVALID_ARGUMENT);
	EXPECT_EQ(missing_data_track, nullptr);
	lk_remote_data_track_list_destroy(data_track_snapshot);
	EXPECT_EQ(
	    lk_room_update_data_track_subscription_options(room, "participant", "DT_missing", nullptr),
	    LK_DATA_TRACK_ERROR_DISCONNECTED);

	lk_room_callbacks_t callbacks;
	lk_room_callbacks_init(&callbacks);
	lk_token_source_fetch_options_t token_options;
	lk_token_source_fetch_options_init(&token_options);
	EXPECT_EQ(token_options.struct_size, sizeof(token_options));
	lk_token_source_response_t token_response;
	lk_token_source_response_init(&token_response);
	EXPECT_EQ(token_response.struct_size, sizeof(token_response));
	lk_room_snapshot_t room_snapshot;
	lk_room_snapshot_init(&room_snapshot);
	EXPECT_EQ(room_snapshot.struct_size, sizeof(room_snapshot));
	EXPECT_EQ(callbacks.on_reconnecting, nullptr);
	EXPECT_EQ(callbacks.on_reconnected, nullptr);
	EXPECT_EQ(callbacks.on_disconnected_with_reason, nullptr);
	EXPECT_EQ(callbacks.on_local_track_published, nullptr);
	EXPECT_EQ(callbacks.on_local_track_unpublished, nullptr);
	EXPECT_EQ(callbacks.on_track_subscription_failed, nullptr);
	EXPECT_EQ(callbacks.on_track_unsubscribed, nullptr);
	EXPECT_EQ(callbacks.on_track_stream_state_changed, nullptr);
	EXPECT_EQ(callbacks.on_track_subscription_status_changed, nullptr);
	EXPECT_EQ(callbacks.on_data_channel_buffer_status_changed, nullptr);
	EXPECT_EQ(callbacks.on_sip_dtmf_received, nullptr);
	EXPECT_EQ(callbacks.on_chat_message_received, nullptr);
	EXPECT_EQ(callbacks.on_transcription_received, nullptr);
	EXPECT_EQ(callbacks.on_recording_status_changed, nullptr);
	EXPECT_EQ(callbacks.on_metrics_received, nullptr);
	EXPECT_EQ(callbacks.on_connection_state_changed, nullptr);
	EXPECT_EQ(callbacks.on_participant_permissions_changed, nullptr);
	EXPECT_EQ(callbacks.on_local_track_subscribed, nullptr);
	EXPECT_EQ(callbacks.on_subscribed_quality_update, nullptr);
	EXPECT_EQ(callbacks.on_encryption_state_changed, nullptr);
	EXPECT_EQ(callbacks.on_participant_metadata_changed, nullptr);
	EXPECT_EQ(callbacks.on_participant_name_changed, nullptr);
	EXPECT_EQ(callbacks.on_participant_attributes_changed, nullptr);
	EXPECT_EQ(callbacks.on_data_track_published, nullptr);
	EXPECT_EQ(callbacks.on_data_track_unpublished, nullptr);
	EXPECT_EQ(callbacks.on_local_data_track_published, nullptr);
	EXPECT_EQ(callbacks.on_local_data_track_unpublished, nullptr);
	EXPECT_EQ(callbacks.on_data_track_frame, nullptr);
	EXPECT_EQ(callbacks.on_token_refreshed, nullptr);
	EXPECT_EQ(callbacks.on_room_updated, nullptr);
	EXPECT_EQ(callbacks.on_room_sid_changed, nullptr);
	EXPECT_EQ(callbacks.on_room_moved, nullptr);
	EXPECT_EQ(callbacks.on_room_eos, nullptr);
	EXPECT_EQ(callbacks.on_participants_updated, nullptr);
	token_options.room_name = "token-room";
	int token_source_calls = 0;
	EXPECT_EQ(lk_room_connect_with_token_source(room, EmptyTokenSource, &token_source_calls,
	                                            &token_options, nullptr),
	          LK_STATUS_OPERATION_FAILED);
	EXPECT_EQ(token_source_calls, 1);
	EXPECT_EQ(lk_room_publish_dtmf(room, 0, nullptr), LK_STATUS_INVALID_ARGUMENT);
	EXPECT_EQ(lk_room_send_chat_message(room, nullptr, nullptr, 0, nullptr),
	          LK_STATUS_INVALID_ARGUMENT);
	char undersized_id[LK_CHAT_MESSAGE_ID_BUFFER_SIZE - 1];
	EXPECT_EQ(
	    lk_room_send_chat_message(room, "chat", undersized_id, sizeof(undersized_id), nullptr),
	    LK_STATUS_INVALID_ARGUMENT);
	EXPECT_EQ(lk_room_edit_chat_message(room, nullptr, 0, "edit"), LK_STATUS_INVALID_ARGUMENT);
	const auto current_callbacks_size = callbacks.struct_size;
	callbacks.struct_size = offsetof(lk_room_callbacks_t, on_sip_dtmf_received);
	EXPECT_EQ(lk_room_set_callbacks(room, &callbacks), LK_STATUS_OK);
	callbacks.struct_size = current_callbacks_size;

	lk_remote_track_settings_t settings;
	lk_remote_track_settings_init(&settings);
	settings.video_width = 640;
	EXPECT_EQ(lk_room_update_remote_track_settings(room, "PA_remote", "TR_video", &settings),
	          LK_STATUS_INVALID_ARGUMENT);
	EXPECT_EQ(callbacks.on_text_received, nullptr);
	EXPECT_EQ(callbacks.on_byte_received, nullptr);
	EXPECT_EQ(lk_room_set_callbacks(room, &callbacks), LK_STATUS_OK);
	EXPECT_EQ(lk_room_set_callbacks(room, nullptr), LK_STATUS_OK);
	EXPECT_EQ(lk_room_set_remote_track_subscribed(room, "missing", "missing", 1),
	          LK_STATUS_OPERATION_FAILED);
	EXPECT_EQ(lk_room_register_rpc_method(room, "echo", EchoRpc, nullptr), LK_STATUS_OK);
	EXPECT_EQ(lk_room_register_rpc_method(room, "echo", EchoRpc, nullptr), LK_STATUS_INVALID_STATE);
	EXPECT_EQ(lk_room_unregister_rpc_method(room, "echo"), LK_STATUS_OK);
	EXPECT_EQ(lk_room_unregister_rpc_method(room, "echo"), LK_STATUS_INVALID_STATE);
	lk_rpc_perform_options_t async_rpc_options;
	lk_rpc_perform_options_init(&async_rpc_options);
	async_rpc_options.destination_identity = "missing-participant";
	async_rpc_options.method = "missing-method";
	AsyncRpcCompletion async_rpc_completion;
	ASSERT_EQ(
	    lk_room_perform_rpc_async(room, &async_rpc_options, RpcCompleted, &async_rpc_completion),
	    LK_STATUS_OK);
	{
		std::unique_lock<std::mutex> lock(async_rpc_completion.mutex);
		ASSERT_TRUE(async_rpc_completion.condition.wait_for(
		    lock, std::chrono::seconds(2), [&] { return async_rpc_completion.called; }));
	}
	EXPECT_FALSE(async_rpc_completion.ok);
	EXPECT_EQ(async_rpc_completion.error_code,
	          static_cast<uint32_t>(LK_RPC_ERROR_RECIPIENT_NOT_FOUND));
	ASSERT_EQ(async_rpc_completion.clone_status, LK_STATUS_OK);
	ASSERT_NE(async_rpc_completion.cloned_result, nullptr);
	EXPECT_FALSE(lk_rpc_result_ok(async_rpc_completion.cloned_result));
	EXPECT_EQ(lk_rpc_result_error_code(async_rpc_completion.cloned_result),
	          static_cast<uint32_t>(LK_RPC_ERROR_RECIPIENT_NOT_FOUND));
	lk_rpc_result_destroy(async_rpc_completion.cloned_result);
	EXPECT_EQ(lk_room_register_text_stream_handler(room, "stream-text", TextStream, nullptr),
	          LK_STATUS_OK);
	EXPECT_EQ(lk_room_register_text_stream_handler(room, "stream-text", TextStream, nullptr),
	          LK_STATUS_INVALID_STATE);
	EXPECT_EQ(lk_room_unregister_text_stream_handler(room, "stream-text"), LK_STATUS_OK);
	EXPECT_EQ(lk_room_register_byte_stream_handler(room, "stream-bytes", ByteStream, nullptr),
	          LK_STATUS_OK);
	EXPECT_EQ(lk_room_unregister_byte_stream_handler(room, "stream-bytes"), LK_STATUS_OK);
	lk_text_stream_writer_t* text_writer = nullptr;
	EXPECT_EQ(lk_room_stream_text(room, nullptr, &text_writer), LK_STATUS_OPERATION_FAILED);
	EXPECT_EQ(text_writer, nullptr);
	lk_participant_track_permission_t permission;
	lk_participant_track_permission_init(&permission);
	EXPECT_EQ(lk_room_set_track_subscription_permissions(room, 0, &permission, 1),
	          LK_STATUS_INVALID_ARGUMENT);
	permission.participant_identity = "viewer";
	EXPECT_EQ(lk_room_set_track_subscription_permissions(room, 0, &permission, 1), LK_STATUS_OK);
	EXPECT_EQ(lk_room_set_track_subscription_permissions(room, 1, nullptr, 0), LK_STATUS_OK);

	lk_audio_source_options_t audio_options;
	lk_audio_source_options_init(&audio_options);
	lk_audio_source_t* audio = nullptr;
	ASSERT_EQ(lk_audio_source_create(&audio_options, &audio), LK_STATUS_OK) << lk_last_error();
	std::vector<int16_t> samples(480, 100);
	EXPECT_EQ(lk_audio_source_capture_frame(audio, samples.data(), 480), LK_STATUS_OK)
	    << lk_last_error();
	EXPECT_EQ(lk_audio_source_destroy(audio), LK_STATUS_OK);

	lk_video_source_options_t video_options;
	lk_video_source_options_init(&video_options);
	lk_video_source_t* video = nullptr;
	ASSERT_EQ(lk_video_source_create(&video_options, &video), LK_STATUS_OK) << lk_last_error();
	std::vector<uint8_t> i420(12, 128);
	EXPECT_EQ(lk_video_source_capture_i420(video, i420.data(), i420.size(), 4, 2, 123),
	          LK_STATUS_OK)
	    << lk_last_error();
	uint32_t frame_width = 0;
	uint32_t frame_height = 0;
	EXPECT_EQ(lk_video_source_dimensions(video, &frame_width, &frame_height), LK_STATUS_OK);
	EXPECT_EQ(frame_width, 4u);
	EXPECT_EQ(frame_height, 2u);
	std::vector<uint8_t> rgba(32, 255);
	lk_video_frame_input_t video_frame;
	lk_video_frame_input_init(&video_frame);
	video_frame.data = rgba.data();
	video_frame.data_size = rgba.size();
	video_frame.width = 4;
	video_frame.height = 2;
	video_frame.timestamp_us = 124;
	video_frame.rotation = LK_VIDEO_ROTATION_90;
	video_frame.format = LK_VIDEO_BUFFER_RGBA;
	lk_video_frame_metadata_t metadata;
	lk_video_frame_metadata_init(&metadata);
	const std::array<uint8_t, 3> metadata_data{1, 2, 3};
	metadata.has_user_timestamp_us = 1;
	metadata.user_timestamp_us = 1'744'249'600'123'456ULL;
	metadata.has_frame_id = 1;
	metadata.frame_id = 42;
	metadata.has_user_data = 1;
	metadata.user_data = metadata_data.data();
	metadata.user_data_size = metadata_data.size();
	video_frame.metadata = &metadata;
	EXPECT_EQ(lk_video_source_capture_frame(video, &video_frame), LK_STATUS_OK) << lk_last_error();
	std::vector<uint8_t> padded_i420(20, 128);
	const lk_video_plane_t padded_planes[] = {{0, 10, 6}, {12, 2, 4}, {16, 2, 4}};
	video_frame.data = padded_i420.data();
	video_frame.data_size = padded_i420.size();
	video_frame.format = LK_VIDEO_BUFFER_I420;
	video_frame.planes = padded_planes;
	video_frame.plane_count = 3;
	EXPECT_EQ(lk_video_source_capture_frame(video, &video_frame), LK_STATUS_OK) << lk_last_error();
	std::vector<uint8_t> oversized_metadata(233, 0x7f);
	metadata.user_data = oversized_metadata.data();
	metadata.user_data_size = oversized_metadata.size();
	EXPECT_EQ(lk_video_source_capture_frame(video, &video_frame), LK_STATUS_INVALID_ARGUMENT);
	metadata.user_data = metadata_data.data();
	metadata.user_data_size = metadata_data.size();
	video_frame.format = static_cast<lk_video_buffer_type_t>(999);
	EXPECT_EQ(lk_video_source_capture_frame(video, &video_frame), LK_STATUS_INVALID_ARGUMENT);
	i420.pop_back();
	EXPECT_EQ(lk_video_source_capture_i420(video, i420.data(), i420.size(), 4, 2, 124),
	          LK_STATUS_OPERATION_FAILED);
	EXPECT_EQ(lk_video_source_destroy(video), LK_STATUS_OK);

	lk_room_destroy(room);
	EXPECT_EQ(lk_shutdown(), LK_STATUS_OK) << lk_last_error();
}

} // namespace
