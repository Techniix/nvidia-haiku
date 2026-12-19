#pragma once

/*
 * Several displays on one GPU: the accelerant half of Renga's
 * <add-ons/graphics/MultiHead.h> (version 2, Renga a55e2329, which is
 * R-19 as accepted), on NVKMS.
 *
 * Numbering. The table's numbers are display outputs (NVKMS dpys):
 *  - output 0 is the display the classic hooks drive (the accelerant's
 *    first connected dpy, on hardware head 0). Everything about output 0
 *    except its description is answered by the classic code in
 *    Accelerant.cpp, so the two never disagree;
 *  - outputs 1.. are the GPU's other dpys, in NVKMS's order. A connector
 *    keeps its number while the accelerant is loaded.
 * Hardware heads are chosen when an output is enabled: the lowest head the
 * dpy can use (NVKMS's headMask) that no other enabled output holds. The
 * classic head (0) is reserved for output 0, so the classic hooks can always
 * turn output 0 back on. <GpuPresent.h>'s head arguments are output
 * numbers; NvPresent maps them through HwHeadOf()/OutputOf().
 *
 * set_configuration() (version 2) is one NVKMS SET_MODE over every hardware
 * head: NVKMS validates the whole configuration (shared display bandwidth,
 * IMP) and applies it or nothing. TEST_ONLY is the same request with commit
 * false and no surfaces. Output 0 takes part like any other output; its new
 * frame buffer and mode are handed to the classic code (Context::adopt-
 * Classic) so the classic hooks stay in step. Mirrors scan out their
 * source's surface on their own head.
 *
 *  - DisplayPort MST displays (NVKMS's dynamic dpys, not in validDpys) get
 *    numbers after the static outputs, when first seen (at load, or in
 *    count_outputs() after a hot-plug event); an unplugged one keeps its
 *    number, reads as not connected, and is reused for a display at the
 *    same DP address.
 *
 * B_OUTPUT_CONFIG_ALLOW_VRR allows G-SYNC
 * and Adaptive-Sync on the output's head at mode-set time (R-7); flips
 * with B_GPU_FLIP_VRR then refresh variably. Output 0 driven through the
 * classic hooks alone keeps a fixed refresh rate.
 *
 * Threads: every hook runs in app_server's thread that called it. HwHeadOf()
 * and OutputOf() are also called from NvPresent's event thread and read only
 * atomics. Hotplug() is called from that thread and only writes the
 * eventfd.
 */

#include <stdint.h>

// No head / no output, in the output <-> hardware head mapping.
static const uint32_t kNvNoHead = ~(uint32_t)0;

// <add-ons/graphics/MultiHead.h> version 2 (set_configuration()) is in
// Renga's development headers on every image from 2026.12.05-batch17 on,
// which tools/renga-setup.sh requires.
#include <Accelerant.h>
#include <add-ons/graphics/MultiHead.h>
#if B_MULTI_HEAD_VERSION < 2
#	error "Quasar needs MultiHead.h version 2 or later (Renga image 2026.12.05-batch17)"
#endif

#include <atomic>
#include <memory>
#include <string>
#include <vector>

#include <Accelerant.h>
#include <add-ons/graphics/MultiHead.h>
#include <add-ons/graphics/GpuPresent.h>	// gpu_buffer_desc

#include <NvRmDevice.h>
#include <NvKmsApi.h>
#include <NvKmsDevice.h>

#include "NvKmsBitmap.h"
#include "NvDdc.h"


class NvMultiHead {
public:
	struct Context {
		NvRmDevice *rmDev;
		NvKmsApi *kms;
		NvKmsDevice *kmsDev;
		NvKmsDispHandle disp;
		int devFd;				// the GPU device, for DDC/CI over its I2C buses
		NVDpyId classicDpy;		// output 0
		NvU32 classicHwHead;	// its hardware head (0)
		// set_configuration() changed output 0: mode nullptr turned it off,
		// otherwise the classic code adopts mode and frame buffer (and puts
		// its cursor back, which a modeset clears).
		void (*adoptClassic)(const NvKmsMode *mode, NvKmsBitmap &&frameBuffer);
		// The classic code's current frame buffer, for mirrors of output 0
		// and for set_configuration() keeping output 0's buffer.
		const NvKmsBitmap *(*classicFrameBuffer)();
	};

