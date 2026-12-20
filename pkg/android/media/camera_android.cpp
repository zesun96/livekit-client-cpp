#include "media_capture/camera_capture.h"
#include "media_capture/camera_device.h"

#include <camera/NdkCameraManager.h>
#include <libyuv/convert_argb.h>
#include <media/NdkImageReader.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace media_capture {
namespace {
using Manager = std::unique_ptr<ACameraManager, decltype(&ACameraManager_delete)>;
using Metadata = std::unique_ptr<ACameraMetadata, decltype(&ACameraMetadata_free)>;
Metadata Characteristics(ACameraManager* manager, const char* id) {
	ACameraMetadata* raw = nullptr;
	ACameraManager_getCameraCharacteristics(manager, id, &raw);
	return Metadata(raw, ACameraMetadata_free);
}

// Camera2 can report errors asynchronously. Never give callbacks an owning object's address.
std::mutex devices_mutex;
std::map<ACameraDevice*, std::weak_ptr<std::atomic<bool>>> devices;
void Disconnected(void*, ACameraDevice* device) {
	std::lock_guard lock(devices_mutex);
	auto it = devices.find(device);
	if (it != devices.end()) {
		if (auto state = it->second.lock())
			*state = false;
	}
}
void DeviceError(void* context, ACameraDevice* device, int) { Disconnected(context, device); }
void SessionChanged(void*, ACameraCaptureSession*) {}

class AndroidCamera final : public CameraCapture {
public:
	AndroidCamera(CameraCaptureConfig cfg, CameraFrameCallback cb)
	    : config_(std::move(cfg)), callback_(std::move(cb)) {}
	~AndroidCamera() override { Stop(); }

	bool Start() override {
		std::lock_guard lock(mutex_);
		if (IsRunning())
			return true;
		Close();
		return Open();
	}
	void Stop() noexcept override {
		std::lock_guard lock(mutex_);
		Close();
	}
	bool IsRunning() const noexcept override { return running_->load(); }
	std::string DeviceId() const override {
		std::lock_guard lock(mutex_);
		return config_.device_id;
	}
	std::string LastError() const override {
		std::lock_guard lock(mutex_);
		return error_;
	}
	bool SwitchDevice(std::string_view id) override {
		if (id.empty())
			return false;
		const auto list = EnumerateCameraDevices();
		if (std::none_of(list.begin(), list.end(), [&](const auto& d) { return d.id == id; }))
			return false;
		std::lock_guard lock(mutex_);
		if (id == config_.device_id)
			return true;
		auto previous = config_.device_id;
		bool active = IsRunning();
		Close();
		config_.device_id = id;
		if (!active || Open())
			return true;
		auto error = error_;
		config_.device_id = std::move(previous);
		Open();
		error_ = std::move(error);
		return false;
	}

private:
	bool Fail(const char* message) {
		error_ = message;
		Close();
		return false;
	}
	bool Open() {
		error_.clear();
		if (!manager_)
			return Fail("Camera2 manager is unavailable");
		auto metadata = Characteristics(manager_.get(), config_.device_id.c_str());
		if (!metadata)
			return Fail("Camera was not found");
		ACameraMetadata_const_entry entry{};
		if (ACameraMetadata_getConstEntry(metadata.get(), ACAMERA_SENSOR_ORIENTATION, &entry) ==
		        ACAMERA_OK &&
		    entry.count)
			rotation_ = static_cast<uint16_t>(entry.data.i32[0]);
		if (ACameraMetadata_getConstEntry(metadata.get(), ACAMERA_LENS_FACING, &entry) ==
		        ACAMERA_OK &&
		    entry.count)
			front_ = entry.data.u8[0] == ACAMERA_LENS_FACING_FRONT;
		ACameraDevice_StateCallbacks callbacks{nullptr, Disconnected, DeviceError};
		if (ACameraManager_openCamera(manager_.get(), config_.device_id.c_str(), &callbacks,
		                              &device_) != ACAMERA_OK)
			return Fail(
			    "Cannot open Camera2 device. Check CAMERA permission and device availability");
		*running_ = true;
		{
			std::lock_guard lock(devices_mutex);
			devices[device_] = running_;
		}
		ANativeWindow* window = nullptr;
		if (AImageReader_new(config_.width, config_.height, AIMAGE_FORMAT_YUV_420_888, 4,
		                     &reader_) != AMEDIA_OK ||
		    AImageReader_getWindow(reader_, &window) != AMEDIA_OK ||
		    ACaptureSessionOutputContainer_create(&outputs_) != ACAMERA_OK ||
		    ACaptureSessionOutput_create(window, &output_) != ACAMERA_OK ||
		    ACaptureSessionOutputContainer_add(outputs_, output_) != ACAMERA_OK ||
		    ACameraOutputTarget_create(window, &target_) != ACAMERA_OK ||
		    ACameraDevice_createCaptureRequest(device_, TEMPLATE_RECORD, &request_) != ACAMERA_OK ||
		    ACaptureRequest_addTarget(request_, target_) != ACAMERA_OK)
			return Fail("Cannot create Camera2 output");
		ACameraCaptureSession_stateCallbacks state{nullptr, SessionChanged, SessionChanged,
		                                           SessionChanged};
		if (ACameraDevice_createCaptureSession(device_, outputs_, &state, &session_) !=
		        ACAMERA_OK ||
		    ACameraCaptureSession_setRepeatingRequest(session_, nullptr, 1, &request_, nullptr) !=
		        ACAMERA_OK)
			return Fail("Cannot start Camera2 session with the requested format");
		try {
			worker_ = std::thread([this] {
				try {
					Run();
				} catch (...) {
					*running_ = false;
				}
			});
		} catch (...) {
			return Fail("Cannot start camera frame delivery");
		}
		return true;
	}

