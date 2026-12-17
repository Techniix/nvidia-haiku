/*
 * "nvk": a Media Kit video back end (Renga's <VideoAcceleration.h>) that
 * decodes on NVIDIA GPUs through NVK's Vulkan Video.
 *
 * FFmpeg does the work: libavcodec's decoders with the Vulkan hwaccel parse
 * the packets and record the decode on NVK's video queue, as on Linux with
 * NVK; each picture is then copied to an NV12 (8-bit) or P010 (10-bit)
 * frame in memory, which is what the interface hands out. Zero-copy
 * presentation of the Vulkan images waits for R-1/R-12.
 *
 * It offers a codec only if NVK enabled its decode extension on the device
 * (H.264 today, behind "Hardware video decoding" in the Graphics
 * preferences); otherwise instantiate_video_accelerator() finds no device.
 * There is no encoder: NVK has no Vulkan Video encode.
 *
 * Copyright 2026, Quasar contributors. MIT licence.
 */

#include <media/VideoAcceleration.h>

#include <cstdio>
#include <cstring>
#include <new>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/hwcontext.h>
#include <libavutil/hwcontext_vulkan.h>
#include <libavutil/imgutils.h>
}

using namespace BPrivate;


namespace {

static const uint32 kNvidiaVendorId = 0x10de;
// NVDEC's limits for H.264 and H.265 on every GPU NVK supports.
static const int32 kMaxSize = 4096;


bool
HasExtension(const AVVulkanDeviceContext *vk, const char *name)
{
	for (int i = 0; i < vk->nb_enabled_dev_extensions; i++) {
		if (strcmp(vk->enabled_dev_extensions[i], name) == 0)
			return true;
	}
	return false;
}


AVCodecID
CodecFor(VideoAccelProfile profile)
{
	switch (profile) {
		case B_VIDEO_ACCEL_H264_CONSTRAINED_BASELINE:
		case B_VIDEO_ACCEL_H264_MAIN:
		case B_VIDEO_ACCEL_H264_HIGH:
			return AV_CODEC_ID_H264;
		case B_VIDEO_ACCEL_HEVC_MAIN:
		case B_VIDEO_ACCEL_HEVC_MAIN10:
			return AV_CODEC_ID_HEVC;
		default:
			return AV_CODEC_ID_NONE;
	}
}


status_t
FromAvError(int error)
{
	if (error == AVERROR(EAGAIN))
		return B_WOULD_BLOCK;
	if (error == AVERROR_EOF)
		return B_LAST_BUFFER_ERROR;
	if (error == AVERROR(ENOMEM))
		return B_NO_MEMORY;
	if (error == AVERROR_INVALIDDATA)
		return B_BAD_DATA;
	return B_ERROR;
}


AVPixelFormat
PickVulkan(AVCodecContext *, const AVPixelFormat *formats)
{
	for (const AVPixelFormat *f = formats; *f != AV_PIX_FMT_NONE; f++) {
		if (*f == AV_PIX_FMT_VULKAN)
			return *f;
	}
	// No software fallback inside a hardware back end: the plug-in falls
	// back to its own decoder when CreateDecoder() fails or decoding does.
	return AV_PIX_FMT_NONE;
}


class NvkVideoDecoder : public VideoAccelDecoder {
public:
	NvkVideoDecoder()
		:
		fContext(nullptr),
		fPacket(av_packet_alloc()),
		fFrame(av_frame_alloc())
	{
	}

	~NvkVideoDecoder() override
	{
		avcodec_free_context(&fContext);
		av_packet_free(&fPacket);
		av_frame_free(&fFrame);
	}