	static const uint32 kNoHead = kNvNoHead;

	explicit NvMultiHead(const Context &context);
	~NvMultiHead();

	NvMultiHead(const NvMultiHead &) = delete;
	NvMultiHead &operator=(const NvMultiHead &) = delete;

	uint32 Count() const {return fCount.load(std::memory_order_acquire);}
	// app_server's thread, before it reads the outputs (count_outputs):
	// after a hot-plug event, adds DisplayPort MST displays that appeared.
	void Refresh();
	uint32 HardwareHeadCount() const;
	// The classic hooks set a mode: output 0 is on the classic head again.
	void ClassicModeSet();

	// Version 2: all outputs at once, all or nothing.
	status_t SetConfiguration(const multi_head_config *configs, uint32 count,
		uint32 flags);

	// Every output, 0 included.
	status_t GetInfo(uint32 output, multi_head_info *info);
	status_t GetEdid(uint32 output, void *data, size_t *_size);

	// Outputs 1.. only; output 0 goes to the classic hooks.
	uint32 ModeCount(uint32 output);
	status_t GetModeList(uint32 output, display_mode *modes);
	status_t SetMode(uint32 output, const display_mode *mode);
	status_t GetMode(uint32 output, display_mode *mode);
	status_t GetFrameBufferConfig(uint32 output, frame_buffer_config *config);
	status_t SetDpms(uint32 output, uint32 dpmsFlags);
	status_t MoveCursor(uint32 output, int32 x, int32 y);
	status_t ShowCursor(uint32 output, bool visible);

	// Gamma (R-11), every output, 0 included: size entries per channel
	// (2 to kMaxGammaSize), 16-bit, for evenly spaced inputs from black to
	// white. Resampled to NVKMS's 1024-entry output LUT, as nvidia-drm's
	// legacy gamma is, and applied at the next vblank if the output is on;
	// kept for its next mode set otherwise. red nullptr: no ramp (identity).
	// Not in any hook table yet: Renga's MultiHead.h has no call for it
	// (R-11, batch 20), so gamma_size stays 0 until it does.
	static const uint32 kMaxGammaSize = 4096;
	status_t SetGamma(uint32 output, const uint16 *red, const uint16 *green,
		const uint16 *blue, uint32 size);
	// The output's ramp for a SET_MODE or SET_LUT request on its head. A
	// head NVKMS hands to another output keeps the old output's LUT, so
	// every mode set says which one it wants.
	void FillLut(uint32 output, NvKmsSetLutCommonParams &lut) const;

	// HDR output (R-15), every output, 0 included. metadata nullptr: SDR, no
	// HDR infoframe and the display's default colorimetry. Otherwise the HDR
	// static metadata infoframe (CTA-861.3, type 1) with eotf ST 2084 (PQ) or
	// HLG, and BT.2100 colorimetry. The driver converts nothing: whoever turns
	// it on scans out content already encoded for that EOTF in BT.2020, as
	// compositors on Linux do when nvidia-drm sets these NVKMS fields. NVKMS
	// chooses the bits per colour (10 where the display and link allow).
	// B_NOT_SUPPORTED if the display reports no HDR support. Applied by a
	// flip on the output's head if it is on; kept for its next mode set
	// otherwise. Not in any hook table yet: Renga's MultiHead.h has no call
	// for it (R-15, batch 20).
	status_t SetHdr(uint32 output, const NvKmsHDRStaticMetadata *metadata,
		NvKmsInfoFrameEOTF eotf);
	// The display on the output says it can show HDR (its EDID's HDR static
	// metadata block, as NVKMS reads it).
	bool SupportsHdr(uint32 output);
	// The output's HDR state for a SET_MODE request on its head. A display
	// that cannot show HDR (another one plugged in since SetHdr()) gets SDR,
	// since NVKMS refuses the whole mode set otherwise; the setting is kept.
	void FillHdr(uint32 output, NvKmsFlipCommonParams &flip);

