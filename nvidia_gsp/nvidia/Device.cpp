#include "Device.h"

#include <PCI.h>

extern "C" {
#include <os-interface.h>
}

#include "Driver.h"
#include "os-haiku-misc.h"


#define CHECK_RET(err) {status_t _err = (err); if (_err < B_OK) return _err;}

#define PCI_VENDOR_ID_NVIDIA 0x10DE


const device_hooks gNvHaikuDeviceClass = GetDevfsNodeClass<NvHaikuDriver, NvHaikuDevice, NvHaikuDeviceHandle>();


status_t NvHaikuDevice::Probe(ObjectDeleter<NvHaikuDevice> &outDevice, const pci_info &pciInfo)
{
	if (!(
		pciInfo.vendor_id == PCI_VENDOR_ID_NVIDIA &&
		pciInfo.class_base == PCI_display && (
			pciInfo.class_sub == PCI_vga ||
			pciInfo.class_sub == PCI_3d
		)
	))
		return ENODEV;

	dprintf("nvidia_gsp:   %02x.%02x.%02x: %04x.%04x\n",
		pciInfo.bus,
		pciInfo.device,
		pciInfo.function,
		pciInfo.vendor_id,
		pciInfo.device_id
	);

	ObjectDeleter<NvHaikuDevice> device(new(std::nothrow) NvHaikuDevice());
	if (!device.IsSet())
		return B_NO_MEMORY;

	CHECK_RET(device->Init(pciInfo));

	outDevice.SetTo(device.Detach());
	return B_OK;
}

NvHaikuDevice::NvHaikuDevice()
{
	NV_HAIKU_TRACE("+NvHaikuDevice()\n");
}

NvHaikuDevice::~NvHaikuDevice()
{
	NV_HAIKU_TRACE("-NvHaikuDevice()\n");

	nv_state_t *nv = Nv();

	if (fInitSoftware) {
		NV_HAIKU_TRACE("rm_free_private_state()\n");
		rm_free_private_state(nullptr, nv);
		fInitSoftware = false;
	}
}

status_t NvHaikuDevice::Init(const pci_info &pciInfo)
{
	nv_state_t *nv = Nv();

	nv->pci_info.domain    = 0;
	nv->pci_info.bus       = pciInfo.bus;
	nv->pci_info.slot      = pciInfo.device;
	nv->pci_info.function  = pciInfo.function;
	nv->pci_info.vendor_id = pciInfo.vendor_id;
	nv->pci_info.device_id = pciInfo.device_id;
	nv->subsystem_id       = pciInfo.u.h0.subsystem_id;
	nv->subsystem_vendor   = pciInfo.u.h0.subsystem_vendor_id;

	nv->handle = os_pci_init_handle(0, pciInfo.bus, pciInfo.device, pciInfo.function, nullptr, nullptr);

  nv->regs = &nv->bars[NV_GPU_BAR_INDEX_REGS];
  nv->fb   = &nv->bars[NV_GPU_BAR_INDEX_FB];

	uint32 curNvBar = 0;
	for (uint32 bar = 0; bar < 6; bar++) {
		uint32 curBar = bar;
		uint64 physAdr = pciInfo.u.h0.base_registers[bar];
		uint64 size    = pciInfo.u.h0.base_register_sizes[bar];
		if ((pciInfo.u.h0.base_register_flags[bar] & PCI_address_type) == PCI_address_type_64) {
			bar++;
			physAdr |= (uint64)pciInfo.u.h0.base_registers[bar] << 32;
			size    |= (uint64)pciInfo.u.h0.base_register_sizes[bar] << 32;
		}

		if (size > 0 && curNvBar < NV_GPU_NUM_BARS) {
			nv->bars[curNvBar].offset = NVRM_PCICFG_BAR_OFFSET(curBar);
			nv->bars[curNvBar].cpu_address = physAdr;
			nv->bars[curNvBar].size = size;
			curNvBar++;
		}

		dprintf("nvidia_gsp:     BAR[%" B_PRIu32 "]: %#" B_PRIx64 ", %#" B_PRIx64 "\n",
			curBar,
			physAdr,
			size
		);
	}

	if (!rm_init_private_state(nullptr, nv))
		return B_ERROR;

	fInitSoftware = true;

	rm_set_rm_firmware_requested(nullptr, nv);


	return B_OK;
}

