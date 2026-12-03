// Real ARM64 on-device Binder IPC verification probe for ColorOS 17 V2
// vendor.oplus.hardware.communicationcenter.IDmtpService.
//
// Instantiates DmtpService in-process, wraps its AIBinder* through a real
// BpDmtpService proxy (forcing genuine AParcel marshalling/unmarshalling across
// Binder), registers BnDmtpClient callbacks, and exercises all V2 RPCs.
#include "DmtpService.h"
#include "DmtpWire.h"

#include <aidl/vendor/oplus/hardware/communicationcenter/BnDmtpClient.h>
#include <aidl/vendor/oplus/hardware/communicationcenter/BpDmtpClient.h>
#include <aidl/vendor/oplus/hardware/communicationcenter/BpDmtpService.h>
#include <aidl/vendor/oplus/hardware/communicationcenter/DmtpConstants.h>
#include <android/binder_manager.h>
#include <android/binder_process.h>

#include <atomic>
#include <cstdio>
#include <dlfcn.h>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

using namespace aidl::vendor::oplus::hardware::communicationcenter;

namespace {

int gPass = 0;
int gFail = 0;

void check(bool cond, const char* name) {
    if (cond) {
        ++gPass;
        std::printf("PASS  %s\n", name);
    } else {
        ++gFail;
        std::printf("FAIL  %s\n", name);
    }
}

class ProbeClient final : public BnDmtpClient {
public:
    ndk::ScopedAStatus onChannelAvailableChanged(bool available) override {
        std::lock_guard<std::mutex> lk(mu);
        channelEvents.push_back(available);
        return ndk::ScopedAStatus::ok();
    }
    ndk::ScopedAStatus onFocusAudioDeviceChanged(int32_t audioDevice) override {
        std::lock_guard<std::mutex> lk(mu);
        audioEvents.push_back(audioDevice);
        return ndk::ScopedAStatus::ok();
    }
    ndk::ScopedAStatus onPowerSaveModeChanged(bool localScreenOn, bool peerScreenOn) override {
        std::lock_guard<std::mutex> lk(mu);
        powerEvents.emplace_back(localScreenOn, peerScreenOn);
        return ndk::ScopedAStatus::ok();
    }
    ndk::ScopedAStatus onLocalTopicBusinessChanged(const std::vector<uint8_t>& tb) override {
        std::lock_guard<std::mutex> lk(mu);
        localTbEvents.push_back(tb);
        return ndk::ScopedAStatus::ok();
    }
    ndk::ScopedAStatus onRemoteTopicBusinessChanged(const std::vector<uint8_t>& tb) override {
        std::lock_guard<std::mutex> lk(mu);
        remoteTbEvents.push_back(tb);
        return ndk::ScopedAStatus::ok();
    }
    ndk::ScopedAStatus onTransporStatsChanged(const TransportStats&) override {
        return ndk::ScopedAStatus::ok();
    }
    ndk::ScopedAStatus onVirtualCommCapabilityChanged(const std::vector<bool>& cap) override {
        std::lock_guard<std::mutex> lk(mu);
        capEvents.push_back(cap);
        return ndk::ScopedAStatus::ok();
    }
    ndk::ScopedAStatus receiveMessage(int32_t sessionId, const DmtpMessage& msg) override {
        std::lock_guard<std::mutex> lk(mu);
        msgs.emplace_back(sessionId, msg);
        return ndk::ScopedAStatus::ok();
    }
    ndk::ScopedAStatus sentToNetwork(const std::vector<uint8_t>& data) override {
        std::lock_guard<std::mutex> lk(mu);
        netFrames.push_back(data);
        return ndk::ScopedAStatus::ok();
    }
    ndk::ScopedAStatus sentToDev(int32_t dvd, const DmtpFrameWrapper& frame) override {
        std::lock_guard<std::mutex> lk(mu);
        devFrames.emplace_back(dvd, frame);
        return ndk::ScopedAStatus::ok();
    }

