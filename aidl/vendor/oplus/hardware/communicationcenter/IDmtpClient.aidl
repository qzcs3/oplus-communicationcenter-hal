package vendor.oplus.hardware.communicationcenter;

import vendor.oplus.hardware.communicationcenter.DmtpFrameWrapper;
import vendor.oplus.hardware.communicationcenter.DmtpMessage;
import vendor.oplus.hardware.communicationcenter.TransportStats;

@VintfStability
oneway interface IDmtpClient {
    void onChannelAvailableChanged(boolean available);
    void onFocusAudioDeviceChanged(int audioDevice);
    void onPowerSaveModeChanged(boolean localScreenOn, boolean peerScreenOn);
    void onLocalTopicBusinessChanged(in byte[] topicBusiness);
    void onRemoteTopicBusinessChanged(in byte[] topicBusiness);
    void onTransporStatsChanged(in TransportStats stats);
    void onVirtualCommCapabilityChanged(in boolean[] capability);
    void receiveMessage(int sessionId, in DmtpMessage msg);
    void sentToNetwork(in byte[] data);
    void sentToDev(int dvd, in DmtpFrameWrapper frame);
}
