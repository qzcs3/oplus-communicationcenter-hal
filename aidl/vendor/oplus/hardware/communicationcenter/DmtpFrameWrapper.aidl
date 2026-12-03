package vendor.oplus.hardware.communicationcenter;

@VintfStability
parcelable DmtpFrameWrapper {
    byte mMagicNumb = 0;
    int mDataSize = 0;
    byte mTopicId = 0;
    byte mBusinessId = 0;
    byte mMsgType = 0;
    int mReply = 0;
    int mSerialNumb = 0;
    int mMsgId = 0;
    byte[] data;
}
