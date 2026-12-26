// Copyright (c) 2026 sunze
// SPDX-License-Identifier: Apache-2.0
#import <AVFoundation/AVFoundation.h>
#import <TargetConditionals.h>
#if TARGET_OS_OSX
#import <CoreGraphics/CoreGraphics.h>
#endif

#include <media_capture/camera_capture.h>
#include <media_capture/camera_device.h>
#include <media_capture/screen_capture.h>
#include <media_capture/screen_source.h>

#include <algorithm>
#include <chrono>
#include <utility>

@interface LKCFrameSink
    : NSObject <AVCaptureVideoDataOutputSampleBufferDelegate> {
  @public
	media_capture::CameraFrameCallback deliver;
}
@end

@implementation LKCFrameSink
- (void)captureOutput:(AVCaptureOutput *)output
    didOutputSampleBuffer:(CMSampleBufferRef)sample
           fromConnection:(AVCaptureConnection *)connection {
	CVPixelBufferRef image = CMSampleBufferGetImageBuffer(sample);
	if (!image ||
	    CVPixelBufferGetPixelFormatType(image) != kCVPixelFormatType_32BGRA ||
	    CVPixelBufferLockBaseAddress(image, kCVPixelBufferLock_ReadOnly) !=
	        kCVReturnSuccess)
		return;
	using namespace std::chrono;
	const auto timestamp =
	    duration_cast<microseconds>(steady_clock::now().time_since_epoch());
	try {
		deliver(
		    {static_cast<const uint8_t *>(CVPixelBufferGetBaseAddress(image)),
		     static_cast<uint32_t>(CVPixelBufferGetWidth(image)),
		     static_cast<uint32_t>(CVPixelBufferGetHeight(image)),
		     static_cast<uint32_t>(CVPixelBufferGetBytesPerRow(image)),
		     timestamp.count()});
	} catch (...) {
		// A client exception must not escape into AVFoundation.
	}
	CVPixelBufferUnlockBaseAddress(image, kCVPixelBufferLock_ReadOnly);
}
@end

namespace media_capture {
namespace {
NSArray<AVCaptureDevice *> *Cameras() {
	NSArray *types = @[ AVCaptureDeviceTypeBuiltInWideAngleCamera ];
#if TARGET_OS_OSX
	types = [types arrayByAddingObject:AVCaptureDeviceTypeExternalUnknown];
#endif
	return
	    [AVCaptureDeviceDiscoverySession
	        discoverySessionWithDeviceTypes:types
	                              mediaType:AVMediaTypeVideo
	                               position:AVCaptureDevicePositionUnspecified]
	        .devices;
}

class CaptureSession {
  public:
	bool Start(AVCaptureInput *input, AVCaptureSessionPreset preset,
	           CameraFrameCallback callback) {
		if (session_.running)
			return true;
		auto session = [AVCaptureSession new];
		if (!input || ![session canAddInput:input])
			return false;
		[session addInput:input];
		if (preset && [session canSetSessionPreset:preset])
			session.sessionPreset = preset;
		auto output = [AVCaptureVideoDataOutput new];
		output.alwaysDiscardsLateVideoFrames = YES;
		output.videoSettings = @{
			(id)kCVPixelBufferPixelFormatTypeKey : @(kCVPixelFormatType_32BGRA)
		};
		if (![session canAddOutput:output])
			return false;
		[session addOutput:output];
#if TARGET_OS_IOS
		auto connection = [output connectionWithMediaType:AVMediaTypeVideo];
		if (connection.isVideoOrientationSupported)
			connection.videoOrientation = AVCaptureVideoOrientationPortrait;
#endif
		sink_ = [LKCFrameSink new];
		sink_->deliver = std::move(callback);
		[output setSampleBufferDelegate:sink_ queue:queue_];
		output_ = output;
		session_ = session;
		[session startRunning];
		return session.running;
	}

	void Stop() noexcept {
		if (!session_)
			return;
		[output_ setSampleBufferDelegate:nil queue:nullptr];
		[session_ stopRunning];
		dispatch_sync(queue_, ^{
		              });
		sink_ = nil;
		output_ = nil;
		session_ = nil;
	}

	~CaptureSession() { Stop(); }
	bool Running() const { return session_.running; }

  private:
	dispatch_queue_t queue_ =
	    dispatch_queue_create("io.livekitcpp.video", DISPATCH_QUEUE_SERIAL);
	AVCaptureSession *session_ = nil;
	AVCaptureVideoDataOutput *output_ = nil;
	LKCFrameSink *sink_ = nil;
};

class AppleCamera final : public CameraCapture {
  public:
	AppleCamera(CameraCaptureConfig config, CameraFrameCallback callback)
	    : config_(std::move(config)), callback_(std::move(callback)) {}