// RM's own test for a GPU whose GSP is still running (kgspIsWpr2Up_TU102,
// used from Turing to Blackwell): the upper bound of the second write-
// protected region, NV_PFB_PRI_MMU_WPR2_ADDR_HI bits 31:4, is set by the
// GSP boot and cleared by a reset. RM refuses to boot GSP while it is set
// ("unexpected WPR2 already up").
static const phys_addr_t kWpr2AddrHi = 0x001FA828;

// PCI Express capability registers (PCIe base specification).
static const uint8 kPcieDevCap = 0x04, kPcieDevCtl = 0x08, kPcieDevStatus = 0x0a,
	kPcieLinkCtl = 0x10, kPcieDevCtl2 = 0x28;
static const uint32 kPcieDevCapFlr = 1u << 28;
static const uint16 kPcieDevCtlInitiateFlr = 1u << 15;
static const uint16 kPcieDevStatusTransactionsPending = 1u << 5;


/*!	True when the GPU's GSP looks like it is still running from an earlier
	boot (or an earlier load of the driver): reads one register through a
	temporary mapping of BAR 0. False when it cannot tell.
*/
bool NvHaikuDevice::GspLeftRunning()
{
	nv_state_t *nv = Nv();
	if (nv->regs == nullptr || nv->regs->size <= kWpr2AddrHi)
		return false;
	const phys_addr_t page = (nv->regs->cpu_address + kWpr2AddrHi)
		& ~(phys_addr_t)(B_PAGE_SIZE - 1);
	void *address = nullptr;
	area_id area = map_physical_memory("nvidia_gsp WPR2 check", page,
		B_PAGE_SIZE, B_ANY_KERNEL_ADDRESS | B_UNCACHED_MEMORY,
		B_KERNEL_READ_AREA, &address);
	if (area < B_OK)
		return false;
	const uint32 value = *(volatile uint32*)((uint8*)address
		+ ((nv->regs->cpu_address + kWpr2AddrHi) - page));
	delete_area(area);
	// All ones: the GPU does not answer on the bus at all.
	return value != 0xffffffff && (value >> 4) != 0;
}


