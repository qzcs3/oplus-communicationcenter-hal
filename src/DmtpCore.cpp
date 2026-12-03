#include "DmtpCore.h"

#include <algorithm>
#include <limits>

namespace oplus_commcenter {

namespace {

constexpr const char* kTopicVirtualCommName = "virtualcomm";
constexpr const char* kTopicTestName = "test";
constexpr const char* kBusinessCommCenterName = "commcenter";

constexpr uint16_t kMinSessionId = 1;
constexpr uint16_t kMaxSessionId = 0xFFFE;  // Donor checks (sessionId - 1U) < 0xFFFE

}  // namespace

DmtpCore::Config::Config() {
    auto addTopic = [&](uint8_t tid, const char* tname) {
        topicNameToId[tname] = tid;
        topicIdToName[tid] = tname;
    };
    auto addBiz = [&](uint8_t tid, uint8_t bid, const char* bname) {
        businessNameToId[tid][bname] = bid;
        businessIdToName[tid][bid] = bname;
    };

    // Matches donor libdmtp.so DmtpConfig::DmtpConfig() @ 0x9238 and
    // oplus-subsystem-service.jar DmtpMessageWrap.covertBusinessId().
    addTopic(kTopicVirtualComm, kTopicVirtualCommName);
    addBiz(kTopicVirtualComm, kBusinessVirtualModem, "vmodem");
    addBiz(kTopicVirtualComm, kBusinessRil0, "ril0");
    addBiz(kTopicVirtualComm, kBusinessRil1, "ril1");
    addBiz(kTopicVirtualComm, kBusinessRil2, "ril2");
    addBiz(kTopicVirtualComm, kBusinessImsRil0, "imsril0");
    addBiz(kTopicVirtualComm, kBusinessImsRil1, "imsril1");
    addBiz(kTopicVirtualComm, kBusinessDataShared, "datashred");
    addBiz(kTopicVirtualComm, kBusinessPhone, "phone");
    addBiz(kTopicVirtualComm, kBusinessCommCenter, kBusinessCommCenterName);
    addBiz(kTopicVirtualComm, kBusinessCell0, "cell0");
    addBiz(kTopicVirtualComm, kBusinessCell1, "cell1");
    addBiz(kTopicVirtualComm, kBusinessCellIms0, "cellims0");
    addBiz(kTopicVirtualComm, kBusinessCellIms1, "cellims1");

    addTopic(kTopicTest, kTopicTestName);
    addBiz(kTopicTest, kBusinessTest, "testbusiness");
}

uint8_t DmtpCore::Config::topicIdByName(const std::string& name) const {
    auto it = topicNameToId.find(name);
    return (it != topicNameToId.end()) ? it->second : 0;
}

uint8_t DmtpCore::Config::businessIdByName(uint8_t topicId, const std::string& name) const {
    auto tit = businessNameToId.find(topicId);
    if (tit == businessNameToId.end()) {
        return 0;
    }
    auto bit = tit->second.find(name);
    return (bit != tit->second.end()) ? bit->second : 0;
}

bool DmtpCore::Config::isBusinessSupported(uint8_t topicId, uint8_t businessId) const {
    auto tit = businessIdToName.find(topicId);
    if (tit == businessIdToName.end()) {
        return false;
    }
    return tit->second.count(businessId) > 0;
}

DmtpCore::DmtpCore() {
    // Match donor CommCenterService::CommCenterService(): pre-create the
    // "virtualcomm" topic (local=false) and internal provider session for
    // ("virtualcomm", "commcenter", clientId=0, type=2).
    mTopics[kTopicVirtualComm] = TopicRecord{kTopicVirtualComm, kTopicVirtualCommName, false};
    const uint16_t sid = allocateSessionIdLocked();
    mSessions[sid] = SessionRecord{
        sid,
        0,
        kSessionTypeProvider,
        kTopicVirtualComm,
        kBusinessCommCenter,
        kTopicVirtualCommName,
        kBusinessCommCenterName,
        false,
    };
    mLocalTopicBusinesses[kTopicVirtualCommName].insert(kBusinessCommCenterName);
}

uint16_t DmtpCore::allocateSessionIdLocked() {
    for (uint32_t i = 0; i < kMaxSessionId; ++i) {
        uint16_t candidate = mNextSessionId;
        mNextSessionId = (mNextSessionId >= kMaxSessionId) ? kMinSessionId
                                                           : static_cast<uint16_t>(mNextSessionId + 1);
        if (mSessions.find(candidate) == mSessions.end()) {
            return candidate;
        }
    }
    return 0;
}

uint16_t DmtpCore::nextSerialLocked() {
    uint16_t serial = mNextSerial;
    mNextSerial = (mNextSerial == 0xFFFF) ? 1 : static_cast<uint16_t>(mNextSerial + 1);
    return serial;
}

std::vector<std::shared_ptr<ClientEndpoint>> DmtpCore::snapshotClientsLocked() const {
    std::vector<std::shared_ptr<ClientEndpoint>> out;
    out.reserve(mClients.size());
    for (const auto& [id, rec] : mClients) {
        if (rec.endpoint) {
            out.push_back(rec.endpoint);
        }
    }
    return out;
}

std::vector<uint8_t> DmtpCore::serializeLocalTopicBusinessLocked() const {
    return encodeTopicBusiness(mLocalTopicBusinesses);
}

DmtpCore::LocalTopicSnapshot DmtpCore::prepareLocalTopicSyncLocked() {
    LocalTopicSnapshot snap;
    snap.clients = snapshotClientsLocked();
    snap.channelClient = mChannelClient;
    snap.channelAvailable = (mChannelClient != nullptr && mChannelEnabled);
    snap.deviceVersion = mDeviceVersion;
    snap.encoded = serializeLocalTopicBusinessLocked();
    if (snap.channelAvailable) {
        snap.syncSerial = nextSerialLocked();
    }
    return snap;
}

void DmtpCore::dispatchLocalTopicSync(const LocalTopicSnapshot& snap) {
    for (const auto& ep : snap.clients) {
        ep->onLocalTopicBusinessChanged(snap.encoded);
    }
    if (snap.channelAvailable && snap.channelClient) {
        DmtpFrame frame;
        frame.magic = (snap.deviceVersion >= 2) ? kDmtpMagicV2 : kDmtpMagicV1;
        frame.topicId = kTopicVirtualComm;
        frame.businessId = kBusinessCommCenter;
        frame.msgType = kMsgTypeCommand;
        frame.reply = 0;
        frame.serialNumb = snap.syncSerial;
        frame.msgId = kSystemMsgTopicBusiness;
        frame.data = snap.encoded;
        frame.dataSize = static_cast<uint16_t>(std::min(frame.data.size(), kDmtpMaxPayloadSize));
        if (snap.deviceVersion == 1) {
            snap.channelClient->sentToNetwork(serializeDmtpFrame(frame));
        } else {
            CoreDmtpFrameWrapper w;
            w.magicNumb = static_cast<int8_t>(kDmtpMagicV2);
            w.dataSize = static_cast<int32_t>(frame.dataSize);
            w.topicId = static_cast<int8_t>(frame.topicId);
            w.businessId = static_cast<int8_t>(frame.businessId);
            w.msgType = static_cast<int8_t>(frame.msgType);
            w.reply = frame.reply;
            w.serialNumb = frame.serialNumb;
            w.msgId = frame.msgId;
            w.data = frame.data;
            snap.channelClient->sentToDev(0, w);
        }
    }
}

void DmtpCore::rebuildTopicBusinessesLocked(const std::string& topicName) {
    uint8_t tid = mConfig.topicIdByName(topicName);
    if (tid == 0 || mTopics.find(tid) == mTopics.end()) {
        mLocalTopicBusinesses.erase(topicName);
        return;
    }
    auto& bizSet = mLocalTopicBusinesses[topicName];
    bizSet.clear();
    for (const auto& [sid, sess] : mSessions) {
        if (sess.topicId == tid && sess.type == kSessionTypeProvider) {
            bizSet.insert(sess.businessName);
        }
    }
}

int32_t DmtpCore::connect(const std::string& name, std::shared_ptr<ClientEndpoint> client) {
    if (!client) {
        return kErrInvalidParam;
    }

    std::lock_guard<std::mutex> lock(mMutex);
    const uintptr_t key = client->identityKey();
    if (key != 0) {
        for (const auto& [id, rec] : mClients) {
            if (rec.endpoint && rec.endpoint->identityKey() == key) {
                return kErrInvalidParam;  // Matches donor 0xfffffffc on duplicate binder
            }
        }
    }

    int32_t assigned = 0;
    for (int i = 0; i < 65536; ++i) {
        int32_t candidate = mNextClientId;
        if (mNextClientId == std::numeric_limits<int32_t>::max()) {
            mNextClientId = 1;
        } else {
            ++mNextClientId;
        }
        if (candidate > 0 && mClients.find(candidate) == mClients.end()) {
            assigned = candidate;
            break;
        }
    }
    if (assigned <= 0) {
        return kErrUnknown;
    }

    mClients[assigned] = ClientRecord{assigned, name, std::move(client)};
    return assigned;
}

int32_t DmtpCore::disConnect(int32_t clientId) {
    bool notifyChannelOff = false;
    std::vector<std::shared_ptr<ClientEndpoint>> channelTargets;
    bool notifyTopics = false;
    LocalTopicSnapshot topicSnap;

    {
        std::lock_guard<std::mutex> lock(mMutex);
        auto cit = mClients.find(clientId);
        if (cit != mClients.end()) {
            mClients.erase(cit);
        }

        std::set<std::string> affectedTopics;
        for (auto it = mSessions.begin(); it != mSessions.end();) {
            if (it->second.clientId == clientId && clientId != 0) {
                if (it->second.type == kSessionTypeProvider) {
                    affectedTopics.insert(it->second.topicName);
                }
                it = mSessions.erase(it);
            } else {
                ++it;
            }
        }

        if (clientId > 0 && mChannelClientId == clientId) {
            mChannelClientId = -1;
            mChannelClient.reset();
            mChannelEnabled = false;
            notifyChannelOff = true;
            channelTargets = snapshotClientsLocked();
        }

        if (!affectedTopics.empty()) {
            for (const auto& t : affectedTopics) {
                rebuildTopicBusinessesLocked(t);
            }
            notifyTopics = true;
            topicSnap = prepareLocalTopicSyncLocked();
        }
    }

    if (notifyChannelOff) {
        for (const auto& ep : channelTargets) {
            ep->onChannelAvailableChanged(false);
        }
    }
    if (notifyTopics) {
        dispatchLocalTopicSync(topicSnap);
    }
    return kErrNoErr;
}

int32_t DmtpCore::registerAsChannel(int32_t clientId) {
    bool notifyChannelOff = false;
    std::vector<std::shared_ptr<ClientEndpoint>> targets;
    {
        std::lock_guard<std::mutex> lock(mMutex);
        auto it = mClients.find(clientId);
        if (it == mClients.end()) {
            return kErrServiceUnavailable;
        }
        const bool wasAvailable = (mChannelClient != nullptr && mChannelEnabled);
        const bool ownerChanged = (mChannelClientId != clientId);
        mChannelClientId = clientId;
        mChannelClient = it->second.endpoint;
        if (ownerChanged) {
            mChannelEnabled = false;
            if (wasAvailable) {
                notifyChannelOff = true;
                targets = snapshotClientsLocked();
            }
        }
    }
    if (notifyChannelOff) {
        for (const auto& ep : targets) {
            ep->onChannelAvailableChanged(false);
        }
    }
    return kErrNoErr;
}

int32_t DmtpCore::unRegitsterChannel(int32_t clientId) {
    std::vector<std::shared_ptr<ClientEndpoint>> targets;
    {
        std::lock_guard<std::mutex> lock(mMutex);
        if (clientId <= 0 || mChannelClientId != clientId || !mChannelClient) {
            return kErrNoErr;
        }
        mChannelClientId = -1;
        mChannelClient.reset();
        mChannelEnabled = false;
        targets = snapshotClientsLocked();
    }
    for (const auto& ep : targets) {
        ep->onChannelAvailableChanged(false);
    }
    return kErrNoErr;
}

int32_t DmtpCore::openSession(int32_t clientId, int32_t type,
                              const std::string& topic, const std::string& business,
                              bool local, int32_t /*qos*/) {
    if (topic.empty() || business.empty()) {
        return kErrInvalidParam;
    }
    if (type != kSessionTypeDefault && type != kSessionTypeProvider) {
        return kErrInvalidParam;
    }

    uint16_t sid = 0;
    bool notifyTopics = false;
    LocalTopicSnapshot topicSnap;

    {
        std::lock_guard<std::mutex> lock(mMutex);
        if (mClients.find(clientId) == mClients.end()) {
            return kErrInvalidParam;  // Matches donor 0xfffffffc
        }

        const uint8_t tid = mConfig.topicIdByName(topic);
        if (tid == 0) {
            return kErrUnsupported;
        }
        const uint8_t bid = mConfig.businessIdByName(tid, business);
        if (bid == 0) {
            return kErrUnsupported;
        }
        if (mTopics.find(tid) == mTopics.end()) {
            return kErrInvalidOperate;
        }

        if (type == kSessionTypeProvider) {
            for (const auto& [existingSid, existing] : mSessions) {
                if (existing.type == kSessionTypeProvider &&
                    existing.topicId == tid &&
                    existing.businessId == bid &&
                    existing.local == local) {
                    return kErrInvalidOperate;
                }
            }
        }

        sid = allocateSessionIdLocked();
        if (sid == 0) {
            return kErrUnknown;
        }

        mSessions[sid] = SessionRecord{
            sid, clientId, type, tid, bid, topic, business, local,
        };

        if (type == kSessionTypeProvider) {
            auto& bizSet = mLocalTopicBusinesses[topic];
            if (bizSet.insert(business).second) {
                notifyTopics = true;
                topicSnap = prepareLocalTopicSyncLocked();
            }
        }
    }

    if (notifyTopics) {
        dispatchLocalTopicSync(topicSnap);
    }
    return static_cast<int32_t>(sid);
}

int32_t DmtpCore::closeSession(int32_t sessionId) {
    if (sessionId < kMinSessionId || sessionId > kMaxSessionId) {
        return kErrInvalidParam;
    }

    bool notifyTopics = false;
    LocalTopicSnapshot topicSnap;

    {
        std::lock_guard<std::mutex> lock(mMutex);
        auto it = mSessions.find(static_cast<uint16_t>(sessionId));
        if (it == mSessions.end() || it->second.clientId == 0) {
            return kErrServiceUnavailable;
        }
        const bool wasProvider = (it->second.type == kSessionTypeProvider);
        const std::string topicName = it->second.topicName;
        mSessions.erase(it);

        if (wasProvider) {
            rebuildTopicBusinessesLocked(topicName);
            notifyTopics = true;
            topicSnap = prepareLocalTopicSyncLocked();
        }
    }

    if (notifyTopics) {
        dispatchLocalTopicSync(topicSnap);
    }
    return kErrNoErr;
}

int32_t DmtpCore::createTopic(const std::string& topicName, bool local,
                              const std::string& /*authKey*/, const std::string& /*allowAuth*/) {
    bool notifyTopics = false;
    LocalTopicSnapshot topicSnap;

    {
        std::lock_guard<std::mutex> lock(mMutex);
        const uint8_t tid = mConfig.topicIdByName(topicName);
        if (tid == 0) {
            return kErrUnsupported;
        }
        if (mTopics.find(tid) == mTopics.end()) {
            mTopics[tid] = TopicRecord{tid, topicName, local};
            mLocalTopicBusinesses[topicName];  // Ensure key exists
            notifyTopics = true;
            topicSnap = prepareLocalTopicSyncLocked();
        }
    }

    if (notifyTopics) {
        dispatchLocalTopicSync(topicSnap);
    }
    return kErrNoErr;
}

int32_t DmtpCore::removeTopic(const std::string& topicName, const std::string& /*authKey*/) {
    bool notifyTopics = false;
    LocalTopicSnapshot topicSnap;

    {
        std::lock_guard<std::mutex> lock(mMutex);
        const uint8_t tid = mConfig.topicIdByName(topicName);
        if (tid == 0) {
            return kErrUnsupported;
        }
        auto tit = mTopics.find(tid);
        if (tit == mTopics.end()) {
            return kErrInvalidOperate;
        }
        mTopics.erase(tit);
        for (auto it = mSessions.begin(); it != mSessions.end();) {
            if (it->second.topicId == tid) {
                it = mSessions.erase(it);
            } else {
                ++it;
            }
        }
        mLocalTopicBusinesses.erase(topicName);
        notifyTopics = true;
        topicSnap = prepareLocalTopicSyncLocked();
    }

    if (notifyTopics) {
        dispatchLocalTopicSync(topicSnap);
    }
    return kErrNoErr;
}

bool DmtpCore::isChannelAvailable() const {
    std::lock_guard<std::mutex> lock(mMutex);
    return (mChannelClient != nullptr && mChannelEnabled);
}

std::vector<uint8_t> DmtpCore::getLocalTopicBusiness() const {
    std::lock_guard<std::mutex> lock(mMutex);
    return serializeLocalTopicBusinessLocked();
}

std::vector<uint8_t> DmtpCore::getRemoteTopicBusiness() const {
    std::lock_guard<std::mutex> lock(mMutex);
    return mRemoteTopicBusiness;
}

bool DmtpCore::isPowerSaveMode() const {
    std::lock_guard<std::mutex> lock(mMutex);
    return mPowerSaveMode;
}

std::vector<bool> DmtpCore::getVirtualCommCapability() const {
    std::lock_guard<std::mutex> lock(mMutex);
    return mVirtualCommCapability;
}

CoreTransportStats DmtpCore::getTransporStats() const {
    std::lock_guard<std::mutex> lock(mMutex);
    return mStats;
}

void DmtpCore::notifyPowerSaveMode(bool localScreenOn, bool peerScreenOn) {
    std::vector<std::shared_ptr<ClientEndpoint>> targets;
    {
        std::lock_guard<std::mutex> lock(mMutex);
        mPowerSaveMode = (!localScreenOn && !peerScreenOn);
        targets = snapshotClientsLocked();
    }
    for (const auto& ep : targets) {
        ep->onPowerSaveModeChanged(localScreenOn, peerScreenOn);
    }
}

void DmtpCore::notifyVirtualCommCapability(const std::vector<bool>& local) {
    // Matches donor CommCenterService::notifyVirtualCommCapability @ 0x10c3d8:
    // strictly requires size == VIRTUALCOMM_CAPABILITY_MAX (4).
    if (local.size() != kVirtualCommCapabilitySize) {
        return;
    }
    std::vector<std::shared_ptr<ClientEndpoint>> targets;
    {
        std::lock_guard<std::mutex> lock(mMutex);
        mVirtualCommCapability = local;
        targets = snapshotClientsLocked();
    }
    for (const auto& ep : targets) {
        ep->onVirtualCommCapabilityChanged(local);
    }
}

void DmtpCore::notifyFocusAudioDevice(int32_t audioDevice) {
    std::vector<std::shared_ptr<ClientEndpoint>> targets;
    {
        std::lock_guard<std::mutex> lock(mMutex);
        targets = snapshotClientsLocked();
    }
    for (const auto& ep : targets) {
        ep->onFocusAudioDeviceChanged(audioDevice);
    }
}

int32_t DmtpCore::sendMessage(int32_t sessionId, const CoreDmtpMessage& msg, int32_t /*qos*/) {
    if (sessionId < kMinSessionId || sessionId > kMaxSessionId) {
        return kErrServiceUnavailable;
    }

    DmtpFrame frame;
    std::shared_ptr<ClientEndpoint> channelEp;
    int32_t devVersion = 1;
    const bool isLocal = msg.local;

    {
        std::lock_guard<std::mutex> lock(mMutex);
        if (!isLocal && !(mChannelClient != nullptr && mChannelEnabled)) {
            return kErrServiceUnavailable;
        }
        auto sit = mSessions.find(static_cast<uint16_t>(sessionId));
        if (sit == mSessions.end()) {
            return kErrServiceUnavailable;
        }

        const SessionRecord& sess = sit->second;
        // Only V1 12-byte wire frames are bounded by uint16_t dataSize; local
        // DmtpMessage and V2 DmtpFrameWrapper (int32_t mDataSize) preserve full payload.
        const bool isV1Remote = (!isLocal && mDeviceVersion == 1);
        const size_t payloadLen = isV1Remote
                                      ? std::min(msg.data.size(), kDmtpMaxPayloadSize)
                                      : msg.data.size();

        frame.magic = (!isLocal && mDeviceVersion >= 2) ? kDmtpMagicV2 : kDmtpMagicV1;
        frame.topicId = sess.topicId;
        frame.businessId = (msg.reserve > 0 && msg.reserve <= 255)
                               ? static_cast<uint8_t>(msg.reserve)
                               : sess.businessId;
        frame.msgType = static_cast<uint8_t>(msg.msgType);
        frame.msgId = static_cast<uint16_t>(msg.msgId & 0xFFFF);
        frame.serialNumb = nextSerialLocked();
        frame.data.assign(msg.data.begin(), msg.data.begin() + payloadLen);
        frame.dataSize = static_cast<uint16_t>(std::min(payloadLen, kDmtpMaxPayloadSize));

        // Matches donor CommCenterService::sendMessage @ 0x10b5fc:
        // when reply != 0, requests stamp sender sessionId into reply so
        // responses can route back; non-requests preserve msg.reply.
        if (msg.reply != 0) {
            if (frame.msgType == kMsgTypeRequest) {
                frame.reply = static_cast<uint16_t>(sessionId);
            } else {
                frame.reply = static_cast<uint16_t>(msg.reply & 0xFFFF);
            }
        } else {
            frame.reply = 0;
        }

        ++mStats.txCount;
        if (!isLocal) {
            channelEp = mChannelClient;
            devVersion = mDeviceVersion;
        }
    }

    if (isLocal) {
        dispatchInboundFrame(frame, /*isLocal=*/true);
    } else if (channelEp) {
        if (devVersion == 1) {
            channelEp->sentToNetwork(serializeDmtpFrame(frame));
        } else {
            CoreDmtpFrameWrapper w;
            w.magicNumb = static_cast<int8_t>(kDmtpMagicV2);
            w.dataSize = static_cast<int32_t>(frame.data.size());
            w.topicId = static_cast<int8_t>(frame.topicId);
            w.businessId = static_cast<int8_t>(frame.businessId);
            w.msgType = static_cast<int8_t>(frame.msgType);
            w.reply = frame.reply;
            w.serialNumb = frame.serialNumb;
            w.msgId = frame.msgId;
            w.data = frame.data;
            channelEp->sentToDev(0, w);
        }
    }

    return static_cast<int32_t>(frame.serialNumb);
}

void DmtpCore::enableChannel(int32_t clientId, bool enabled) {
    bool notify = false;
    bool available = false;
    std::vector<std::shared_ptr<ClientEndpoint>> targets;

    {
        std::lock_guard<std::mutex> lock(mMutex);
        if (clientId > 0 && mChannelClientId == clientId && mChannelClient != nullptr) {
            mChannelEnabled = enabled;
            available = mChannelEnabled;
            notify = true;
            targets = snapshotClientsLocked();
        }
    }

    if (notify) {
        for (const auto& ep : targets) {
            ep->onChannelAvailableChanged(available);
        }
    }
}

void DmtpCore::notifyDeviceState(int32_t clientId, int32_t /*dvd*/, bool enabled, int32_t version) {
    bool notify = false;
    bool available = false;
    std::vector<std::shared_ptr<ClientEndpoint>> targets;

    {
        std::lock_guard<std::mutex> lock(mMutex);
        if (version > 0) {
            mDeviceVersion = version;
        }
        if (clientId > 0 && mChannelClientId == clientId && mChannelClient != nullptr) {
            mChannelEnabled = enabled;
            available = mChannelEnabled;
            notify = true;
            targets = snapshotClientsLocked();
        }
    }

    if (notify) {
        for (const auto& ep : targets) {
            ep->onChannelAvailableChanged(available);
        }
    }
}

void DmtpCore::receiveFromNetwork(int32_t sessionId, const std::vector<uint8_t>& data) {
    if (sessionId < kMinSessionId || sessionId > kMaxSessionId) {
        return;
    }
    auto frame = deserializeDmtpFrame(data);
    if (!frame.has_value()) {
        return;
    }
    dispatchInboundFrame(*frame, /*isLocal=*/false);
}

void DmtpCore::receiveDmtpFrameFromNetwork(int32_t /*sessionId*/,
                                           const CoreDmtpFrameWrapper& /*frame*/) {
    // Matches donor CommCenterService::receiveDmtpFrameFromNetwork @ 0xb068: pure STATUS_OK no-op.
}

void DmtpCore::receiveFromDev(int32_t /*dvd*/, const CoreDmtpFrameWrapper& wrapper) {
    DmtpFrame frame;
    frame.magic = static_cast<uint8_t>(wrapper.magicNumb);
    frame.topicId = static_cast<uint8_t>(wrapper.topicId);
    frame.businessId = static_cast<uint8_t>(wrapper.businessId);
    frame.msgType = static_cast<uint8_t>(wrapper.msgType);
    frame.reply = static_cast<uint16_t>(wrapper.reply & 0xFFFF);
    frame.serialNumb = static_cast<uint16_t>(wrapper.serialNumb & 0xFFFF);
    frame.msgId = static_cast<uint16_t>(wrapper.msgId & 0xFFFF);
    frame.data = wrapper.data;
    frame.dataSize = static_cast<uint16_t>(std::min(wrapper.data.size(), kDmtpMaxPayloadSize));

    dispatchInboundFrame(frame, /*isLocal=*/false);
}

void DmtpCore::dispatchInboundFrame(const DmtpFrame& frame, bool isLocal) {
    // Handle donor commcenter system messages on (topic=1, business=9)
    if (!isLocal && frame.topicId == kTopicVirtualComm && frame.businessId == kBusinessCommCenter) {
        if (frame.msgId == kSystemMsgIdMin) {
            std::vector<std::shared_ptr<ClientEndpoint>> targets;
            {
                std::lock_guard<std::mutex> lock(mMutex);
                ++mStats.rxCount;
                targets = snapshotClientsLocked();
            }
            const std::vector<uint8_t> peerDiedSentinel = {0x5E, 0xA1};
            for (const auto& ep : targets) {
                ep->onRemoteTopicBusinessChanged(peerDiedSentinel);
            }
            return;
        }
        if (frame.msgId == kSystemMsgTopicBusiness) {
            std::vector<std::shared_ptr<ClientEndpoint>> targets;
            {
                std::lock_guard<std::mutex> lock(mMutex);
                ++mStats.rxCount;
                mRemoteTopicBusiness = frame.data;
                targets = snapshotClientsLocked();
            }
            for (const auto& ep : targets) {
                ep->onRemoteTopicBusinessChanged(frame.data);
            }
            return;
        }
    }

    struct Delivery {
        int32_t sessionId;
        std::shared_ptr<ClientEndpoint> endpoint;
    };
    std::vector<Delivery> deliveries;

    {
        std::lock_guard<std::mutex> lock(mMutex);
        if (!isLocal) {
            ++mStats.rxCount;
        }
        if (mTopics.find(frame.topicId) == mTopics.end()) {
            return;
        }
        if (!mConfig.isBusinessSupported(frame.topicId, frame.businessId)) {
            return;
        }

        auto addIfClientAlive = [&](const SessionRecord& sess) {
            if (sess.clientId == 0) {
                return;
            }
            auto cit = mClients.find(sess.clientId);
            if (cit != mClients.end() && cit->second.endpoint) {
                deliveries.push_back(Delivery{static_cast<int32_t>(sess.sessionId),
                                              cit->second.endpoint});
            }
        };

        auto matchSessions = [&](int32_t requiredType) {
            for (const auto& [sid, sess] : mSessions) {
                if (sess.topicId == frame.topicId &&
                    sess.businessId == frame.businessId &&
                    (requiredType == 0 || sess.type == requiredType) &&
                    sess.local == isLocal) {
                    addIfClientAlive(sess);
                }
            }
            if (deliveries.empty()) {
                for (const auto& [sid, sess] : mSessions) {
                    if (sess.topicId == frame.topicId &&
                        sess.businessId == frame.businessId &&
                        (requiredType == 0 || sess.type == requiredType)) {
                        addIfClientAlive(sess);
                    }
                }
            }
        };

        if (frame.msgType == kMsgTypeResponse && frame.reply != 0) {
            auto sit = mSessions.find(frame.reply);
            if (sit != mSessions.end() && sit->second.topicId == frame.topicId) {
                addIfClientAlive(sit->second);
            }
        } else if (frame.msgType == kMsgTypeRequest) {
            matchSessions(kSessionTypeProvider);
        } else if (frame.msgType == kMsgTypeResponse) {
            matchSessions(kSessionTypeDefault);
        } else {
            matchSessions(0);
        }
    }

    if (deliveries.empty()) {
        return;
    }

    // Match donor CommCenterService::DtmpCallbackImpl::sendToClient @ 0x10e940:
    // delivered.reserve carries frame.serialNumb so DmtpProviderClient.sendResponse()
    // copies request.reserve -> response.msgId to correlate with DmtpClient.mResponseCallback.
    CoreDmtpMessage delivered;
    delivered.msgType = static_cast<int8_t>(frame.msgType);
    delivered.local = isLocal;
    delivered.msgId = frame.msgId;
    delivered.reply = frame.reply;
    delivered.reserve = frame.serialNumb;
    delivered.data = frame.data;

    for (const auto& d : deliveries) {
        d.endpoint->receiveMessage(d.sessionId, delivered);
    }
}

size_t DmtpCore::clientCount() const {
    std::lock_guard<std::mutex> lock(mMutex);
    return mClients.size();
}

size_t DmtpCore::sessionCount() const {
    std::lock_guard<std::mutex> lock(mMutex);
    return mSessions.size();
}

int32_t DmtpCore::deviceVersion() const {
    std::lock_guard<std::mutex> lock(mMutex);
    return mDeviceVersion;
}

}  // namespace oplus_commcenter
