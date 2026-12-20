#include <jni.h>
#include <livekit/capi/livekit.h>
extern "C" JNIEXPORT jboolean JNICALL Java_io_livekit_client_AndroidSmoke_hasFrame(JNIEnv*, jclass,
                                                                                   jlong source) {
	uint32_t width = 0, height = 0;
	return lk_video_source_dimensions(reinterpret_cast<const lk_video_source_t*>(source), &width,
	                                  &height) == LK_STATUS_OK &&
	       width == 320 && height == 240;
}