	void Close() noexcept {
		*running_ = false;
		wake_.notify_all();
		if (worker_.joinable())
			worker_.join();
		if (session_) {
			ACameraCaptureSession_stopRepeating(session_);
			ACameraCaptureSession_close(session_);
			session_ = nullptr;
		}
		if (device_) {
			{
				std::lock_guard lock(devices_mutex);
				devices.erase(device_);
			}
			ACameraDevice_close(device_);
			device_ = nullptr;
		}
		if (request_)
			ACaptureRequest_free(std::exchange(request_, nullptr));
		if (target_)
			ACameraOutputTarget_free(std::exchange(target_, nullptr));
		if (outputs_)
			ACaptureSessionOutputContainer_free(std::exchange(outputs_, nullptr));
		if (output_)
			ACaptureSessionOutput_free(std::exchange(output_, nullptr));
		if (reader_)
			AImageReader_delete(std::exchange(reader_, nullptr));
	}

	void Run() {
		const auto period = std::chrono::microseconds(1000000 / config_.frames_per_second);
		const auto w = config_.width, h = config_.height;
		std::vector<uint8_t> bgra(static_cast<size_t>(w) * h * 4);
		while (IsRunning()) {
			auto due = std::chrono::steady_clock::now() + period;
			AImage* raw = nullptr;
			if (AImageReader_acquireLatestImage(reader_, &raw) == AMEDIA_OK && raw) {
				std::unique_ptr<AImage, decltype(&AImage_delete)> image(raw, AImage_delete);
				int32_t row[3]{}, pixel[3]{}, width = 0, height = 0;
				uint8_t* data[3]{};
				int64_t ns = 0;
				bool ok =
				    AImage_getWidth(raw, &width) == AMEDIA_OK && width == static_cast<int>(w) &&
				    AImage_getHeight(raw, &height) == AMEDIA_OK && height == static_cast<int>(h) &&
				    AImage_getTimestamp(raw, &ns) == AMEDIA_OK;
				for (int i = 0; ok && i < 3; ++i) {
					int len = 0;
					int pw = i ? (width + 1) / 2 : width, ph = i ? (height + 1) / 2 : height;
					ok = AImage_getPlaneData(raw, i, &data[i], &len) == AMEDIA_OK &&
					     AImage_getPlaneRowStride(raw, i, &row[i]) == AMEDIA_OK &&
					     AImage_getPlanePixelStride(raw, i, &pixel[i]) == AMEDIA_OK && row[i] > 0 &&
					     pixel[i] > 0 &&
					     len > int64_t(ph - 1) * row[i] + int64_t(pw - 1) * pixel[i];
				}
				if (ok && pixel[0] == 1 && pixel[1] == pixel[2] &&
				    libyuv::Android420ToARGB(data[0], row[0], data[1], row[1], data[2], row[2],
				                             pixel[1], bgra.data(), w * 4, w, h) == 0)
					callback_({bgra.data(), w, h, w * 4, ns / 1000, rotation_, front_});
			}
			std::unique_lock lock(wait_mutex_);
			wake_.wait_until(lock, due, [this] { return !IsRunning(); });
		}
	}

