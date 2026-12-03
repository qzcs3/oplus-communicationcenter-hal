package vendor.oplus.hardware.communicationcenter;

@VintfStability
parcelable TransportStats {
    long mTxCount = 0;
    long mRxCount = 0;
    long mLossCount = 0;
    int mCurSpeed = 0;
    long mCurDelay = 0;
    int mNetworkCondition = 0;
}