	status_t Init(AVBufferRef *device, const VideoAccelDecoderSetup &setup)
	{
		if (fPacket == nullptr || fFrame == nullptr)
			return B_NO_MEMORY;
		const AVCodec *codec = avcodec_find_decoder(CodecFor(setup.profile));
		if (codec == nullptr)
			return B_NOT_SUPPORTED;
		fContext = avcodec_alloc_context3(codec);
		if (fContext == nullptr)
			return B_NO_MEMORY;
		fContext->hw_device_ctx = av_buffer_ref(device);
		if (fContext->hw_device_ctx == nullptr)
			return B_NO_MEMORY;
		fContext->get_format = PickVulkan;
		fContext->width = setup.width;
		fContext->height = setup.height;
		// Media Kit times are microseconds.
		fContext->pkt_timebase = AVRational{1, 1000000};
		if (setup.surfaces > 0)
			fContext->extra_hw_frames = setup.surfaces;
		if (setup.extradata != nullptr && setup.extradataSize > 0) {
			fContext->extradata = (uint8_t *)av_mallocz(setup.extradataSize
				+ AV_INPUT_BUFFER_PADDING_SIZE);
			if (fContext->extradata == nullptr)
				return B_NO_MEMORY;
			memcpy(fContext->extradata, setup.extradata, setup.extradataSize);
			fContext->extradata_size = (int)setup.extradataSize;
		}
		int result = avcodec_open2(fContext, codec, nullptr);
		return result < 0 ? FromAvError(result) : B_OK;
	}

	status_t SendPacket(const void *data, size_t size, bigtime_t timestamp,
		bool keyFrame) override
	{
		if (data == nullptr)
			return FromAvError(avcodec_send_packet(fContext, nullptr));
		if (size > (size_t)INT32_MAX - AV_INPUT_BUFFER_PADDING_SIZE)
			return B_BAD_VALUE;
		av_packet_unref(fPacket);
		if (av_new_packet(fPacket, (int)size) < 0)
			return B_NO_MEMORY;
		memcpy(fPacket->data, data, size);
		fPacket->pts = timestamp;
		fPacket->dts = AV_NOPTS_VALUE;
		if (keyFrame)
			fPacket->flags |= AV_PKT_FLAG_KEY;
		int result = avcodec_send_packet(fContext, fPacket);
		av_packet_unref(fPacket);
		return result < 0 ? FromAvError(result) : B_OK;
	}

	status_t ReceiveSurface(VideoAccelSurface *surface) override
	{
		if (surface == nullptr)
			return B_BAD_VALUE;
		int result = avcodec_receive_frame(fContext, fFrame);
		if (result < 0)
			return FromAvError(result);

		AVFrame *picture = av_frame_alloc();
		if (picture == nullptr) {
			av_frame_unref(fFrame);
			return B_NO_MEMORY;
		}
		const bool tenBit = fContext->sw_pix_fmt == AV_PIX_FMT_P010LE
			|| fContext->sw_pix_fmt == AV_PIX_FMT_YUV420P10LE;
		picture->format = tenBit ? AV_PIX_FMT_P010LE : AV_PIX_FMT_NV12;
		// The GPU's picture to memory (waits for the decode).
		result = av_hwframe_transfer_data(picture, fFrame, 0);
		if (result >= 0)
			result = av_frame_copy_props(picture, fFrame);
		av_frame_unref(fFrame);
		if (result < 0) {
			av_frame_free(&picture);
			return FromAvError(result);
		}

		*surface = {};
		surface->width = picture->width;
		surface->height = picture->height;
		surface->format = tenBit ? B_VIDEO_ACCEL_P010 : B_VIDEO_ACCEL_NV12;
		for (int plane = 0; plane < 2; plane++) {
			surface->planes[plane] = picture->data[plane];
			surface->bytesPerRow[plane] = picture->linesize[plane];
		}
		surface->area = -1;
		surface->timestamp = picture->best_effort_timestamp != AV_NOPTS_VALUE
			? picture->best_effort_timestamp : picture->pts;
		surface->keyFrame = (picture->flags & AV_FRAME_FLAG_KEY) != 0;
		surface->backend = picture;
		return B_OK;
	}

	void ReleaseSurface(VideoAccelSurface *surface) override
	{
		if (surface == nullptr || surface->backend == nullptr)
			return;
		AVFrame *picture = (AVFrame *)surface->backend;
		av_frame_free(&picture);
		surface->backend = nullptr;
	}

	void Reset() override
	{
		avcodec_flush_buffers(fContext);
	}

	const char *BackendName() const override
	{
		return "nvk";
	}

private:
	AVCodecContext *fContext;
	AVPacket *fPacket;
	AVFrame *fFrame;
};


class NvkVideoAccelerator : public VideoAccelerator {
public:
	NvkVideoAccelerator()
		:
		fDevice(nullptr),
		fCapabilityCount(0)
	{
		fDeviceName[0] = '\0';
	}

	~NvkVideoAccelerator() override
	{
		av_buffer_unref(&fDevice);
	}

