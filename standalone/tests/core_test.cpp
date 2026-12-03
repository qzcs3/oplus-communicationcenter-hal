#include "DmtpCore.h"
#include "DmtpWire.h"

#include <atomic>
#include <cassert>
#include <cstdio>
#include <cstring>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

using namespace oplus_commcenter;

namespace {

int gPassed = 0;
int gFailed = 0;

#define CHECK(cond, msg)                                                           \
    do {                                                                           \
        if (cond) {                                                                \
            ++gPassed;                                                             \
        } else {                                                                   \
            ++gFailed;                                                             \
            std::fprintf(stderr, "FAIL [%s:%d]: %s\n", __FILE__, __LINE__, (msg)); \
        }                                                                          \
    } while (0)

class MockEndpoint final : public ClientEndpoint {
public:
    explicit MockEndpoint(uintptr_t customId = 0) : mCustomId(customId) {}

    uintptr_t identityKey() const override {
        return mCustomId != 0 ? mCustomId : reinterpret_cast<uintptr_t>(this);
    }

    void onChannelAvailableChanged(bool available) override {
        std::lock_guard<std::mutex> lk(mu);
        channelEvents.push_back(available);
        if (onChannelHook) {
            onChannelHook(available);
        }
    }

    void onFocusAudioDeviceChanged(int32_t audioDevice) override {
        std::lock_guard<std::mutex> lk(mu);
        audioEvents.push_back(audioDevice);
    }

    void onPowerSaveModeChanged(bool localScreenOn, bool peerScreenOn) override {
        std::lock_guard<std::mutex> lk(mu);
        powerSaveEvents.emplace_back(localScreenOn, peerScreenOn);
    }

    void onLocalTopicBusinessChanged(const std::vector<uint8_t>& tb) override {
        std::lock_guard<std::mutex> lk(mu);
        localTopicEvents.push_back(tb);
    }

    void onRemoteTopicBusinessChanged(const std::vector<uint8_t>& tb) override {
        std::lock_guard<std::mutex> lk(mu);
        remoteTopicEvents.push_back(tb);
    }

    void onTransporStatsChanged(const CoreTransportStats& stats) override {
        std::lock_guard<std::mutex> lk(mu);
        statsEvents.push_back(stats);
    }

    void onVirtualCommCapabilityChanged(const std::vector<bool>& cap) override {
        std::lock_guard<std::mutex> lk(mu);
        capEvents.push_back(cap);
    }

    void receiveMessage(int32_t sessionId, const CoreDmtpMessage& msg) override {
        std::lock_guard<std::mutex> lk(mu);
        receivedMessages.emplace_back(sessionId, msg);
    }

    void sentToNetwork(const std::vector<uint8_t>& data) override {
        std::lock_guard<std::mutex> lk(mu);
        networkFrames.push_back(data);
    }

    void sentToDev(int32_t dvd, const CoreDmtpFrameWrapper& frame) override {
        std::lock_guard<std::mutex> lk(mu);
        devFrames.emplace_back(dvd, frame);
    }

