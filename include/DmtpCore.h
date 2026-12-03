#pragma once

#include "DmtpWire.h"

#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

namespace oplus_commcenter {

// Error codes matching vendor.oplus.hardware.communicationcenter.DmtpErrorCode
constexpr int32_t kErrNoErr = 0;
constexpr int32_t kErrServiceUnavailable = -1;
constexpr int32_t kErrUnsupported = -2;
constexpr int32_t kErrInvalidOperate = -3;
constexpr int32_t kErrInvalidParam = -4;
constexpr int32_t kErrUnknown = -5;

// Protocol constants matching vendor.oplus.hardware.communicationcenter.DmtpConstants
constexpr uint8_t kTopicVirtualComm = 1;
constexpr uint8_t kTopicTest = 2;

constexpr uint8_t kBusinessUnknown = 0;
constexpr uint8_t kBusinessVirtualModem = 1;
constexpr uint8_t kBusinessRil0 = 2;
constexpr uint8_t kBusinessRil1 = 3;
constexpr uint8_t kBusinessRil2 = 4;
constexpr uint8_t kBusinessImsRil0 = 5;
constexpr uint8_t kBusinessImsRil1 = 6;
constexpr uint8_t kBusinessDataShared = 7;
constexpr uint8_t kBusinessPhone = 8;
constexpr uint8_t kBusinessCommCenter = 9;
constexpr uint8_t kBusinessCell0 = 10;
constexpr uint8_t kBusinessCell1 = 11;
constexpr uint8_t kBusinessCellIms0 = 12;
constexpr uint8_t kBusinessCellIms1 = 13;
constexpr uint8_t kBusinessTest = 1;

constexpr int32_t kSessionTypeDefault = 1;
constexpr int32_t kSessionTypeProvider = 2;

constexpr uint8_t kMsgTypeCommand = 1;
constexpr uint8_t kMsgTypeRequest = 2;
constexpr uint8_t kMsgTypeResponse = 3;
constexpr uint8_t kMsgTypeHeartbeat = 4;
constexpr uint8_t kMsgTypeBroadcast = 5;

constexpr uint16_t kSystemMsgIdMin = 64535;           // 0xFC17: peer commcenter died
constexpr uint16_t kSystemMsgTopicBusiness = 64538;   // 0xFC1A: topic/business sync
constexpr size_t kVirtualCommCapabilitySize = 4;

struct CoreDmtpMessage {
    int8_t msgType = 0;
    bool local = false;
    int32_t msgId = 0;
    int32_t reply = 0;
    int32_t reserve = 0;
    std::vector<uint8_t> data;
};

struct CoreDmtpFrameWrapper {
    int8_t magicNumb = 0;
    int32_t dataSize = 0;
    int8_t topicId = 0;
    int8_t businessId = 0;
    int8_t msgType = 0;
    int32_t reply = 0;
    int32_t serialNumb = 0;
    int32_t msgId = 0;
    std::vector<uint8_t> data;
};

struct CoreTransportStats {
    int64_t txCount = 0;
    int64_t rxCount = 0;
    int64_t lossCount = 0;
    int32_t curSpeed = 0;
    int64_t curDelay = 0;
    int32_t networkCondition = 0;
};

// Abstract client callback sink (implemented by Binder adapter on-device and
// mock sinks in host unit tests). Callbacks are ALWAYS invoked outside mutexes.
class ClientEndpoint {
public:
    virtual ~ClientEndpoint() = default;

    // Opaque identity token for duplicate-connect detection (e.g., AIBinder*
    // pointer address on Android or test object address on host).
    virtual uintptr_t identityKey() const = 0;

    virtual void onChannelAvailableChanged(bool available) = 0;
    virtual void onFocusAudioDeviceChanged(int32_t audioDevice) = 0;
    virtual void onPowerSaveModeChanged(bool localScreenOn, bool peerScreenOn) = 0;
    virtual void onLocalTopicBusinessChanged(const std::vector<uint8_t>& topicBusiness) = 0;
    virtual void onRemoteTopicBusinessChanged(const std::vector<uint8_t>& topicBusiness) = 0;
    virtual void onTransporStatsChanged(const CoreTransportStats& stats) = 0;
    virtual void onVirtualCommCapabilityChanged(const std::vector<bool>& capability) = 0;
    virtual void receiveMessage(int32_t sessionId, const CoreDmtpMessage& msg) = 0;
    virtual void sentToNetwork(const std::vector<uint8_t>& data) = 0;
    virtual void sentToDev(int32_t dvd, const CoreDmtpFrameWrapper& frame) = 0;
};

// Pure C++20 ColorOS 17 V2 DMTP message broker core.
class DmtpCore {
public:
    DmtpCore();

    int32_t connect(const std::string& name, std::shared_ptr<ClientEndpoint> client);
    int32_t disConnect(int32_t clientId);

