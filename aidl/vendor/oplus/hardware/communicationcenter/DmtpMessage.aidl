package vendor.oplus.hardware.communicationcenter;

@VintfStability
parcelable DmtpMessage {
    byte msgType = 0;
    boolean local = false;
    int msgId = 0;
    int reply = 0;
    int reserve = 0;
    byte[] data;
}
