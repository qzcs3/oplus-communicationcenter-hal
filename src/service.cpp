#include "DmtpService.h"

#include <android/binder_manager.h>
#include <android/binder_process.h>
#include <android/log.h>

#include <cstdlib>
#include <memory>

namespace {

constexpr const char* kLogTag = "OplusCommCenterHAL";
constexpr const char* kDefaultInstance =
    "vendor.oplus.hardware.communicationcenter.IDmtpService/default";

}  // namespace

int main() {
    using aidl::vendor::oplus::hardware::communicationcenter::DmtpService;
    using aidl::vendor::oplus::hardware::communicationcenter::IDmtpService;

    ABinderProcess_setThreadPoolMaxThreadCount(4);
    ABinderProcess_startThreadPool();

    auto core = std::make_shared<oplus_commcenter::DmtpCore>();
    auto service = ndk::SharedRefBase::make<DmtpService>(std::move(core));

    ndk::SpAIBinder binder = service->asBinder();
    const binder_status_t status = AServiceManager_addService(binder.get(), kDefaultInstance);
    if (status != STATUS_OK) {
        __android_log_print(ANDROID_LOG_ERROR, kLogTag,
                            "Failed to register %s (status=%d)",
                            kDefaultInstance, static_cast<int>(status));
        return EXIT_FAILURE;
    }

    __android_log_print(ANDROID_LOG_INFO, kLogTag,
                        "Registered %s (ColorOS 17 V%d, A52s SM7325)",
                        kDefaultInstance, IDmtpService::version);

    ABinderProcess_joinThreadPool();
    return EXIT_FAILURE;
}
