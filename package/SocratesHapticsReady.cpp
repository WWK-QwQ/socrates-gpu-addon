// SPDX-License-Identifier: BSD-2-Clause-Patent
// Publish only after the PM8550B probe and NativeIOA2 Actuator registration.
#include <IOKit/IOPlatformExpert.h>
#include <IOKit/IOService.h>
#include <libkern/c++/OSData.h>
#include <libkern/c++/OSSymbol.h>
#include <mach/kmod.h>
#include <sys/errno.h>

extern "C" kmod_info_t g_kernel_kmod_info;
extern "C" volatile uint32_t native_haptics_stats[20];
extern "C" void socrates_ready_init(void) __asm__("__GLOBAL__sub_I_SocratesHapticsReady.cpp");

class AHSFirmwareReadyNotifier final : public IOService {
    OSDeclareDefaultStructors(AHSFirmwareReadyNotifier)
};
OSDefineMetaClassAndStructors(AHSFirmwareReadyNotifier, IOService)

extern "C" int socrates_haptics_publish_ready(void) {
    IOService *provider = IOService::getPlatform();
    if (!provider) return ENXIO;
    const OSSymbol *name = OSSymbol::withCString("AHSFirmwareReadyNotifier");
    if (!name) return ENOMEM;
    const bool taken = OSMetaClass::getMetaClassWithName(name) != nullptr;
    name->release();
    if (taken) return EEXIST;
    void *handle = OSMetaClass::preModLoad(g_kernel_kmod_info.name);
    if (!handle) return EBUSY;
    socrates_ready_init();
    if (OSMetaClass::postModLoad(handle) != kOSReturnSuccess) return EIO;
    auto *service = OSTypeAlloc(AHSFirmwareReadyNotifier);
    if (!service) return ENOMEM;
    if (!service->init() || !service->attach(provider)) {
        service->release();
        return ENXIO;
    }
    if (!service->start(provider)) {
        service->detach(provider);
        service->release();
        return EIO;
    }
    // The counter array lives for the kernel's lifetime. A registry read can
    // sample it over USB without an allocation in the actuator callback.
    OSData *stats = OSData::withBytesNoCopy(const_cast<uint32_t *>(native_haptics_stats),
                                            sizeof(native_haptics_stats));
    if (stats) {
        service->setProperty("SocratesHapticsStats", stats);
        stats->release();
    }
    service->registerService();
    service->release();
    return 0;
}
