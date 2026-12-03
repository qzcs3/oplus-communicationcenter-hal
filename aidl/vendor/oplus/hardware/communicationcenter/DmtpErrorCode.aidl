package vendor.oplus.hardware.communicationcenter;

@VintfStability
@Backing(type="int")
enum DmtpErrorCode {
    NO_ERR = 0,
    ERR_SERVICE_UNAVAILABLE = -1,
    ERR_UNSUPPORTED = -2,
    ERR_INVAILD_OPERATE = -3,
    ERR_INVAILD_PARAM = -4,
    UNKNOWN_ERROR = -5,
    ERR_URL = 100,
    ERR_SERVICE_DISCONNECTED = 200,
    ERR_TRANSFER_TIMEOUT = 400,
}