	// False if there is no NVIDIA GPU with Vulkan Video decode.
	bool Init()
	{
		// FFmpeg picks the first device whose name contains the string.
		if (av_hwdevice_ctx_create(&fDevice, AV_HWDEVICE_TYPE_VULKAN, "NVIDIA",
				nullptr, 0) < 0)
			return false;
		AVHWDeviceContext *hw = (AVHWDeviceContext *)fDevice->data;
		AVVulkanDeviceContext *vk = (AVVulkanDeviceContext *)hw->hwctx;

		PFN_vkGetPhysicalDeviceProperties getProperties
			= (PFN_vkGetPhysicalDeviceProperties)vk->get_proc_addr(vk->inst,
				"vkGetPhysicalDeviceProperties");
		if (getProperties == nullptr)
			return false;
		VkPhysicalDeviceProperties properties;
		getProperties(vk->phys_dev, &properties);
		if (properties.vendorID != kNvidiaVendorId)
			return false;
		strlcpy(fDeviceName, properties.deviceName, sizeof(fDeviceName));

		if (vk->queue_family_decode_index < 0 || vk->nb_decode_queues <= 0)
			return false;
		if (HasExtension(vk, "VK_KHR_video_decode_h264")) {
			Add(B_VIDEO_ACCEL_H264_CONSTRAINED_BASELINE, B_VIDEO_ACCEL_NV12);
			Add(B_VIDEO_ACCEL_H264_MAIN, B_VIDEO_ACCEL_NV12);
			Add(B_VIDEO_ACCEL_H264_HIGH, B_VIDEO_ACCEL_NV12);
		}
		if (HasExtension(vk, "VK_KHR_video_decode_h265")) {
			Add(B_VIDEO_ACCEL_HEVC_MAIN, B_VIDEO_ACCEL_NV12);
			Add(B_VIDEO_ACCEL_HEVC_MAIN10, B_VIDEO_ACCEL_P010);
		}
		return fCapabilityCount > 0;
	}

	const char *Name() const override { return "nvk"; }
	const char *DeviceName() const override { return fDeviceName; }
	bool IsHardware() const override { return true; }

	int32 CountCapabilities() const override { return fCapabilityCount; }

	const VideoAccelCapability *CapabilityAt(int32 index) const override
	{
		if (index < 0 || index >= fCapabilityCount)
			return nullptr;
		return &fCapabilities[index];
	}

	status_t CreateDecoder(const VideoAccelDecoderSetup &setup,
		VideoAccelDecoder **_decoder) override
	{
		if (_decoder == nullptr)
			return B_BAD_VALUE;
		if (!Supports(setup.profile, B_VIDEO_ACCEL_DECODE, setup.width,
				setup.height))
			return B_NOT_SUPPORTED;
		NvkVideoDecoder *decoder = new(std::nothrow) NvkVideoDecoder;
		if (decoder == nullptr)
			return B_NO_MEMORY;
		status_t status = decoder->Init(fDevice, setup);
		if (status != B_OK) {
			delete decoder;
			return status;
		}
		*_decoder = decoder;
		return B_OK;
	}

	status_t CreateEncoder(const VideoAccelEncoderSetup &,
		VideoAccelEncoder **) override
	{
		return B_NOT_SUPPORTED;
	}

private:
	void Add(VideoAccelProfile profile, VideoAccelFormat format)
	{
		if (fCapabilityCount >= (int32)(sizeof(fCapabilities)
				/ sizeof(fCapabilities[0])))
			return;
		fCapabilities[fCapabilityCount++] = VideoAccelCapability{profile,
			B_VIDEO_ACCEL_DECODE, kMaxSize, kMaxSize, (uint32)format};
	}

	AVBufferRef *fDevice;
	char fDeviceName[VK_MAX_PHYSICAL_DEVICE_NAME_SIZE];
	VideoAccelCapability fCapabilities[8];
	int32 fCapabilityCount;
};

}	// namespace


extern "C" __attribute__((visibility("default"))) VideoAccelerator *
instantiate_video_accelerator(uint32 version)
{
	if (version != B_VIDEO_ACCELERATION_VERSION)
		return nullptr;
	NvkVideoAccelerator *accelerator = new(std::nothrow) NvkVideoAccelerator;
	if (accelerator == nullptr)
		return nullptr;
	if (!accelerator->Init()) {
		delete accelerator;
		return nullptr;
	}
	return accelerator;
}