	// Brightness over DDC/CI (R-15), every output, 0 included: the display
	// whose EDID matches the output's, found on RM's I2C buses (NvDdc). Each
	// output keeps its own search result and command pacing. Only output 0
	// is in a hook table (B_GET_BRIGHTNESS/B_SET_BRIGHTNESS, behind the
	// ddc_brightness setting); the others wait for a per-output call in
	// MultiHead.h.
	status_t Brightness(uint32 output, bool set, float &value);

	// The classic hooks changed the cursor image or hot spot: show the new
	// one on every output 1.. that shows a cursor. surface 0: no image.
	void SetCursorImage(NvKmsSurfaceHandle surface, int32 hotX, int32 hotY);

	// The memory output 1.. scans out, for NvPresent's export_scanout (0:
	// none). desc is filled as for the classic frame buffer.
	NvHandle ScanoutMemory(uint32 output, gpu_buffer_desc *desc);
	// The NVKMS surface of an output's frame buffer and its size, 0 for
	// output 0 (the classic display's, which the accelerant keeps) or none.
	NvKmsSurfaceHandle FrameBufferSurface(uint32 output, uint32 *width,
		uint32 *height);

	// Output <-> hardware head, for <GpuPresent.h>. kNoHead when the output
	// is off (or the head drives no output).
	uint32 HwHeadOf(uint32 output) const;
	uint32 OutputOf(uint32 hwHead) const;

	// Hot-plug: event_fd() is readable after NVKMS reported a dpy change.
	int EventFd() const {return fEventFd;}
	void Hotplug();

private:
	struct HdrState {
		NvKmsInfoFrameEOTF eotf;
		NvKmsHDRStaticMetadata metadata;
	};
	static void FillHdrParams(const HdrState *hdr, NvKmsFlipCommonParams &flip);

	struct Output {
		NVDpyId dpy;
		// A DisplayPort MST display (NVKMS dynamic dpy). Its dpy id can go
		// away on unplug; the output keeps its number and is reused for a
		// display at the same DP address (dpAddress).
		bool dynamic = false;
		std::string dpAddress;
		NvU32 headMask = 0;			// heads that can drive it
		std::atomic<uint32> hwHead {kNoHead};
		std::vector<NvKmsMode> modes;
		std::atomic<bool> modesValid {false};	// cleared by Hotplug()
		NvKmsMode mode {};			// hVisible 0: off
		NvKmsBitmap frameBuffer, oldFrameBuffer;
		uint32 mirrorOf = B_NO_SOURCE_OUTPUT;	// scans out that output's buffer
		bool dpmsOff = false;
		bool cursorVisible = false;
		int32 cursorX = 0, cursorY = 0;
		std::unique_ptr<NvKmsLutRamps> gamma;	// nullptr: identity
		std::unique_ptr<HdrState> hdr;			// nullptr: SDR
		std::unique_ptr<NvDdc> ddc;				// created at first use
	};

	Output *Extra(uint32 output);	// outputs 1.., else throws EINVAL
	uint32 OutputIndex(const Output &out) const;
	void LoadModes(Output &out);
	bool ValidateMode(const Output &out, const NvKmsMode &mode);
	uint32 PickHwHead(const Output &out) const;
	const NvKmsBitmap *FrameBufferOf(uint32 output) const;
	void SubmitMode(Output &out, uint32 hwHead, const NvKmsMode *mode,
		const NvKmsBitmap *frameBuffer);
	void ApplyCursor(Output &out);
	void QueryDynamic(NVDpyId dpy, NvKmsQueryDpyDynamicDataReply &reply);
	void ScanDynamicDpys();
	bool HasDpy(NVDpyId dpy) const;

	// Outputs never move: fOutputs is reserved to kMaxOutputs, and fCount
	// is published after an output is complete, so NvPresent's event thread
	// can read HwHeadOf()/OutputOf() while app_server's thread adds MST
	// outputs.
	static const uint32 kMaxOutputs = 32;
	std::atomic<uint32> fCount {0};
	std::atomic<bool> fRescan {false};

	Context fContext;
	std::vector<std::unique_ptr<Output>> fOutputs;
	int fEventFd = -1;

	NvKmsSurfaceHandle fCursorSurface = 0;
	int32 fCursorHotX = 0, fCursorHotY = 0;
};

// The accelerant's table (nullptr for clones), for calls no hook table
// carries yet (SetGamma) and for tests.
NvMultiHead *NvAccelerantMultiHead();

