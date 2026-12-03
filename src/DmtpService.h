#pragma once

#include "DmtpCore.h"

#include <aidl/vendor/oplus/hardware/communicationcenter/BnDmtpService.h>
#include <android/binder_ibinder.h>

#include <memory>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace aidl::vendor::oplus::hardware::communicationcenter {

class DmtpService : public BnDmtpService {
public:
    explicit DmtpService(std::shared_ptr<oplus_commcenter::DmtpCore> core);
    ~DmtpService() override;

    ndk::ScopedAStatus connect(const std::string& in_name,
                               const std::shared_ptr<IDmtpClient>& in_client,
                               int32_t* _aidl_return) override;
    ndk::ScopedAStatus disConnect(int32_t in_clientId, int32_t* _aidl_return) override;
    ndk::ScopedAStatus registerAsChannel(int32_t in_clientId, int32_t* _aidl_return) override;
    ndk::ScopedAStatus unRegitsterChannel(int32_t in_clientId, int32_t* _aidl_return) override;
    ndk::ScopedAStatus openSession(int32_t in_clientId, int32_t in_type,
                                   const std::string& in_topic,
                                   const std::string& in_bussiness,
                                   bool in_local, int32_t in_qos,
                                   int32_t* _aidl_return) override;
    ndk::ScopedAStatus closeSession(int32_t in_sessionId, int32_t* _aidl_return) override;
    ndk::ScopedAStatus createTopic(const std::string& in_topicName, bool in_local,
                                   const std::string& in_authKey,
                                   const std::string& in_allowAuth,
                                   int32_t* _aidl_return) override;
    ndk::ScopedAStatus removeTopic(const std::string& in_topicName,
                                   const std::string& in_authKey,
                                   int32_t* _aidl_return) override;
    ndk::ScopedAStatus isChannelAvailable(bool* _aidl_return) override;
    ndk::ScopedAStatus getLocalTopicBusiness(std::vector<uint8_t>* _aidl_return) override;
    ndk::ScopedAStatus getRemoteTopicBusiness(std::vector<uint8_t>* _aidl_return) override;
    ndk::ScopedAStatus isPowerSaveMode(bool* _aidl_return) override;
    ndk::ScopedAStatus getVirtualCommCapability(std::vector<bool>* _aidl_return) override;
    ndk::ScopedAStatus getTransporStats(TransportStats* _aidl_return) override;
    ndk::ScopedAStatus notifyPowerSaveMode(bool in_localScreenOn, bool in_peerScreenOn) override;
    ndk::ScopedAStatus notifyVirtualCommCapability(const std::vector<bool>& in_local) override;
    ndk::ScopedAStatus notifyFocusAudioDevice(int32_t in_audioDevice) override;
    ndk::ScopedAStatus sendMessage(int32_t in_sessionId, const DmtpMessage& in_msg,
                                   int32_t in_qos, int32_t* _aidl_return) override;
    ndk::ScopedAStatus enableChannel(int32_t in_clientId, bool in_enalbed) override;
    ndk::ScopedAStatus receiveFromNetwork(int32_t in_sessionId,
                                          const std::vector<uint8_t>& in_data) override;
    ndk::ScopedAStatus receiveDmtpFrameFromNetwork(int32_t in_sessionId,
                                                   const DmtpFrameWrapper& in_frame) override;
    ndk::ScopedAStatus notifyDeviceState(int32_t in_clientId, int32_t in_dvd,
                                         bool in_enalbed, int32_t in_version) override;
    ndk::ScopedAStatus receiveFromDev(int32_t in_dvd,
                                      const DmtpFrameWrapper& in_frame) override;

private:
    struct LinkTable;

    struct DeathCookie {
        std::weak_ptr<oplus_commcenter::DmtpCore> core;
        std::weak_ptr<LinkTable> links;
        int32_t clientId = -1;
    };

    struct LinkedClient {
        ndk::SpAIBinder binder;
        DeathCookie* cookie = nullptr;
        bool linked = false;
        bool disconnectPending = false;
    };

    struct LinkTable {
        std::mutex mutex;
        std::unordered_map<int32_t, LinkedClient> active;
        // Used only if AIBinder_DeathRecipient_setOnUnlinked is unavailable (API < 33)
        std::unordered_map<DeathCookie*, std::unique_ptr<DeathCookie>> fallbackOwned;
    };

    static void onBinderDied(void* cookie);
    static void onBinderUnlinked(void* cookie);

    std::shared_ptr<oplus_commcenter::DmtpCore> mCore;
    std::shared_ptr<LinkTable> mLinks;
    AIBinder_DeathRecipient* mDeathRecipient = nullptr;
    bool mHasOnUnlinked = false;
};

}  // namespace aidl::vendor::oplus::hardware::communicationcenter