    std::mutex mu;
    std::vector<bool> channelEvents;
    std::vector<int32_t> audioEvents;
    std::vector<std::pair<bool, bool>> powerEvents;
    std::vector<std::vector<uint8_t>> localTbEvents;
    std::vector<std::vector<uint8_t>> remoteTbEvents;
    std::vector<std::vector<bool>> capEvents;
    std::vector<std::pair<int32_t, DmtpMessage>> msgs;
    std::vector<std::vector<uint8_t>> netFrames;
    std::vector<std::pair<int32_t, DmtpFrameWrapper>> devFrames;
};

}  // namespace

int main() {
    ABinderProcess_setThreadPoolMaxThreadCount(2);
    ABinderProcess_startThreadPool();

    auto core = std::make_shared<oplus_commcenter::DmtpCore>();
    auto impl = ndk::SharedRefBase::make<DmtpService>(core);
    ndk::SpAIBinder rawBinder = impl->asBinder();
    auto proxy = ndk::SharedRefBase::make<BpDmtpService>(rawBinder);

    // 1. Version & VINTF Hash over real Binder IPC
    int32_t ver = -1;
    std::string hash;
    check(proxy->getInterfaceVersion(&ver).isOk() && ver == 2, "getInterfaceVersion == 2");
    check(proxy->getInterfaceHash(&hash).isOk() &&
              hash == "9b34403489135abb50dceaef4d0ab0929419e944",
          "getInterfaceHash == 9b34403489135abb50dceaef4d0ab0929419e944");

    // 2. Client connect & duplicate rejection
    auto c1 = ndk::SharedRefBase::make<ProbeClient>();
    auto c2 = ndk::SharedRefBase::make<ProbeClient>();
    int32_t cid1 = -1;
    int32_t cid2 = -1;
    int32_t dupRet = 0;
    check(proxy->connect("com.oplus.subsys", c1, &cid1).isOk() && cid1 > 0, "connect c1 > 0");
    check(proxy->connect("com.oplus.virtualcomm", c2, &cid2).isOk() && cid2 > 0 && cid2 != cid1,
          "connect c2 > 0 distinct");
    check(proxy->connect("dup", c1, &dupRet).isOk() && dupRet == -4, "duplicate connect -> -4");

    // 3. Channel registration & V1/V2 availability
    int32_t ret = -1;
    bool avail = true;
    check(proxy->isChannelAvailable(&avail).isOk() && !avail, "channel initially unavailable");
    check(proxy->registerAsChannel(cid1, &ret).isOk() && ret == 0, "registerAsChannel ok");
    check(proxy->enableChannel(cid1, true).isOk(), "oneway enableChannel(true) ok");
    check(proxy->isChannelAvailable(&avail).isOk() && avail, "channel available after enable");
    check(!c2->channelEvents.empty() && c2->channelEvents.back() == true,
          "c2 received onChannelAvailableChanged(true)");

    // 4. Local topic business protobuf
    std::vector<uint8_t> localTb;
    check(proxy->getLocalTopicBusiness(&localTb).isOk() && !localTb.empty(),
          "getLocalTopicBusiness non-empty");
    auto decodedTb = oplus_commcenter::decodeTopicBusiness(localTb);
    check(decodedTb.has_value() && decodedTb->num == 1 &&
              decodedTb->items[0].topic == "virtualcomm",
          "getLocalTopicBusiness protobuf valid");

    // 5. Open sessions & local request/response round-trip
    int32_t provSid = -1;
    int32_t reqSid = -1;
    check(proxy->openSession(cid2, 2, "virtualcomm", "ril0", true, 3, &provSid).isOk() && provSid > 0,
          "openSession provider ril0");
    check(proxy->openSession(cid1, 1, "virtualcomm", "ril0", true, 3, &reqSid).isOk() && reqSid > 0,
          "openSession caller ril0");

    DmtpMessage req;
    req.msgType = 2;
    req.local = true;
    req.msgId = 42;
    req.reply = 1;
    req.reserve = 2;
    req.data = {0xAA, 0xBB, 0xCC};
    int32_t serial = -1;
    check(proxy->sendMessage(reqSid, req, 3, &serial).isOk() && serial > 0, "local sendMessage ok");
    check(!c2->msgs.empty() && c2->msgs.back().first == provSid &&
              c2->msgs.back().second.reserve == serial &&
              c2->msgs.back().second.reply == reqSid &&
              c2->msgs.back().second.data == req.data,
          "provider received exact DmtpMessage over Binder");

    // 6. V2 notifyDeviceState + remote sendMessage -> sentToDev(magic 0x56)
    check(proxy->notifyDeviceState(cid1, 0, true, 2).isOk(), "oneway notifyDeviceState(v2) ok");
    DmtpMessage remReq = req;
    remReq.local = false;
    int32_t remSerial = -1;
    check(proxy->sendMessage(reqSid, remReq, 3, &remSerial).isOk() && remSerial > 0,
          "remote V2 sendMessage ok");
    check(!c1->devFrames.empty() && c1->devFrames.back().second.mMagicNumb == 0x56 &&
              c1->devFrames.back().second.mSerialNumb == remSerial,
          "channel received V2 DmtpFrameWrapper via sentToDev");

    // 7. V2 receiveFromDev (peer died sentinel & normal delivery)
    DmtpFrameWrapper sysDied;
    sysDied.mTopicId = 1;
    sysDied.mBusinessId = 9;
    sysDied.mMsgType = 1;
    sysDied.mMsgId = 64535;
    check(proxy->receiveFromDev(0, sysDied).isOk(), "oneway receiveFromDev(peerDied) ok");
    const std::vector<uint8_t> expectedSentinel = {0x5E, 0xA1};
    check(!c2->remoteTbEvents.empty() && c2->remoteTbEvents.back() == expectedSentinel,
          "c2 received peer-died {0x5E, 0xA1} sentinel");

    // 8. State APIs: power save, capability, audio focus, transport stats
    bool ps = true;
    check(proxy->notifyPowerSaveMode(false, false).isOk(), "notifyPowerSaveMode(false,false) ok");
    check(proxy->isPowerSaveMode(&ps).isOk() && ps == true, "isPowerSaveMode == true");
    const std::vector<bool> cap = {true, false, true, false};
    std::vector<bool> gotCap;
    check(proxy->notifyVirtualCommCapability(cap).isOk(), "notifyVirtualCommCapability ok");
    check(proxy->getVirtualCommCapability(&gotCap).isOk() && gotCap == cap,
          "getVirtualCommCapability round-trip");
    check(proxy->notifyFocusAudioDevice(1).isOk() && !c2->audioEvents.empty() &&
              c2->audioEvents.back() == 1,
          "notifyFocusAudioDevice delivered");
    TransportStats stats;
    check(proxy->getTransporStats(&stats).isOk() && stats.mTxCount >= 2 && stats.mRxCount >= 1,
          "getTransporStats ok");

    // 9. Topic create/remove + cleanup
    check(proxy->createTopic("test", true, "123", "321", &ret).isOk() && ret == 0,
          "createTopic(test) ok");
    check(proxy->removeTopic("test", "123", &ret).isOk() && ret == 0, "removeTopic(test) ok");
    check(proxy->closeSession(reqSid, &ret).isOk() && ret == 0, "closeSession ok");
    check(proxy->unRegitsterChannel(cid1, &ret).isOk() && ret == 0, "unRegitsterChannel ok");
    check(proxy->disConnect(cid1, &ret).isOk() && ret == 0, "disConnect c1 ok");
    check(proxy->disConnect(cid2, &ret).isOk() && ret == 0, "disConnect c2 ok");

    // 10. Regression: -1 sentinel must not poison channel state & >65535B V2 payload preserved
    check(proxy->enableChannel(-1, true).isOk(), "enableChannel(-1, true) does not crash");
    check(proxy->isChannelAvailable(&avail).isOk() && !avail,
          "channel unavailable after enableChannel(-1, true)");
    int32_t cid3 = -1;
    auto c3 = ndk::SharedRefBase::make<ProbeClient>();
    check(proxy->connect("sentinel_check", c3, &cid3).isOk() && cid3 > 0, "connect c3 ok");
    check(proxy->registerAsChannel(cid3, &ret).isOk() && ret == 0, "registerAsChannel(c3) ok");
    check(proxy->isChannelAvailable(&avail).isOk() && !avail,
          "channel remains disabled after registerAsChannel (no -1 poisoning)");
    check(proxy->notifyDeviceState(cid3, 0, true, 2).isOk(), "notifyDeviceState(c3, v2, true) ok");
    int32_t bigSid = -1;
    check(proxy->openSession(cid3, 1, "virtualcomm", "ril0", false, 3, &bigSid).isOk() && bigSid > 0,
          "openSession for 70KB V2 payload ok");
    DmtpMessage bigMsg;
    bigMsg.msgType = 2;
    bigMsg.local = false;
    bigMsg.msgId = 777;
    bigMsg.reply = 1;
    bigMsg.reserve = 2;
    bigMsg.data.assign(70000, 0x5A);
    int32_t bigSerial = -1;
    check(proxy->sendMessage(bigSid, bigMsg, 3, &bigSerial).isOk() && bigSerial > 0,
          "sendMessage 70KB V2 payload over Binder ok");
    check(!c3->devFrames.empty() && c3->devFrames.back().second.mDataSize == 70000 &&
              c3->devFrames.back().second.data.size() == 70000,
          "V2 sentToDev preserved full 70KB payload over Binder");
    check(proxy->disConnect(cid3, &ret).isOk() && ret == 0, "disConnect c3 ok");

    // 11. Live Android 17 libbinder_ndk DeathRecipient setOnUnlinked + remote binder link/unlink
    using SetOnUnlinkedFn = void (*)(AIBinder_DeathRecipient*, void (*)(void*));
    auto setOnUnlinked = reinterpret_cast<SetOnUnlinkedFn>(
        dlsym(RTLD_DEFAULT, "AIBinder_DeathRecipient_setOnUnlinked"));
    check(setOnUnlinked != nullptr,
          "dlsym(AIBinder_DeathRecipient_setOnUnlinked) resolved on target");
    if (setOnUnlinked != nullptr) {
        static std::atomic<int> unlinkedCalls{0};
        unlinkedCalls.store(0);
        auto* dr = AIBinder_DeathRecipient_new([](void*) {});
        setOnUnlinked(dr, [](void*) { unlinkedCalls.fetch_add(1); });
        int dummyCookie = 0;
        // Calling linkToDeath on a local binder fails (STATUS_INVALID_OPERATION) and
        // MUST synchronously invoke onUnlinked exactly once on Android 13+ libbinder_ndk.
        binder_status_t failSt = AIBinder_linkToDeath(rawBinder.get(), dr, &dummyCookie);
        check(failSt != STATUS_OK && unlinkedCalls.load() == 1,
              "failed AIBinder_linkToDeath invokes onUnlinked exactly once (no double-free)");
        AIBinder_DeathRecipient_delete(dr);
    }

    // Exercise DmtpService::connect + disConnect against a genuine remote binder (isRemote==true)
    ndk::SpAIBinder remoteRef(
        AServiceManager_checkService("vendor.oplus.hardware.stability.oplus_project.IOplusProject/default"));
    if (remoteRef.get() != nullptr && AIBinder_isRemote(remoteRef.get())) {
        auto remoteCli = ndk::SharedRefBase::make<BpDmtpClient>(remoteRef);
        int32_t remoteCid = -1;
        check(impl->connect("remote_link_test", remoteCli, &remoteCid).isOk() &&
                  remoteCid > 0 && core->clientCount() == 1,
              "DmtpService::connect with real remote binder (AIBinder_linkToDeath STATUS_OK)");
        int32_t remoteDup = 0;
        check(impl->connect("remote_link_dup", remoteCli, &remoteDup).isOk() &&
                  remoteDup == -4 && core->clientCount() == 1,
              "DmtpService::connect rejects duplicate real remote binder (-4)");
        check(impl->disConnect(remoteCid, &ret).isOk() && ret == 0 && core->clientCount() == 0,
              "DmtpService::disConnect unlinks real remote binder & cleans up cleanly");
    }

    std::printf("\nv2_local_probe: %d passed, %d failed\n", gPass, gFail);
    return gFail == 0 ? 0 : 1;
}
