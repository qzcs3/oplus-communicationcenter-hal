#include "DmtpService.h"

#include <android/log.h>
#include <dlfcn.h>

namespace aidl::vendor::oplus::hardware::communicationcenter {

namespace {

constexpr const char* kLogTag = "OplusCommCenterHAL";

using SetOnUnlinkedFn = void (*)(AIBinder_DeathRecipient*, void (*)(void*));

DmtpMessage toAidlMessage(const oplus_commcenter::CoreDmtpMessage& m) {
    DmtpMessage out;
    out.msgType = m.msgType;
    out.local = m.local;
    out.msgId = m.msgId;
    out.reply = m.reply;
    out.reserve = m.reserve;
    out.data = m.data;
    return out;
}

oplus_commcenter::CoreDmtpMessage fromAidlMessage(const DmtpMessage& m) {
    oplus_commcenter::CoreDmtpMessage out;
    out.msgType = m.msgType;
    out.local = m.local;
    out.msgId = m.msgId;
    out.reply = m.reply;
    out.reserve = m.reserve;
    out.data = m.data;
    return out;
}

DmtpFrameWrapper toAidlWrapper(const oplus_commcenter::CoreDmtpFrameWrapper& w) {
    DmtpFrameWrapper out;
    out.mMagicNumb = w.magicNumb;
    out.mDataSize = w.dataSize;
    out.mTopicId = w.topicId;
    out.mBusinessId = w.businessId;
    out.mMsgType = w.msgType;
    out.mReply = w.reply;
    out.mSerialNumb = w.serialNumb;
    out.mMsgId = w.msgId;
    out.data = w.data;
    return out;
}

oplus_commcenter::CoreDmtpFrameWrapper fromAidlWrapper(const DmtpFrameWrapper& w) {
    oplus_commcenter::CoreDmtpFrameWrapper out;
    out.magicNumb = w.mMagicNumb;
    out.dataSize = w.mDataSize;
    out.topicId = w.mTopicId;
    out.businessId = w.mBusinessId;
    out.msgType = w.mMsgType;
    out.reply = w.mReply;
    out.serialNumb = w.mSerialNumb;
    out.msgId = w.mMsgId;
    out.data = w.data;
    return out;
}

TransportStats toAidlStats(const oplus_commcenter::CoreTransportStats& s) {
    TransportStats out;
    out.mTxCount = s.txCount;
    out.mRxCount = s.rxCount;
    out.mLossCount = s.lossCount;
    out.mCurSpeed = s.curSpeed;
    out.mCurDelay = s.curDelay;
    out.mNetworkCondition = s.networkCondition;
    return out;
}

class BinderClientEndpoint final : public oplus_commcenter::ClientEndpoint {
public:
    explicit BinderClientEndpoint(std::shared_ptr<IDmtpClient> client)
        : mClient(std::move(client)),
          mBinder(mClient ? mClient->asBinder() : ndk::SpAIBinder()),
          mIdentity(reinterpret_cast<uintptr_t>(mBinder.get())) {}

    uintptr_t identityKey() const override { return mIdentity; }

    void onChannelAvailableChanged(bool available) override {
        if (mClient) {
            (void)mClient->onChannelAvailableChanged(available);
        }
    }

    void onFocusAudioDeviceChanged(int32_t audioDevice) override {
        if (mClient) {
            (void)mClient->onFocusAudioDeviceChanged(audioDevice);
        }
    }

    void onPowerSaveModeChanged(bool localScreenOn, bool peerScreenOn) override {
        if (mClient) {
            (void)mClient->onPowerSaveModeChanged(localScreenOn, peerScreenOn);
        }
    }

    void onLocalTopicBusinessChanged(const std::vector<uint8_t>& topicBusiness) override {
        if (mClient) {
            (void)mClient->onLocalTopicBusinessChanged(topicBusiness);
        }
    }

    void onRemoteTopicBusinessChanged(const std::vector<uint8_t>& topicBusiness) override {
        if (mClient) {
            (void)mClient->onRemoteTopicBusinessChanged(topicBusiness);
        }
    }

    void onTransporStatsChanged(const oplus_commcenter::CoreTransportStats& stats) override {
        if (mClient) {
            (void)mClient->onTransporStatsChanged(toAidlStats(stats));
        }
    }

    void onVirtualCommCapabilityChanged(const std::vector<bool>& capability) override {
        if (mClient) {
            (void)mClient->onVirtualCommCapabilityChanged(capability);
        }
    }