	Manager manager_{ACameraManager_create(), ACameraManager_delete};
	CameraCaptureConfig config_;
	CameraFrameCallback callback_;
	std::shared_ptr<std::atomic<bool>> running_ = std::make_shared<std::atomic<bool>>(false);
	mutable std::mutex mutex_;
	std::mutex wait_mutex_;
	std::condition_variable wake_;
	std::thread worker_;
	std::string error_;
	uint16_t rotation_ = 0;
	bool front_ = false;
	ACameraDevice* device_ = nullptr;
	ACameraCaptureSession* session_ = nullptr;
	AImageReader* reader_ = nullptr;
	ACaptureSessionOutputContainer* outputs_ = nullptr;
	ACaptureSessionOutput* output_ = nullptr;
	ACameraOutputTarget* target_ = nullptr;
	ACaptureRequest* request_ = nullptr;
};
} // namespace

std::vector<CameraDeviceInfo> EnumerateCameraDevices() {
	Manager manager(ACameraManager_create(), ACameraManager_delete);
	ACameraIdList* raw = nullptr;
	if (!manager || ACameraManager_getCameraIdList(manager.get(), &raw) != ACAMERA_OK || !raw)
		return {};
	std::unique_ptr<ACameraIdList, decltype(&ACameraManager_deleteCameraIdList)> ids(
	    raw, ACameraManager_deleteCameraIdList);
	std::vector<CameraDeviceInfo> result;
	for (int i = 0; i < ids->numCameras; ++i) {
		std::string id = ids->cameraIds[i];
		auto metadata = Characteristics(manager.get(), id.c_str());
		ACameraMetadata_const_entry entry{};
		std::string label = "Camera ";
		if (metadata &&
		    ACameraMetadata_getConstEntry(metadata.get(), ACAMERA_LENS_FACING, &entry) ==
		        ACAMERA_OK &&
		    entry.count) {
			if (entry.data.u8[0] == ACAMERA_LENS_FACING_FRONT)
				label = "Front camera ";
			if (entry.data.u8[0] == ACAMERA_LENS_FACING_BACK)
				label = "Back camera ";
		}
		result.push_back({id, label + id});
	}
	return result;
}

std::unique_ptr<CameraCapture>
CreateCameraCapture(CameraCaptureConfig config, CameraFrameCallback callback, std::string* error) {
	auto list = EnumerateCameraDevices();
	if (config.device_id.empty() && !list.empty())
		config.device_id = list.front().id;
	if (!callback || config.width == 0 || config.height == 0 || config.width > 8192 ||
	    config.height > 8192 || !config.frames_per_second || config.frames_per_second > 240 ||
	    std::none_of(list.begin(), list.end(),
	                 [&](const auto& d) { return d.id == config.device_id; })) {
		if (error)
			*error = "Invalid camera format or unknown Android camera";
		return {};
	}
	return std::make_unique<AndroidCamera>(std::move(config), std::move(callback));
}

std::unique_ptr<CameraCapture> CreateCameraCapture(CameraCaptureConfig config,
                                                   CameraFrameCallback callback) {
	return CreateCameraCapture(std::move(config), std::move(callback), nullptr);
}
} // namespace media_capture