	bool Start() override {
		@autoreleasepool {
			if (IsRunning())
				return true;
			auto devices = EnumerateCameraDevices();
			if (config_.device_id.empty() && !devices.empty())
				config_.device_id = devices.front().id;
			auto idString =
			    [NSString stringWithUTF8String:config_.device_id.c_str()];
			auto device = [AVCaptureDevice deviceWithUniqueID:idString];
			if (!device) {
				error_ = "Camera unavailable";
				return false;
			}
			NSError *error = nil;
			auto input = [AVCaptureDeviceInput deviceInputWithDevice:device
			                                                   error:&error];
			if (!input) {
				error_ = error.localizedDescription.UTF8String
				             ?: "Cannot open camera";
				return false;
			}
			const auto preset = config_.width <= 640
			                        ? AVCaptureSessionPreset640x480
			                        : AVCaptureSessionPreset1280x720;
			auto period =
			    std::chrono::microseconds(1000000 / config_.frames_per_second);
			if (!session_.Start(input, preset,
			                    [period, cb = callback_, next = int64_t{}](
			                        const CameraFrameView &view) mutable {
				                    if (view.timestamp_us >= next) {
					                    next =
					                        view.timestamp_us + period.count();
					                    cb(view);
				                    }
			                    })) {
				error_ = "Cannot start video capture";
				return false;
			}
			error_.clear();
			return true;
		}
	}

	bool SwitchDevice(std::string_view id) override {
		bool running = IsRunning();
		Stop();
		config_.device_id = id;
		return !running || Start();
	}
	void Stop() noexcept override { session_.Stop(); }
	bool IsRunning() const noexcept override { return session_.Running(); }
	std::string DeviceId() const override { return config_.device_id; }
	std::string LastError() const override { return error_; }

  private:
	CameraCaptureConfig config_;
	CameraFrameCallback callback_;
	std::string error_;
	CaptureSession session_;
};

#if TARGET_OS_OSX
class AppleScreen final : public ScreenCapture {
  public:
	AppleScreen(ScreenCaptureConfig config, ScreenFrameCallback callback,
	            CGDirectDisplayID display)
	    : config_(std::move(config)), callback_(std::move(callback)),
	      display_(display) {}
	bool Start() override {
		@autoreleasepool {
			auto input =
			    [[AVCaptureScreenInput alloc] initWithDisplayID:display_];
			input.minFrameDuration = CMTimeMake(1, config_.frames_per_second);
			input.capturesCursor = config_.include_cursor;
			return session_.Start(input, nil,
			                      [cb = callback_](const CameraFrameView &v) {
				                      cb({v.data, v.width, v.height,
				                          v.row_stride_bytes, v.timestamp_us});
			                      });
		}
	}
	void Stop() noexcept override { session_.Stop(); }
	bool IsRunning() const noexcept override { return session_.Running(); }
	std::string SourceId() const override { return config_.source_id; }
	std::string LastError() const override {
		return IsRunning() ? "" : "Display capture inactive";
	}

  private:
	ScreenCaptureConfig config_;
	ScreenFrameCallback callback_;
	CGDirectDisplayID display_;
	CaptureSession session_;
};
#endif
} // namespace

std::vector<CameraDeviceInfo> EnumerateCameraDevices() {
	@autoreleasepool {
		std::vector<CameraDeviceInfo> result;
		for (AVCaptureDevice *device in Cameras()) {
			std::string label = device.localizedName.UTF8String;
			if (device.position == AVCaptureDevicePositionFront)
				result.insert(result.begin(),
				              {device.uniqueID.UTF8String, "Front " + label});
			else
				result.push_back({device.uniqueID.UTF8String, "Back " + label});
		}
		return result;
	}
}

std::unique_ptr<CameraCapture> CreateCameraCapture(CameraCaptureConfig config,
                                                   CameraFrameCallback callback,
                                                   std::string *error) {
	if (!callback || !config.width || !config.height ||
	    !config.frames_per_second) {
		if (error)
			*error = "Invalid camera configuration";
		return {};
	}
	return std::make_unique<AppleCamera>(std::move(config),
	                                     std::move(callback));
}
std::unique_ptr<CameraCapture>
CreateCameraCapture(CameraCaptureConfig config, CameraFrameCallback callback) {
	return CreateCameraCapture(std::move(config), std::move(callback), nullptr);
}

std::vector<ScreenSourceInfo> EnumerateScreenSources() {
	std::vector<ScreenSourceInfo> result;
#if TARGET_OS_OSX
	CGDirectDisplayID displays[32];
	uint32_t count = 0;
	if (CGGetActiveDisplayList(32, displays, &count) == kCGErrorSuccess) {
		for (uint32_t i = 0; i < count; ++i) {
			auto bounds = CGDisplayBounds(displays[i]);
			result.push_back(
			    {std::to_string(displays[i]),
			     "Display " + std::to_string(i + 1), ScreenSourceKind::Monitor,
			     int32_t(bounds.origin.x), int32_t(bounds.origin.y),
			     uint32_t(bounds.size.width), uint32_t(bounds.size.height)});
		}
	}
#endif
	return result;
}

std::unique_ptr<ScreenCapture>
CreateScreenCapture(ScreenCaptureConfig config, ScreenFrameCallback callback) {
#if TARGET_OS_OSX
	if (callback && config.frames_per_second) {
		for (const auto &source : EnumerateScreenSources()) {
			if (source.id == config.source_id || config.source_id.empty()) {
				config.source_id = source.id;
				return std::make_unique<AppleScreen>(
				    std::move(config), std::move(callback),
				    static_cast<CGDirectDisplayID>(std::stoul(source.id)));
			}
		}
	}
#endif
	// Publishing an iOS display requires an embedding app's ReplayKit broadcast
	// extension.
	return {};
}
} // namespace media_capture