    void receiveMessage(int32_t sessionId,
                        const oplus_commcenter::CoreDmtpMessage& msg) override {
        if (mClient) {
            (void)mClient->receiveMessage(sessionId, toAidlMessage(msg));
        }
    }

    void sentToNetwork(const std::vector<uint8_t>& data) override {
        if (mClient) {
            (void)mClient->sentToNetwork(data);
        }
    }

    void sentToDev(int32_t dvd, const oplus_commcenter::CoreDmtpFrameWrapper& frame) override {
        if (mClient) {
            (void)mClient->sentToDev(dvd, toAidlWrapper(frame));
        }
    }

private:
    std::shared_ptr<IDmtpClient> mClient;
    ndk::SpAIBinder mBinder;
    uintptr_t mIdentity = 0;
};

}  // namespace

DmtpService::DmtpService(std::shared_ptr<oplus_commcenter::DmtpCore> core)
    : mCore(std::move(core)),
      mLinks(std::make_shared<LinkTable>()),
      mDeathRecipient(AIBinder_DeathRecipient_new(&DmtpService::onBinderDied)) {
    if (mDeathRecipient != nullptr) {
        auto fn = reinterpret_cast<SetOnUnlinkedFn>(
            dlsym(RTLD_DEFAULT, "AIBinder_DeathRecipient_setOnUnlinked"));
        if (fn != nullptr) {
            fn(mDeathRecipient, &DmtpService::onBinderUnlinked);
            mHasOnUnlinked = true;
        }
    }
}

DmtpService::~DmtpService() {
    std::unordered_map<int32_t, LinkedClient> leftover;
    {
        std::lock_guard<std::mutex> lock(mLinks->mutex);
        leftover.swap(mLinks->active);
    }
    if (mDeathRecipient != nullptr) {
        for (auto& [id, lc] : leftover) {
            if (lc.linked && lc.binder.get() != nullptr && lc.cookie != nullptr) {
                AIBinder_unlinkToDeath(lc.binder.get(), mDeathRecipient, lc.cookie);
            }
        }
        AIBinder_DeathRecipient_delete(mDeathRecipient);
        mDeathRecipient = nullptr;
    }
}

void DmtpService::onBinderDied(void* rawCookie) {
    auto* cookie = static_cast<DeathCookie*>(rawCookie);
    if (cookie == nullptr) {
        return;
    }
    const int32_t clientId = cookie->clientId;
    if (auto links = cookie->links.lock()) {
        std::lock_guard<std::mutex> lock(links->mutex);
        auto it = links->active.find(clientId);
        if (it != links->active.end() && it->second.cookie == cookie) {
            links->active.erase(it);
        }
    }
    if (auto core = cookie->core.lock()) {
        __android_log_print(ANDROID_LOG_INFO, kLogTag,
                            "Client binder died (clientId=%d); cleaning up sessions",
                            clientId);
        core->disConnect(clientId);
    }
}

void DmtpService::onBinderUnlinked(void* rawCookie) {
    delete static_cast<DeathCookie*>(rawCookie);
}

ndk::ScopedAStatus DmtpService::connect(const std::string& in_name,
                                        const std::shared_ptr<IDmtpClient>& in_client,
                                        int32_t* _aidl_return) {
    if (_aidl_return == nullptr) {
        return ndk::ScopedAStatus::fromExceptionCode(EX_ILLEGAL_ARGUMENT);
    }
    if (!in_client) {
        *_aidl_return = oplus_commcenter::kErrInvalidParam;
        return ndk::ScopedAStatus::ok();
    }

    auto endpoint = std::make_shared<BinderClientEndpoint>(in_client);
    const int32_t clientId = mCore->connect(in_name, std::move(endpoint));
    *_aidl_return = clientId;

    if (clientId > 0 && mDeathRecipient != nullptr) {
        ndk::SpAIBinder clientBinder = in_client->asBinder();
        if (clientBinder.get() != nullptr && AIBinder_isRemote(clientBinder.get())) {
            auto* cookie = new DeathCookie{mCore, mLinks, clientId};
            // Pre-register BEFORE AIBinder_linkToDeath so an immediate onBinderDied
            // on another Binder thread finds and erases the entry instead of racing
            // with a post-link insert (which would leave a dangling cookie & leaked binder).
            {
                std::lock_guard<std::mutex> lock(mLinks->mutex);
                mLinks->active[clientId] = LinkedClient{clientBinder, cookie, false, false};
                if (!mHasOnUnlinked) {
                    mLinks->fallbackOwned.emplace(cookie, std::unique_ptr<DeathCookie>(cookie));
                }
            }

            const binder_status_t st =
                AIBinder_linkToDeath(clientBinder.get(), mDeathRecipient, cookie);

            if (st == STATUS_OK) {
                bool needUnlink = false;
                {
                    std::lock_guard<std::mutex> lock(mLinks->mutex);
                    auto it = mLinks->active.find(clientId);
                    if (it != mLinks->active.end() && it->second.cookie == cookie) {
                        if (it->second.disconnectPending) {
                            needUnlink = true;
                            mLinks->active.erase(it);
                        } else {
                            it->second.linked = true;
                        }
                    }
                }
                if (needUnlink) {
                    AIBinder_unlinkToDeath(clientBinder.get(), mDeathRecipient, cookie);
                }
            } else {
                // On Android 13+ with AIBinder_DeathRecipient_setOnUnlinked,
                // libbinder_ndk's ~TransferDeathRecipient() already invokes
                // onBinderUnlinked(cookie) before returning non-STATUS_OK.
                // Only free cookie explicitly when !mHasOnUnlinked (API < 33).
                {
                    std::lock_guard<std::mutex> lock(mLinks->mutex);
                    auto it = mLinks->active.find(clientId);
                    if (it != mLinks->active.end() && it->second.cookie == cookie) {
                        mLinks->active.erase(it);
                    }
                    if (!mHasOnUnlinked) {
                        mLinks->fallbackOwned.erase(cookie);
                    }
                }
                mCore->disConnect(clientId);
                *_aidl_return = oplus_commcenter::kErrServiceUnavailable;
                return ndk::ScopedAStatus::fromStatus(st);
            }
        }
    }

    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus DmtpService::disConnect(int32_t in_clientId, int32_t* _aidl_return) {
    if (_aidl_return == nullptr) {
        return ndk::ScopedAStatus::fromExceptionCode(EX_ILLEGAL_ARGUMENT);
    }

    LinkedClient toUnlink;
    {
        std::lock_guard<std::mutex> lock(mLinks->mutex);
        auto it = mLinks->active.find(in_clientId);
        if (it != mLinks->active.end()) {
            if (it->second.linked) {
                toUnlink = std::move(it->second);
                mLinks->active.erase(it);
            } else {
                it->second.disconnectPending = true;
            }
        }
    }
    if (mDeathRecipient != nullptr && toUnlink.linked && toUnlink.binder.get() != nullptr &&
        toUnlink.cookie != nullptr) {
        AIBinder_unlinkToDeath(toUnlink.binder.get(), mDeathRecipient, toUnlink.cookie);
    }

    *_aidl_return = mCore->disConnect(in_clientId);
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus DmtpService::registerAsChannel(int32_t in_clientId, int32_t* _aidl_return) {
    if (_aidl_return == nullptr) {
        return ndk::ScopedAStatus::fromExceptionCode(EX_ILLEGAL_ARGUMENT);
    }
    *_aidl_return = mCore->registerAsChannel(in_clientId);
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus DmtpService::unRegitsterChannel(int32_t in_clientId, int32_t* _aidl_return) {
    if (_aidl_return == nullptr) {
        return ndk::ScopedAStatus::fromExceptionCode(EX_ILLEGAL_ARGUMENT);
    }
    *_aidl_return = mCore->unRegitsterChannel(in_clientId);
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus DmtpService::openSession(int32_t in_clientId, int32_t in_type,
                                            const std::string& in_topic,
                                            const std::string& in_bussiness,
                                            bool in_local, int32_t in_qos,
                                            int32_t* _aidl_return) {
    if (_aidl_return == nullptr) {
        return ndk::ScopedAStatus::fromExceptionCode(EX_ILLEGAL_ARGUMENT);
    }
    *_aidl_return = mCore->openSession(in_clientId, in_type, in_topic, in_bussiness,
                                       in_local, in_qos);
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus DmtpService::closeSession(int32_t in_sessionId, int32_t* _aidl_return) {
    if (_aidl_return == nullptr) {
        return ndk::ScopedAStatus::fromExceptionCode(EX_ILLEGAL_ARGUMENT);
    }
    *_aidl_return = mCore->closeSession(in_sessionId);
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus DmtpService::createTopic(const std::string& in_topicName, bool in_local,
                                            const std::string& in_authKey,
                                            const std::string& in_allowAuth,
                                            int32_t* _aidl_return) {
    if (_aidl_return == nullptr) {
        return ndk::ScopedAStatus::fromExceptionCode(EX_ILLEGAL_ARGUMENT);
    }
    *_aidl_return = mCore->createTopic(in_topicName, in_local, in_authKey, in_allowAuth);
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus DmtpService::removeTopic(const std::string& in_topicName,
                                            const std::string& in_authKey,
                                            int32_t* _aidl_return) {
    if (_aidl_return == nullptr) {
        return ndk::ScopedAStatus::fromExceptionCode(EX_ILLEGAL_ARGUMENT);
    }
    *_aidl_return = mCore->removeTopic(in_topicName, in_authKey);
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus DmtpService::isChannelAvailable(bool* _aidl_return) {
    if (_aidl_return == nullptr) {
        return ndk::ScopedAStatus::fromExceptionCode(EX_ILLEGAL_ARGUMENT);
    }
    *_aidl_return = mCore->isChannelAvailable();
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus DmtpService::getLocalTopicBusiness(std::vector<uint8_t>* _aidl_return) {
    if (_aidl_return == nullptr) {
        return ndk::ScopedAStatus::fromExceptionCode(EX_ILLEGAL_ARGUMENT);
    }
    *_aidl_return = mCore->getLocalTopicBusiness();
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus DmtpService::getRemoteTopicBusiness(std::vector<uint8_t>* _aidl_return) {
    if (_aidl_return == nullptr) {
        return ndk::ScopedAStatus::fromExceptionCode(EX_ILLEGAL_ARGUMENT);
    }
    *_aidl_return = mCore->getRemoteTopicBusiness();
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus DmtpService::isPowerSaveMode(bool* _aidl_return) {
    if (_aidl_return == nullptr) {
        return ndk::ScopedAStatus::fromExceptionCode(EX_ILLEGAL_ARGUMENT);
    }
    *_aidl_return = mCore->isPowerSaveMode();
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus DmtpService::getVirtualCommCapability(std::vector<bool>* _aidl_return) {
    if (_aidl_return == nullptr) {
        return ndk::ScopedAStatus::fromExceptionCode(EX_ILLEGAL_ARGUMENT);
    }
    *_aidl_return = mCore->getVirtualCommCapability();
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus DmtpService::getTransporStats(TransportStats* _aidl_return) {
    if (_aidl_return == nullptr) {
        return ndk::ScopedAStatus::fromExceptionCode(EX_ILLEGAL_ARGUMENT);
    }
    *_aidl_return = toAidlStats(mCore->getTransporStats());
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus DmtpService::notifyPowerSaveMode(bool in_localScreenOn, bool in_peerScreenOn) {
    mCore->notifyPowerSaveMode(in_localScreenOn, in_peerScreenOn);
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus DmtpService::notifyVirtualCommCapability(const std::vector<bool>& in_local) {
    mCore->notifyVirtualCommCapability(in_local);
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus DmtpService::notifyFocusAudioDevice(int32_t in_audioDevice) {
    mCore->notifyFocusAudioDevice(in_audioDevice);
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus DmtpService::sendMessage(int32_t in_sessionId, const DmtpMessage& in_msg,
                                            int32_t in_qos, int32_t* _aidl_return) {
    if (_aidl_return == nullptr) {
        return ndk::ScopedAStatus::fromExceptionCode(EX_ILLEGAL_ARGUMENT);
    }
    *_aidl_return = mCore->sendMessage(in_sessionId, fromAidlMessage(in_msg), in_qos);
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus DmtpService::enableChannel(int32_t in_clientId, bool in_enalbed) {
    mCore->enableChannel(in_clientId, in_enalbed);
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus DmtpService::receiveFromNetwork(int32_t in_sessionId,
                                                   const std::vector<uint8_t>& in_data) {
    mCore->receiveFromNetwork(in_sessionId, in_data);
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus DmtpService::receiveDmtpFrameFromNetwork(int32_t in_sessionId,
                                                            const DmtpFrameWrapper& in_frame) {
    mCore->receiveDmtpFrameFromNetwork(in_sessionId, fromAidlWrapper(in_frame));
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus DmtpService::notifyDeviceState(int32_t in_clientId, int32_t in_dvd,
                                                  bool in_enalbed, int32_t in_version) {
    mCore->notifyDeviceState(in_clientId, in_dvd, in_enalbed, in_version);
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus DmtpService::receiveFromDev(int32_t in_dvd,
                                               const DmtpFrameWrapper& in_frame) {
    mCore->receiveFromDev(in_dvd, fromAidlWrapper(in_frame));
    return ndk::ScopedAStatus::ok();
}

}  // namespace aidl::vendor::oplus::hardware::communicationcenter