    int32_t registerAsChannel(int32_t clientId);
    int32_t unRegitsterChannel(int32_t clientId);

    int32_t openSession(int32_t clientId, int32_t type,
                        const std::string& topic, const std::string& business,
                        bool local, int32_t qos);
    int32_t closeSession(int32_t sessionId);

    int32_t createTopic(const std::string& topicName, bool local,
                        const std::string& authKey, const std::string& allowAuth);
    int32_t removeTopic(const std::string& topicName, const std::string& authKey);

    bool isChannelAvailable() const;
    std::vector<uint8_t> getLocalTopicBusiness() const;
    std::vector<uint8_t> getRemoteTopicBusiness() const;
    bool isPowerSaveMode() const;
    std::vector<bool> getVirtualCommCapability() const;
    CoreTransportStats getTransporStats() const;

    void notifyPowerSaveMode(bool localScreenOn, bool peerScreenOn);
    void notifyVirtualCommCapability(const std::vector<bool>& local);
    void notifyFocusAudioDevice(int32_t audioDevice);

    int32_t sendMessage(int32_t sessionId, const CoreDmtpMessage& msg, int32_t qos);
    void enableChannel(int32_t clientId, bool enabled);
    void receiveFromNetwork(int32_t sessionId, const std::vector<uint8_t>& data);
    void receiveDmtpFrameFromNetwork(int32_t sessionId, const CoreDmtpFrameWrapper& frame);
    void notifyDeviceState(int32_t clientId, int32_t dvd, bool enabled, int32_t version);
    void receiveFromDev(int32_t dvd, const CoreDmtpFrameWrapper& frame);

    // Introspection helpers for tests
    size_t clientCount() const;
    size_t sessionCount() const;
    int32_t deviceVersion() const;

private:
    struct ClientRecord {
        int32_t clientId = 0;
        std::string name;
        std::shared_ptr<ClientEndpoint> endpoint;
    };

    struct SessionRecord {
        uint16_t sessionId = 0;
        int32_t clientId = 0;
        int32_t type = kSessionTypeDefault;
        uint8_t topicId = 0;
        uint8_t businessId = 0;
        std::string topicName;
        std::string businessName;
        bool local = false;
    };

    struct TopicRecord {
        uint8_t topicId = 0;
        std::string name;
        bool local = false;
    };

    struct Config {
        std::unordered_map<std::string, uint8_t> topicNameToId;
        std::unordered_map<uint8_t, std::string> topicIdToName;
        std::unordered_map<uint8_t, std::unordered_map<std::string, uint8_t>> businessNameToId;
        std::unordered_map<uint8_t, std::unordered_map<uint8_t, std::string>> businessIdToName;

        Config();
        uint8_t topicIdByName(const std::string& name) const;
        uint8_t businessIdByName(uint8_t topicId, const std::string& name) const;
        bool isBusinessSupported(uint8_t topicId, uint8_t businessId) const;
    };

    struct LocalTopicSnapshot {
        std::vector<std::shared_ptr<ClientEndpoint>> clients;
        std::shared_ptr<ClientEndpoint> channelClient;
        bool channelAvailable = false;
        int32_t deviceVersion = 1;
        std::vector<uint8_t> encoded;
        uint16_t syncSerial = 0;
    };

    uint16_t allocateSessionIdLocked();
    uint16_t nextSerialLocked();
    std::vector<std::shared_ptr<ClientEndpoint>> snapshotClientsLocked() const;
    std::vector<uint8_t> serializeLocalTopicBusinessLocked() const;
    LocalTopicSnapshot prepareLocalTopicSyncLocked();
    void dispatchLocalTopicSync(const LocalTopicSnapshot& snap);
    void dispatchInboundFrame(const DmtpFrame& frame, bool isLocal);
    void rebuildTopicBusinessesLocked(const std::string& topicName);

    Config mConfig;
    mutable std::mutex mMutex;

    int32_t mNextClientId = 1;
    uint16_t mNextSessionId = 1;
    uint16_t mNextSerial = 1;

    std::unordered_map<int32_t, ClientRecord> mClients;
    std::unordered_map<uint8_t, TopicRecord> mTopics;
    std::unordered_map<uint16_t, SessionRecord> mSessions;
    std::map<std::string, std::set<std::string>> mLocalTopicBusinesses;

    int32_t mChannelClientId = -1;
    std::shared_ptr<ClientEndpoint> mChannelClient;
    bool mChannelEnabled = false;
    int32_t mDeviceVersion = 1;

    bool mPowerSaveMode = false;
    std::vector<bool> mVirtualCommCapability;
    std::vector<uint8_t> mRemoteTopicBusiness;
    CoreTransportStats mStats;
};

}  // namespace oplus_commcenter