/*!	A function-level reset of the GPU (PCIe), with its configuration space
	saved and restored around it, as Linux's pcie_reset_flr() and RM's
	os_pci_trigger_flr() do. Used only when the GPU's GSP was left running
	(M-42: a GPU that kept its state across a warm reboot).
*/
status_t NvHaikuDevice::FunctionLevelReset()
{
	nv_state_t *nv = Nv();
	pci_module_info &pci = NvHaikuDriver::Instance().PCI();
	const uint8 bus = nv->pci_info.bus, dev = nv->pci_info.slot,
		func = nv->pci_info.function;

	uint8 cap = 0;
	if (pci.find_pci_capability(bus, dev, func, PCI_cap_id_pcie, &cap) != B_OK
		|| cap == 0)
		return B_NOT_SUPPORTED;
	if ((pci.read_pci_config(bus, dev, func, cap + kPcieDevCap, 4)
			& kPcieDevCapFlr) == 0)
		return B_NOT_SUPPORTED;

	// Stop the GPU's own memory accesses first, and give pending ones up
	// to 100 ms to finish.
	uint32 header[16];
	for (uint32 i = 0; i < 16; i++)
		header[i] = pci.read_pci_config(bus, dev, func, i * 4, 4);
	const uint16 devCtl = pci.read_pci_config(bus, dev, func, cap + kPcieDevCtl, 2);
	const uint16 linkCtl = pci.read_pci_config(bus, dev, func, cap + kPcieLinkCtl, 2);
	const uint16 devCtl2 = pci.read_pci_config(bus, dev, func, cap + kPcieDevCtl2, 2);
	pci.write_pci_config(bus, dev, func, PCI_command, 2,
		header[PCI_command / 4] & 0xffff & ~(uint32)PCI_command_master);
	for (int i = 0; i < 10; i++) {
		if ((pci.read_pci_config(bus, dev, func, cap + kPcieDevStatus, 2)
				& kPcieDevStatusTransactionsPending) == 0)
			break;
		snooze(10000);
	}

	pci.write_pci_config(bus, dev, func, cap + kPcieDevCtl, 2,
		devCtl | kPcieDevCtlInitiateFlr);
	// The specification gives the function 100 ms to come back.
	snooze(100000);
	for (int i = 0; i < 10 && (pci.read_pci_config(bus, dev, func, PCI_vendor_id, 2)
			== 0xffff); i++) {
		snooze(100000);
	}

	// Back as it was: the PCIe controls, then the header with the BARs,
	// the command register last.
	pci.write_pci_config(bus, dev, func, cap + kPcieDevCtl, 2,
		devCtl & ~kPcieDevCtlInitiateFlr);
	pci.write_pci_config(bus, dev, func, cap + kPcieLinkCtl, 2, linkCtl);
	pci.write_pci_config(bus, dev, func, cap + kPcieDevCtl2, 2, devCtl2);
	for (uint32 i = 15; i >= 1; i--)
		pci.write_pci_config(bus, dev, func, i * 4, 4, header[i]);
	pci.write_pci_config(bus, dev, func, PCI_command, 2,
		header[PCI_command / 4] & 0xffff);
	return B_OK;
}


status_t NvHaikuDevice::Start()
{
	NV_HAIKU_TRACE("NvHaikuDevice::Start()\n");
	nv_state_t *nv = Nv();

	NvU32 pciConfig = 0;
	os_pci_read_dword(nv->handle, PCI_command, &pciConfig);
	pciConfig |= PCI_command_io | PCI_command_memory | PCI_command_master;
	os_pci_write_dword(nv->handle, PCI_command, pciConfig);

	// M-42: a GPU whose GSP still runs from before (a warm reboot that did
	// not reset it, or a driver load after an unclean stop) would make RM
	// refuse to start. Reset it first, and say so in the log either way.
	if (GspLeftRunning()) {
		dprintf("nvidia_gsp: the GPU's GSP is still running from before (WPR2"
			" is up); resetting the GPU (PCIe function-level reset)\n");
		status_t status = FunctionLevelReset();
		if (status != B_OK) {
			dprintf("[!] nvidia_gsp: the GPU offers no function-level reset (%s);"
				" RM will not start until the PC is switched off and on\n",
				strerror(status));
		} else if (GspLeftRunning()) {
			dprintf("[!] nvidia_gsp: WPR2 is still up after the reset; RM will"
				" not start until the PC is switched off and on\n");
		} else
			dprintf("nvidia_gsp: the reset cleared it\n");
	}

	if (NvHaikuDriver::Instance().PCI().get_msi_count(nv->pci_info.bus, nv->pci_info.slot, nv->pci_info.function) < 1) {
		dprintf("[!] nvidia_gsp: no MSI support\n");
		return B_ERROR;
	}

	NvHaikuDriver::Instance().PCI().configure_msi(nv->pci_info.bus, nv->pci_info.slot, nv->pci_info.function, 1, &fIrq);
	NvHaikuDriver::Instance().PCI().enable_msi(nv->pci_info.bus, nv->pci_info.slot, nv->pci_info.function);
	install_io_interrupt_handler(fIrq, InterruptHandler, (void *)this, 0);

	if (!rm_init_adapter(nullptr, nv))
		return B_IO_ERROR;

	fInitHardware = true;

	return B_OK;
}

