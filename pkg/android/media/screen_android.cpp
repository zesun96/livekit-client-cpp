#include "media_capture/screen_capture.h"
#include "media_capture/screen_source.h"

#include <android/native_window_jni.h>
#include <libyuv/convert_argb.h>
#include <media/NdkImageReader.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace {
struct Display {
	AImageReader* reader = nullptr;
	uint32_t width, height;
	std::atomic<bool> open{true};
	~Display() {
		if (reader)
			AImageReader_delete(reader);
	}
};
std::mutex registry_mutex;
std::map<std::string, std::shared_ptr<Display>> displays;
std::atomic<jlong> next_id{1};
std::string Id(jlong id) { return "android-display:" + std::to_string(id); }
} // namespace

extern "C" JNIEXPORT jlong JNICALL
Java_io_livekit_client_AndroidScreenSurface_allocate(JNIEnv*, jclass, jint width, jint height) {
	if (width < 1 || width > 8192 || height < 1 || height > 8192)
		return 0;
	try {
		auto value = std::make_shared<Display>();
		if (AImageReader_new(width, height, AIMAGE_FORMAT_RGBA_8888, 3, &value->reader) !=
		    AMEDIA_OK)
			return 0;
		value->width = width;
		value->height = height;
		const jlong id = next_id.fetch_add(1);
		std::lock_guard lock(registry_mutex);
		displays.emplace(Id(id), value);
		return id;
	} catch (...) {
		return 0;
	}
}

extern "C" JNIEXPORT jobject JNICALL
Java_io_livekit_client_AndroidScreenSurface_surfaceFor(JNIEnv* env, jclass, jlong id) {
	std::lock_guard lock(registry_mutex);
	auto it = displays.find(Id(id));
	ANativeWindow* window = nullptr;
	if (it == displays.end() || AImageReader_getWindow(it->second->reader, &window) != AMEDIA_OK)
		return nullptr;
	return ANativeWindow_toSurface(env, window);
}

extern "C" JNIEXPORT void JNICALL Java_io_livekit_client_AndroidScreenSurface_release(JNIEnv*,
                                                                                      jclass,
                                                                                      jlong id) {
	std::lock_guard lock(registry_mutex);
	auto it = displays.find(Id(id));
	if (it != displays.end()) {
		it->second->open = false;
		displays.erase(it);
	}
}

namespace media_capture {
namespace {
class AndroidScreen final : public ScreenCapture {
public:
	AndroidScreen(ScreenCaptureConfig cfg, ScreenFrameCallback cb, std::shared_ptr<Display> display)
	    : config_(std::move(cfg)), callback_(std::move(cb)), display_(std::move(display)) {}
	~AndroidScreen() override { Stop(); }
	bool Start() override {
		if (!display_->open)
			return false;
		if (running_)
			return true;
		if (worker_.joinable())
			worker_.join();
		running_ = true;
		try {
			worker_ = std::thread([this] {
				try {
					Run();
				} catch (...) {
					running_ = false;
				}
			});
		} catch (...) {
			running_ = false;
			return false;
		}
		return true;
	}
	void Stop() noexcept override {
		running_ = false;
		wake_.notify_all();
		if (worker_.joinable())
			worker_.join();
	}
	bool IsRunning() const noexcept override { return running_ && display_->open; }
	std::string SourceId() const override { return config_.source_id; }
	std::string LastError() const override { return display_->open ? "" : "Surface was released"; }

private:
	void Run() {
		const auto period = std::chrono::microseconds(1000000 / config_.frames_per_second);
		const auto w = display_->width, h = display_->height;
		std::vector<uint8_t> bgra(static_cast<size_t>(w) * h * 4);
		while (IsRunning()) {
			auto due = std::chrono::steady_clock::now() + period;
			AImage* raw = nullptr;
			if (AImageReader_acquireLatestImage(display_->reader, &raw) == AMEDIA_OK && raw) {
				std::unique_ptr<AImage, decltype(&AImage_delete)> image(raw, AImage_delete);
				uint8_t* data = nullptr;
				int len = 0, stride = 0;
				int64_t ns = 0;
				if (AImage_getPlaneData(raw, 0, &data, &len) == AMEDIA_OK &&
				    AImage_getPlaneRowStride(raw, 0, &stride) == AMEDIA_OK &&
				    AImage_getTimestamp(raw, &ns) == AMEDIA_OK &&
				    stride >= static_cast<int>(w * 4) &&
				    len >= static_cast<int64_t>(stride) * (h - 1) + w * 4 &&
				    libyuv::ABGRToARGB(data, stride, bgra.data(), w * 4, w, h) == 0)
					callback_({bgra.data(), w, h, w * 4, ns / 1000});
			}
			std::unique_lock lock(wait_mutex_);
			wake_.wait_until(lock, due, [this] { return !IsRunning(); });
		}
	}
	ScreenCaptureConfig config_;
	ScreenFrameCallback callback_;
	std::shared_ptr<Display> display_;
	std::atomic<bool> running_{false};
	std::thread worker_;
	std::mutex wait_mutex_;
	std::condition_variable wake_;
};
} // namespace

std::vector<ScreenSourceInfo> EnumerateScreenSources() {
	std::vector<ScreenSourceInfo> sources;
	std::lock_guard lock(registry_mutex);
	for (auto& [id, d] : displays)
		sources.push_back(
		    {id, "Android display", ScreenSourceKind::Monitor, 0, 0, d->width, d->height});
	return sources;
}

std::unique_ptr<ScreenCapture> CreateScreenCapture(ScreenCaptureConfig config,
                                                   ScreenFrameCallback callback) {
	if (!callback || !config.frames_per_second || config.frames_per_second > 240)
		return {};
	std::lock_guard lock(registry_mutex);
	auto it = displays.find(config.source_id);
	if (it == displays.end())
		return {};
	return std::make_unique<AndroidScreen>(std::move(config), std::move(callback), it->second);
}
} // namespace media_capture
