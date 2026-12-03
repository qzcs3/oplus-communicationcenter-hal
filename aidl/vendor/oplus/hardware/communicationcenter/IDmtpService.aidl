package vendor.oplus.hardware.communicationcenter;

import vendor.oplus.hardware.communicationcenter.DmtpFrameWrapper;
import vendor.oplus.hardware.communicationcenter.DmtpMessage;
import vendor.oplus.hardware.communicationcenter.IDmtpClient;
import vendor.oplus.hardware.communicationcenter.TransportStats;

@VintfStability
interface IDmtpService {
    int connect(in String name, in IDmtpClient client);
    int disConnect(int clientId);
    int registerAsChannel(int clientId);
    int unRegitsterChannel(int clientId);
    int openSession(int clientId, int type, in String topic, in String bussiness, boolean local, int qos);
    int closeSession(int sessionId);
    int createTopic(in String topicName, boolean local, in String authKey, in String allowAuth);
    int removeTopic(in String topicName, in String authKey);
    boolean isChannelAvailable();
    byte[] getLocalTopicBusiness();
    byte[] getRemoteTopicBusiness();
    boolean isPowerSaveMode();
    boolean[] getVirtualCommCapability();
    TransportStats getTransporStats();
    void notifyPowerSaveMode(boolean localScreenOn, boolean peerScreenOn);
    void notifyVirtualCommCapability(in boolean[] local);
    void notifyFocusAudioDevice(int audioDevice);
    int sendMessage(int sessionId, in DmtpMessage msg, int qos);
    oneway void enableChannel(int clientId, boolean enalbed);
    oneway void receiveFromNetwork(int sessionId, in byte[] data);
    oneway void receiveDmtpFrameFromNetwork(int sessionId, in DmtpFrameWrapper frame);
    oneway void notifyDeviceState(int clientId, int dvd, boolean enalbed, int version);
    oneway void receiveFromDev(int dvd, in DmtpFrameWrapper frame);
}