status_t NvHaikuDevice::Stop()
{
	NV_HAIKU_TRACE("NvHaikuDevice::Stop()\n");
	nv_state_t *nv = Nv();

	if (fInitHardware) {
		rm_shutdown_adapter(nullptr, nv);
		fInitHardware = false;
	}

	if (fIrq != 0) {
		remove_io_interrupt_handler(fIrq, InterruptHandler, (void *)this);

		NvHaikuDriver::Instance().PCI().disable_msi(nv->pci_info.bus, nv->pci_info.slot, nv->pci_info.function);
		NvHaikuDriver::Instance().PCI().unconfigure_msi(nv->pci_info.bus, nv->pci_info.slot, nv->pci_info.function);
	}

	NvU32 pciConfig = 0;
	os_pci_read_dword(nv->handle, PCI_command, &pciConfig);
	pciConfig &= ~(uint32)PCI_command_master;
	os_pci_write_dword(nv->handle, PCI_command, pciConfig);

	return B_OK;
}

status_t NvHaikuDevice::AcquireRef()
{
	if (fOpenCount.fetch_add(1, std::memory_order_seq_cst) == 0) {
		status_t res = Start();
		if (res < B_OK) {
			fOpenCount--;
			return res;
		}
	}
	return B_OK;
}

void NvHaikuDevice::ReleaseRef()
{
	if (fOpenCount.fetch_sub(1, std::memory_order_seq_cst) == 1) {
		Stop();
	}
}

status_t NvHaikuDevice::Open(uint32 flags, DevfsNodeHandle &handle)
{
//	dprintf("NvHaikuDevice()::Open(%#" B_PRIx32 ")\n", flags);

	ObjectDeleter<NvHaikuDeviceHandle> handleImpl(new (std::nothrow) NvHaikuDeviceHandle(this));
	if (!handleImpl.IsSet())
		return B_NO_MEMORY;

	CHECK_RET(AcquireRef());

	handle = DevfsNodeHandle(nullptr, handleImpl.Detach());

	return B_OK;
}

void NvHaikuDevice::Closed()
{
	ReleaseRef();
}

int32 NvHaikuDevice::InterruptHandler(void* arg)
{
	return static_cast<NvHaikuDevice*>(arg)->InterruptHandlerInt();
}

int32 NvHaikuDevice::InterruptHandlerInt()
{
	// dprintf("NvHaikuDevice::InterruptHandler()\n");

	nv_state_t *nv = Nv();

	NvU32 needBottomHalf = NV_FALSE;
	NvBool isIsrHandled = rm_isr(nullptr, nv, &needBottomHalf);
	if (isIsrHandled) {
		//dprintf("rm_isr(%d)\n", needBottomHalf);
		if (needBottomHalf)
			DPCQueue::DefaultQueue(B_URGENT_DISPLAY_PRIORITY)->Add(&fDeferredInterruptHandler);
	}

	return B_HANDLED_INTERRUPT;
}

void NvHaikuDevice::DeferredInterruptHandler::DoDPC(DPCQueue* queue)
{
	(void)queue;
//	dprintf("NvHaikuDevice::DeferredInterruptHandler()\n");
	nv_state_t *nv = Base().Nv();

	rm_isr_bh(nullptr, nv);
}


NvHaikuDeviceHandle::NvHaikuDeviceHandle(NvHaikuDevice *device):
	NvHaikuBaseDeviceHandle(device)
{
//	dprintf("+NvHaikuDeviceHandle\n");
}

NvHaikuDeviceHandle::~NvHaikuDeviceHandle()
{
//	dprintf("-NvHaikuDeviceHandle\n");
}

status_t NvHaikuDeviceHandle::Close()
{
//	dprintf("NvHaikuDeviceHandle::Close()\n");
	GetDevice()->Closed();
	return NvHaikuBaseDeviceHandle::Close();
}