    mutable std::mutex mu;
    uintptr_t mCustomId = 0;
    std::vector<bool> channelEvents;
    std::vector<int32_t> audioEvents;
    std::vector<std::pair<bool, bool>> powerSaveEvents;
    std::vector<std::vector<uint8_t>> localTopicEvents;
    std::vector<std::vector<uint8_t>> remoteTopicEvents;
    std::vector<CoreTransportStats> statsEvents;
    std::vector<std::vector<bool>> capEvents;
    std::vector<std::pair<int32_t, CoreDmtpMessage>> receivedMessages;
    std::vector<std::vector<uint8_t>> networkFrames;
    std::vector<std::pair<int32_t, CoreDmtpFrameWrapper>> devFrames;
    std::function<void(bool)> onChannelHook;
};

void testWireFrameCodec() {
    DmtpFrame f;
    f.magic = kDmtpMagicV1;
    f.topicId = kTopicVirtualComm;
    f.businessId = kBusinessRil0;
    f.msgType = kMsgTypeRequest;
    f.reply = 0x1234;
    f.serialNumb = 0x5678;
    f.msgId = 0x9ABC;
    f.data = {0xDE, 0xAD, 0xBE, 0xEF};

    auto raw = serializeDmtpFrame(f);
    CHECK(raw.size() == 16, "frame wire size == 12 + 4");
    CHECK(raw[0] == 0x55, "magic byte == 0x55");
    CHECK(raw[1] == 4 && raw[2] == 0, "dataSize LE == 4");
    CHECK(raw[3] == kTopicVirtualComm, "topicId offset 3");
    CHECK(raw[4] == kBusinessRil0, "businessId offset 4");
    CHECK(raw[5] == kMsgTypeRequest, "msgType offset 5");
    CHECK(raw[6] == 0x34 && raw[7] == 0x12, "reply LE offset 6");
    CHECK(raw[8] == 0x78 && raw[9] == 0x56, "serialNumb LE offset 8");
    CHECK(raw[10] == 0xBC && raw[11] == 0x9A, "msgId LE offset 10");

    auto parsed = deserializeDmtpFrame(raw);
    CHECK(parsed.has_value(), "deserialize valid frame");
    CHECK(parsed->magic == 0x55 && parsed->dataSize == 4, "parsed header magic & size");
    CHECK(parsed->topicId == kTopicVirtualComm && parsed->businessId == kBusinessRil0, "parsed topic/biz");
    CHECK(parsed->reply == 0x1234 && parsed->serialNumb == 0x5678 && parsed->msgId == 0x9ABC,
          "parsed 16-bit LE fields");
    CHECK(parsed->data == f.data, "parsed payload bytes");

    // Empty payload
    DmtpFrame empty;
    empty.msgId = 42;
    auto emptyRaw = serializeDmtpFrame(empty);
    CHECK(emptyRaw.size() == 12, "empty frame wire size == 12");
    auto parsedEmpty = deserializeDmtpFrame(emptyRaw);
    CHECK(parsedEmpty.has_value() && parsedEmpty->data.empty() && parsedEmpty->msgId == 42,
          "deserialize empty payload frame");

    // Truncated header & truncated payload rejected
    CHECK(!deserializeDmtpFrame({0x55, 0x00, 0x00}).has_value(), "reject <12B frame");
    std::vector<uint8_t> badLen = raw;
    badLen[1] = 100;  // declares 100 bytes when only 4 exist
    CHECK(!deserializeDmtpFrame(badLen).has_value(), "reject truncated payload");
}

void testTopicBusinessProtobuf() {
    std::map<std::string, std::set<std::string>> topics;
    topics["virtualcomm"] = {"commcenter", "ril0", "vmodem"};
    topics["test"] = {"testbusiness"};

    auto pb = encodeTopicBusiness(topics);
    CHECK(!pb.empty(), "encoded protobuf non-empty");
    CHECK(pb[0] == 0x08 && pb[1] == 2, "field 1 varint num == 2");

    auto decoded = decodeTopicBusiness(pb);
    CHECK(decoded.has_value(), "decode valid TopicBusiness protobuf");
    CHECK(decoded->num == 2, "decoded num == 2");
    CHECK(decoded->items.size() == 2, "decoded 2 items");
    CHECK(decoded->items[0].topic == "test", "item[0] sorted topic == test");
    CHECK(decoded->items[0].businesses.count("testbusiness") == 1, "item[0] has testbusiness");
    CHECK(decoded->items[1].topic == "virtualcomm", "item[1] sorted topic == virtualcomm");
    CHECK(decoded->items[1].businesses.size() == 3, "item[1] has 3 businesses");

    // Empty protobuf decodes cleanly
    auto emptyDec = decodeTopicBusiness({});
    CHECK(emptyDec.has_value() && emptyDec->num == 0 && emptyDec->items.empty(),
          "empty protobuf decodes to empty message");

    // Malformed / truncated protobuf rejected
    CHECK(!decodeTopicBusiness({0x12, 0x50, 0x0A}).has_value(), "reject truncated len-delimited");
    CHECK(!decodeTopicBusiness({0x0B}).has_value(), "reject invalid wire type 3");
}

void testConnectDisconnectAndChannel() {
    DmtpCore core;
    CHECK(!core.isChannelAvailable(), "channel unavailable initially");
    CHECK(core.deviceVersion() == 1, "default device version == 1");
    CHECK(core.clientCount() == 0, "0 clients initially");
    CHECK(core.sessionCount() == 1, "1 internal commcenter session initially");

    // Null client rejected
    CHECK(core.connect("null", nullptr) == kErrInvalidParam, "null client returns -4");

    auto c1 = std::make_shared<MockEndpoint>();
    auto c2 = std::make_shared<MockEndpoint>();
    int32_t id1 = core.connect("com.oplus.subsys", c1);
    int32_t id2 = core.connect("com.oplus.virtualcomm", c2);
    CHECK(id1 > 0 && id2 > 0 && id1 != id2, "unique positive clientIds allocated");

    // Duplicate binder identity rejected with -4
    auto c1Dup = std::make_shared<MockEndpoint>(c1->identityKey());
    CHECK(core.connect("dup", c1Dup) == kErrInvalidParam, "duplicate identity returns -4");

    // Register channel on unknown client fails
    CHECK(core.registerAsChannel(9999) == kErrServiceUnavailable, "unknown channel client returns -1");

    // Register & enable channel
    CHECK(core.registerAsChannel(id1) == kErrNoErr, "registerAsChannel succeeds");
    CHECK(!core.isChannelAvailable(), "channel still unavailable before enable");
    core.enableChannel(id2, true);  // non-owner ignored
    CHECK(!core.isChannelAvailable(), "non-owner enableChannel ignored");
    core.enableChannel(id1, true);
    CHECK(core.isChannelAvailable(), "channel available after owner enable");
    CHECK(c1->channelEvents.size() == 1 && c1->channelEvents.back() == true, "c1 notified available");
    CHECK(c2->channelEvents.size() == 1 && c2->channelEvents.back() == true, "c2 notified available");

    // V2 notifyDeviceState updates version and disables channel
    core.notifyDeviceState(id1, 0, false, 2);
    CHECK(core.deviceVersion() == 2, "deviceVersion updated to 2");
    CHECK(!core.isChannelAvailable(), "channel disabled via notifyDeviceState");
    CHECK(c2->channelEvents.back() == false, "c2 notified channel off");

    // Re-enable then disconnect channel owner -> auto-unregisters & notifies remaining client
    core.notifyDeviceState(id1, 0, true, 2);
    CHECK(core.isChannelAvailable(), "channel re-enabled");
    CHECK(core.disConnect(id1) == kErrNoErr, "disConnect channel owner succeeds");
    CHECK(!core.isChannelAvailable(), "channel unavailable after owner disconnects");
    CHECK(c2->channelEvents.back() == false, "c2 notified channel off on owner disconnect");
    CHECK(core.clientCount() == 1, "1 client remaining");

    // Reconnecting previously disconnected identity succeeds
    int32_t id1Re = core.connect("com.oplus.subsys", c1);
    CHECK(id1Re > 0 && id1Re != id1, "reconnected client gets fresh positive ID");

    // unRegitsterChannel on non-owner is safe no-op
    CHECK(core.unRegitsterChannel(id2) == kErrNoErr, "unRegitsterChannel non-owner ok");
    CHECK(core.registerAsChannel(id1Re) == kErrNoErr, "re-register channel");
    core.enableChannel(id1Re, true);
    CHECK(core.unRegitsterChannel(id1Re) == kErrNoErr, "unRegitsterChannel owner ok");
    CHECK(!core.isChannelAvailable(), "channel off after unRegitsterChannel");
}

void testSessionsTopicsAndAllBusinesses() {
    DmtpCore core;
    auto ep = std::make_shared<MockEndpoint>();
    int32_t cid = core.connect("tester", ep);

    // Initial local topic business has virtualcomm/commcenter
    auto initPb = decodeTopicBusiness(core.getLocalTopicBusiness());
    CHECK(initPb.has_value() && initPb->items.size() == 1 &&
              initPb->items[0].topic == "virtualcomm" &&
              initPb->items[0].businesses.count("commcenter") == 1,
          "initial localTopicBusiness contains virtualcomm/commcenter");

    // Invalid params
    CHECK(core.openSession(9999, kSessionTypeDefault, "virtualcomm", "ril0", true, 0) == kErrInvalidParam,
          "openSession unknown client -> -4");
    CHECK(core.openSession(cid, 99, "virtualcomm", "ril0", true, 0) == kErrInvalidParam,
          "openSession bad type -> -4");
    CHECK(core.openSession(cid, kSessionTypeDefault, "", "ril0", true, 0) == kErrInvalidParam,
          "openSession empty topic -> -4");
    CHECK(core.openSession(cid, kSessionTypeDefault, "unknown", "ril0", true, 0) == kErrUnsupported,
          "openSession unknown topic -> -2");
    CHECK(core.openSession(cid, kSessionTypeDefault, "virtualcomm", "unknown", true, 0) == kErrUnsupported,
          "openSession unknown business -> -2");

    // All 13 ColorOS 17 virtualcomm businesses accepted
    const char* businesses[] = {
        "vmodem", "ril0", "ril1", "ril2", "imsril0", "imsril1",
        "datashred", "phone", "cell0", "cell1", "cellims0", "cellims1",
    };
    std::vector<int32_t> sids;
    for (const char* b : businesses) {
        int32_t sid = core.openSession(cid, kSessionTypeProvider, "virtualcomm", b, false, 3);
        CHECK(sid > 0, (std::string("openSession provider for ") + b).c_str());
        sids.push_back(sid);
    }
    // Duplicate provider rejected
    CHECK(core.openSession(cid, kSessionTypeProvider, "virtualcomm", "ril0", false, 3) == kErrInvalidOperate,
          "duplicate provider rejected with -3");

    // Verify local topic business includes all providers
    auto fullPb = decodeTopicBusiness(core.getLocalTopicBusiness());
    CHECK(fullPb.has_value() && fullPb->items[0].businesses.size() == 13,
          "all 13 virtualcomm businesses serialized in localTopicBusiness");

    // Cannot open session on uncreated "test" topic until createTopic
    CHECK(core.openSession(cid, kSessionTypeDefault, "test", "testbusiness", true, 0) == kErrInvalidOperate,
          "test topic unavailable before createTopic");
    CHECK(core.createTopic("unknown_topic", true, "k", "a") == kErrUnsupported,
          "createTopic unknown -> -2");
    CHECK(core.createTopic("test", true, "123", "321") == kErrNoErr, "createTopic(test) ok");
    int32_t testSid = core.openSession(cid, kSessionTypeProvider, "test", "testbusiness", true, 0);
    CHECK(testSid > 0, "openSession on created test topic succeeds");
    CHECK(core.removeTopic("test", "123") == kErrNoErr, "removeTopic(test) ok");
    CHECK(core.closeSession(testSid) == kErrServiceUnavailable,
          "session removed along with removeTopic");

    // Cannot close internal commcenter session (sid 1)
    CHECK(core.closeSession(1) == kErrServiceUnavailable, "internal commcenter session protected");

    // Closing provider session updates local topic business
    CHECK(core.closeSession(sids[0]) == kErrNoErr, "closeSession vmodem ok");
    auto afterClose = decodeTopicBusiness(core.getLocalTopicBusiness());
    CHECK(afterClose.has_value() && afterClose->items[0].businesses.count("vmodem") == 0,
          "vmodem removed from localTopicBusiness on closeSession");
}

void testLocalRequestResponseCorrelation() {
    DmtpCore core;
    auto providerEp = std::make_shared<MockEndpoint>();
    auto callerEp = std::make_shared<MockEndpoint>();

    int32_t provCid = core.connect("provider", providerEp);
    int32_t callCid = core.connect("caller", callerEp);

    int32_t provSid = core.openSession(provCid, kSessionTypeProvider, "virtualcomm", "phone", true, 4);
    int32_t callSid = core.openSession(callCid, kSessionTypeDefault, "virtualcomm", "phone", true, 4);
    CHECK(provSid > 0 && callSid > 0, "local provider & caller sessions opened");

    // Caller sends local request expecting reply
    CoreDmtpMessage req;
    req.msgType = kMsgTypeRequest;
    req.local = true;
    req.msgId = 77;
    req.reply = 1;
    req.reserve = kBusinessPhone;
    req.data = {'h', 'i'};
    int32_t serial = core.sendMessage(callSid, req, 4);
    CHECK(serial > 0, "local sendMessage returns positive serial");

    CHECK(providerEp->receivedMessages.size() == 1, "provider received request");
    const auto& [gotSid, gotMsg] = providerEp->receivedMessages[0];
    CHECK(gotSid == provSid, "delivered to provider sessionId");
    CHECK(gotMsg.msgType == kMsgTypeRequest && gotMsg.local == true, "request type & local flag");
    CHECK(gotMsg.msgId == 77, "request msgId preserved");
    CHECK(gotMsg.reply == callSid, "request reply stamped with caller sessionId");
    CHECK(gotMsg.reserve == serial, "request reserve carries serialNumb (donor parity)");
    CHECK(gotMsg.data == req.data, "request payload preserved");

    // Provider sends response following DmtpProviderClient.sendResponse() convention
    CoreDmtpMessage resp;
    resp.msgType = kMsgTypeResponse;
    resp.local = gotMsg.local;
    resp.msgId = gotMsg.reserve;  // serialNumb!
    resp.reply = gotMsg.reply;    // caller sessionId!
    resp.reserve = kBusinessPhone;
    resp.data = {'o', 'k'};
    int32_t respSerial = core.sendMessage(provSid, resp, 4);
    CHECK(respSerial > 0 && respSerial != serial, "response gets next serial");

    CHECK(callerEp->receivedMessages.size() == 1, "caller received response");
    const auto& [rSid, rMsg] = callerEp->receivedMessages[0];
    CHECK(rSid == callSid, "response routed back to caller sessionId");
    CHECK(rMsg.msgType == kMsgTypeResponse && rMsg.msgId == serial,
          "response msgId matches original request serial");
    CHECK(rMsg.data == resp.data, "response payload preserved");
}

void testRemoteV1V2ChannelAndSystemMsgs() {
    DmtpCore core;
    auto chanEp = std::make_shared<MockEndpoint>();
    auto appEp = std::make_shared<MockEndpoint>();

    int32_t chanCid = core.connect("channel", chanEp);
    int32_t appCid = core.connect("app", appEp);
    int32_t appSid = core.openSession(appCid, kSessionTypeProvider, "virtualcomm", "ril0", false, 3);
    CHECK(appSid > 0, "remote provider session opened");

    // Remote send fails while channel unavailable
    CoreDmtpMessage remoteReq;
    remoteReq.msgType = kMsgTypeRequest;
    remoteReq.local = false;
    remoteReq.msgId = 101;
    remoteReq.reply = 1;
    remoteReq.reserve = kBusinessRil0;
    remoteReq.data = {1, 2, 3};
    CHECK(core.sendMessage(appSid, remoteReq, 3) == kErrServiceUnavailable,
          "remote send fails when channel down");

    // Enable V1 channel -> sendMessage emits serialized 12B LE frame via sentToNetwork
    CHECK(core.registerAsChannel(chanCid) == kErrNoErr, "register channel");
    core.enableChannel(chanCid, true);
    int32_t ser1 = core.sendMessage(appSid, remoteReq, 3);
    CHECK(ser1 > 0, "V1 remote send succeeds");
    CHECK(chanEp->networkFrames.size() == 1 && chanEp->devFrames.empty(),
          "V1 uses sentToNetwork");
    auto parsedNet = deserializeDmtpFrame(chanEp->networkFrames[0]);
    CHECK(parsedNet.has_value() && parsedNet->magic == kDmtpMagicV1 &&
              parsedNet->topicId == kTopicVirtualComm &&
              parsedNet->businessId == kBusinessRil0 &&
              parsedNet->msgId == 101 && parsedNet->serialNumb == ser1 &&
              parsedNet->data == remoteReq.data,
          "V1 serialized frame matches exact fields");

    // Upgrade to V2 via notifyDeviceState -> sendMessage emits DmtpFrameWrapper via sentToDev
    core.notifyDeviceState(chanCid, 0, true, 2);
    int32_t ser2 = core.sendMessage(appSid, remoteReq, 3);
    CHECK(ser2 > 0, "V2 remote send succeeds");
    CHECK(chanEp->devFrames.size() == 1, "V2 uses sentToDev");
    const auto& [dvd, w] = chanEp->devFrames[0];
    CHECK(dvd == 0 && w.magicNumb == static_cast<int8_t>(kDmtpMagicV2) &&
              w.topicId == kTopicVirtualComm && w.businessId == kBusinessRil0 &&
              w.msgId == 101 && w.serialNumb == ser2 && w.data == remoteReq.data,
          "V2 DmtpFrameWrapper matches donor magic 0x56 & fields");

    // Inbound V1 receiveFromNetwork delivers to provider session
    DmtpFrame inbound;
    inbound.magic = kDmtpMagicV1;
    inbound.topicId = kTopicVirtualComm;
    inbound.businessId = kBusinessRil0;
    inbound.msgType = kMsgTypeRequest;
    inbound.reply = 55;
    inbound.serialNumb = 888;
    inbound.msgId = 202;
    inbound.data = {9, 8, 7};
    core.receiveFromNetwork(1, serializeDmtpFrame(inbound));
    CHECK(appEp->receivedMessages.size() == 1, "receiveFromNetwork delivered to ril0 provider");
    CHECK(appEp->receivedMessages[0].first == appSid &&
              appEp->receivedMessages[0].second.local == false &&
              appEp->receivedMessages[0].second.msgId == 202 &&
              appEp->receivedMessages[0].second.reserve == 888 &&
              appEp->receivedMessages[0].second.data == inbound.data,
          "inbound V1 message fields exact");

    // Inbound V2 receiveFromDev delivers to provider session
    CoreDmtpFrameWrapper inW;
    inW.magicNumb = static_cast<int8_t>(kDmtpMagicV2);
    inW.topicId = kTopicVirtualComm;
    inW.businessId = kBusinessRil0;
    inW.msgType = kMsgTypeRequest;
    inW.reply = 66;
    inW.serialNumb = 999;
    inW.msgId = 203;
    inW.data = {4, 5};
    inW.dataSize = 2;
    core.receiveFromDev(0, inW);
    CHECK(appEp->receivedMessages.size() == 2 &&
              appEp->receivedMessages[1].second.msgId == 203 &&
              appEp->receivedMessages[1].second.reserve == 999,
          "inbound V2 receiveFromDev delivered to ril0 provider");

    // System message 64538 (TOPICBUSINESS) updates remoteTopicBusiness & notifies clients
    std::map<std::string, std::set<std::string>> peerTopics;
    peerTopics["virtualcomm"] = {"phone"};
    auto peerPb = encodeTopicBusiness(peerTopics);
    CoreDmtpFrameWrapper sysSync;
    sysSync.topicId = kTopicVirtualComm;
    sysSync.businessId = kBusinessCommCenter;
    sysSync.msgType = kMsgTypeCommand;
    sysSync.msgId = kSystemMsgTopicBusiness;
    sysSync.data = peerPb;
    sysSync.dataSize = static_cast<int32_t>(peerPb.size());
    core.receiveFromDev(0, sysSync);
    CHECK(core.getRemoteTopicBusiness() == peerPb, "getRemoteTopicBusiness cached peer protobuf");
    CHECK(!appEp->remoteTopicEvents.empty() && appEp->remoteTopicEvents.back() == peerPb,
          "clients notified onRemoteTopicBusinessChanged");

    // System message 64535 (PEER_COMMCENTER_DIED) emits {0x5E, 0xA1} sentinel
    CoreDmtpFrameWrapper sysDied;
    sysDied.topicId = kTopicVirtualComm;
    sysDied.businessId = kBusinessCommCenter;
    sysDied.msgType = kMsgTypeCommand;
    sysDied.msgId = kSystemMsgIdMin;
    core.receiveFromDev(0, sysDied);
    const std::vector<uint8_t> sentinel = {0x5E, 0xA1};
    CHECK(appEp->remoteTopicEvents.back() == sentinel,
          "peer commcenter died emits {0x5E, 0xA1} sentinel");

    // Malformed receiveFromNetwork does not crash or corrupt state
    core.receiveFromNetwork(0, {0x55});
    core.receiveFromNetwork(1, {0x55, 0xFF});
    auto stats = core.getTransporStats();
    CHECK(stats.txCount >= 2 && stats.rxCount >= 4, "transport stats track tx/rx counts");
}

void testStateNotificationsAndReentrancy() {
    DmtpCore core;
    auto ep = std::make_shared<MockEndpoint>();
    int32_t cid = core.connect("state_client", ep);

    // Power save mode
    CHECK(!core.isPowerSaveMode(), "power save initially false");
    core.notifyPowerSaveMode(false, false);
    CHECK(core.isPowerSaveMode(), "power save true when both screens off");
    CHECK(ep->powerSaveEvents.size() == 1 &&
              !ep->powerSaveEvents[0].first && !ep->powerSaveEvents[0].second,
          "power save callback fired");
    core.notifyPowerSaveMode(true, false);
    CHECK(!core.isPowerSaveMode(), "power save false when local screen on");

    // VirtualComm capability (donor strictly requires length == 4)
    CHECK(core.getVirtualCommCapability().empty(), "capability empty initially");
    core.notifyVirtualCommCapability({true, false});  // wrong size ignored
    CHECK(core.getVirtualCommCapability().empty() && ep->capEvents.empty(),
          "capability with size != 4 ignored");
    const std::vector<bool> cap4 = {true, true, false, true};
    core.notifyVirtualCommCapability(cap4);
    CHECK(core.getVirtualCommCapability() == cap4, "capability size==4 stored");
    CHECK(ep->capEvents.size() == 1 && ep->capEvents[0] == cap4, "capability callback fired");

    // Audio focus device
    core.notifyFocusAudioDevice(5);
    CHECK(ep->audioEvents.size() == 1 && ep->audioEvents[0] == 5, "audio focus callback fired");

    // Callback re-entrancy check: calling isChannelAvailable() inside onChannelAvailableChanged must NOT deadlock!
    bool hookRead = false;
    ep->onChannelHook = [&](bool) {
        hookRead = core.isChannelAvailable();
    };
    core.registerAsChannel(cid);
    core.enableChannel(cid, true);
    CHECK(hookRead == true, "callback invoked outside mutex (re-entrant query does not deadlock)");
}

void testConcurrencyStress() {
    DmtpCore core;
    std::atomic<int> okCount{0};
    std::vector<std::thread> threads;
    for (int t = 0; t < 6; ++t) {
        threads.emplace_back([&, t]() {
            auto ep = std::make_shared<MockEndpoint>();
            int32_t cid = core.connect("worker-" + std::to_string(t), ep);
            if (cid <= 0) return;
            for (int i = 0; i < 40; ++i) {
                int32_t sid = core.openSession(cid, kSessionTypeDefault, "virtualcomm", "ril0", true, 3);
                if (sid > 0) {
                    CoreDmtpMessage m;
                    m.msgType = kMsgTypeBroadcast;
                    m.local = true;
                    m.msgId = i;
                    m.data = {static_cast<uint8_t>(t), static_cast<uint8_t>(i)};
                    core.sendMessage(sid, m, 3);
                    core.closeSession(sid);
                }
            }
            core.disConnect(cid);
            ++okCount;
        });
    }
    for (auto& th : threads) {
        th.join();
    }
    CHECK(okCount.load() == 6, "6 concurrent worker threads completed cleanly");
    CHECK(core.clientCount() == 0, "all concurrent clients cleaned up");
    // Concurrency & stress
    CHECK(core.sessionCount() == 1, "only internal commcenter session remains after stress");
}

void testRegressionEdgeCases() {
    // 1. Sentinel clientId == -1 must NOT match uninitialized mChannelClientId == -1
    //    or poison mChannelEnabled / emit spurious broadcasts.
    {
        DmtpCore core;
        auto ep1 = std::make_shared<MockEndpoint>();
        auto ep2 = std::make_shared<MockEndpoint>();
        int32_t cid1 = core.connect("c1", ep1);
        int32_t cid2 = core.connect("c2", ep2);

        core.enableChannel(-1, true);
        core.notifyDeviceState(-1, 0, true, 2);
        CHECK(core.disConnect(-1) == kErrNoErr, "disConnect(-1) safe no-op");
        CHECK(core.unRegitsterChannel(-1) == kErrNoErr, "unRegitsterChannel(-1) safe no-op");
        CHECK(ep1->channelEvents.empty() && ep2->channelEvents.empty(),
              "invalid clientId=-1 emits zero spurious channel callbacks");
        CHECK(!core.isChannelAvailable(), "channel remains unavailable after -1 calls");

        // Subsequent legitimate registerAsChannel must start disabled (not poisoned!)
        CHECK(core.registerAsChannel(cid1) == kErrNoErr, "registerAsChannel(cid1) ok");
        CHECK(!core.isChannelAvailable(),
              "channel still unavailable after registerAsChannel (mChannelEnabled not poisoned)");
        core.enableChannel(cid1, true);
        CHECK(core.isChannelAvailable(), "channel enabled by real owner");

        // Switching channel owner resets enabled state and broadcasts false
        CHECK(core.registerAsChannel(cid2) == kErrNoErr, "channel takeover by cid2 ok");
        CHECK(!core.isChannelAvailable(), "channel disabled on owner switch");
        CHECK(!ep1->channelEvents.empty() && ep1->channelEvents.back() == false,
              "clients notified false on channel owner switch");
    }

    // 2. Large payloads (> 65535 bytes) preserved intact on local and V2 DmtpFrameWrapper paths
    {
        DmtpCore core;
        auto chanEp = std::make_shared<MockEndpoint>();
        auto provEp = std::make_shared<MockEndpoint>();
        auto callEp = std::make_shared<MockEndpoint>();
        int32_t chanCid = core.connect("chan", chanEp);
        int32_t provCid = core.connect("prov", provEp);
        int32_t callCid = core.connect("call", callEp);

        int32_t localProvSid = core.openSession(provCid, kSessionTypeProvider, "virtualcomm", "ril0", true, 3);
        int32_t callSid = core.openSession(callCid, kSessionTypeDefault, "virtualcomm", "ril0", true, 3);
        CHECK(localProvSid > 0 && callSid > 0, "large payload sessions opened");

        std::vector<uint8_t> bigPayload(70000);
        for (size_t i = 0; i < bigPayload.size(); ++i) {
            bigPayload[i] = static_cast<uint8_t>((i * 37) & 0xFF);
        }

        CoreDmtpMessage localBig;
        localBig.msgType = kMsgTypeRequest;
        localBig.local = true;
        localBig.msgId = 500;
        localBig.reply = 1;
        localBig.reserve = kBusinessRil0;
        localBig.data = bigPayload;
        CHECK(core.sendMessage(callSid, localBig, 3) > 0, "local 70KB sendMessage ok");
        CHECK(provEp->receivedMessages.size() == 1 &&
                  provEp->receivedMessages[0].second.data.size() == 70000 &&
                  provEp->receivedMessages[0].second.data == bigPayload,
              "local 70KB payload delivered without 65535B truncation");

        // V2 remote sentToDev & receiveFromDev preserve 70KB payload
        core.registerAsChannel(chanCid);
        core.notifyDeviceState(chanCid, 0, true, 2);
        CoreDmtpMessage remBig = localBig;
        remBig.local = false;
        CHECK(core.sendMessage(callSid, remBig, 3) > 0, "V2 remote 70KB sendMessage ok");
        CHECK(chanEp->devFrames.size() == 1 &&
                  chanEp->devFrames[0].second.dataSize == 70000 &&
                  chanEp->devFrames[0].second.data == bigPayload,
              "V2 sentToDev preserves full 70KB payload and int32 dataSize");

        CoreDmtpFrameWrapper inBig = chanEp->devFrames[0].second;
        core.receiveFromDev(0, inBig);
        CHECK(provEp->receivedMessages.size() == 2 &&
                  provEp->receivedMessages[1].second.data.size() == 70000 &&
                  provEp->receivedMessages[1].second.data == bigPayload,
              "V2 receiveFromDev preserves full 70KB payload");
    }

    // 3. Coexisting local & remote providers are strictly isolated by isLocal,
    //    and cross-topic RESPONSE reply spoofing is rejected.
    {
        DmtpCore core;
        auto localProvEp = std::make_shared<MockEndpoint>();
        auto remoteProvEp = std::make_shared<MockEndpoint>();
        auto callerEp = std::make_shared<MockEndpoint>();

        int32_t lpCid = core.connect("local_prov", localProvEp);
        int32_t rpCid = core.connect("remote_prov", remoteProvEp);
        int32_t cCid = core.connect("caller", callerEp);

        int32_t lpSid = core.openSession(lpCid, kSessionTypeProvider, "virtualcomm", "ril1", true, 3);
        int32_t rpSid = core.openSession(rpCid, kSessionTypeProvider, "virtualcomm", "ril1", false, 3);
        int32_t cSid = core.openSession(cCid, kSessionTypeDefault, "virtualcomm", "ril1", true, 3);
        CHECK(lpSid > 0 && rpSid > 0 && cSid > 0, "coexisting local & remote providers opened");

        // Local request -> ONLY local provider receives it
        CoreDmtpMessage lreq;
        lreq.msgType = kMsgTypeRequest;
        lreq.local = true;
        lreq.msgId = 11;
        lreq.reply = 1;
        lreq.reserve = kBusinessRil1;
        lreq.data = {0x11};
        CHECK(core.sendMessage(cSid, lreq, 3) > 0, "local request sent");
        CHECK(localProvEp->receivedMessages.size() == 1 && remoteProvEp->receivedMessages.empty(),
              "local request isolated to local provider only");

        // Remote inbound frame -> ONLY remote provider receives it
        CoreDmtpFrameWrapper rframe;
        rframe.magicNumb = static_cast<int8_t>(kDmtpMagicV2);
        rframe.topicId = kTopicVirtualComm;
        rframe.businessId = kBusinessRil1;
        rframe.msgType = kMsgTypeRequest;
        rframe.msgId = 22;
        rframe.data = {0x22};
        rframe.dataSize = 1;
        core.receiveFromDev(0, rframe);
        CHECK(remoteProvEp->receivedMessages.size() == 1 && localProvEp->receivedMessages.size() == 1,
              "remote frame isolated to remote provider only");

        // Cross-topic RESPONSE spoof (topic=test, reply=cSid which belongs to virtualcomm) rejected
        CHECK(core.createTopic("test", false, "123", "321") == kErrNoErr, "create test topic");
        CoreDmtpFrameWrapper spoofResp;
        spoofResp.magicNumb = static_cast<int8_t>(kDmtpMagicV2);
        spoofResp.topicId = kTopicTest;
        spoofResp.businessId = kBusinessTest;
        spoofResp.msgType = kMsgTypeResponse;
        spoofResp.reply = cSid;
        spoofResp.msgId = 99;
        spoofResp.data = {0xFF};
        spoofResp.dataSize = 1;
        core.receiveFromDev(0, spoofResp);
        CHECK(callerEp->receivedMessages.empty(), "cross-topic RESPONSE reply rejected");
    }
}

}  // namespace

int main() {
    testWireFrameCodec();
    testTopicBusinessProtobuf();
    testConnectDisconnectAndChannel();
    testSessionsTopicsAndAllBusinesses();
    testLocalRequestResponseCorrelation();
    testRemoteV1V2ChannelAndSystemMsgs();
    testStateNotificationsAndReentrancy();
    testConcurrencyStress();
    testRegressionEdgeCases();

    std::printf("core_test: %d passed, %d failed\n", gPassed, gFailed);
    return gFailed == 0 ? 0 : 1;
}
