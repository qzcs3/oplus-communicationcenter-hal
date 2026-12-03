#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace oplus_commcenter {

// 12-byte little-endian DMTP frame header (verified against donor libdmtp.so
// DmtpFrame::unSerialze @ 0x10b5a0 and VirtualCommService DmtpFrame.java).
constexpr uint8_t kDmtpMagicV1 = 0x55;  // 'U' — V1 raw network frame
constexpr uint8_t kDmtpMagicV2 = 0x56;  // 'V' — V2 DmtpFrameWrapper sentToDev
constexpr size_t kDmtpFrameHeadSize = 12;
constexpr size_t kDmtpMaxPayloadSize = 65535;

struct DmtpFrame {
    uint8_t magic = kDmtpMagicV1;
    uint16_t dataSize = 0;
    uint8_t topicId = 0;
    uint8_t businessId = 0;
    uint8_t msgType = 0;
    uint16_t reply = 0;
    uint16_t serialNumb = 0;
    uint16_t msgId = 0;
    std::vector<uint8_t> data;
};

// Serialize a DmtpFrame into 12-byte LE header + payload bytes.
// Truncates payload length cleanly to kDmtpMaxPayloadSize if exceeded.
std::vector<uint8_t> serializeDmtpFrame(const DmtpFrame& frame);

// Deserialize a 12-byte LE header + payload into DmtpFrame.
// Returns std::nullopt if input is shorter than 12 bytes or declared dataSize
// exceeds remaining payload bytes.
std::optional<DmtpFrame> deserializeDmtpFrame(const std::vector<uint8_t>& raw);

// Protobuf wire encoding/decoding for com.oplus.dmtp.protobuf.TopicBusiness
// (verified against donor libdmtp-protos-lite.so _InternalSerialize/_InternalParse):
//   message TopicBusiness {
//     optional int32 num = 1;                // wire tag 0x08 (varint)
//     repeated TopicBusinessItem item = 2;   // wire tag 0x12 (len-delimited)
//   }
//   message TopicBusinessItem {
//     optional string topic = 1;             // wire tag 0x0A (len-delimited)
//     repeated string business = 2;          // wire tag 0x12 (len-delimited)
//   }
struct TopicBusinessItem {
    std::string topic;
    std::set<std::string> businesses;
};

struct TopicBusinessMessage {
    int32_t num = 0;
    std::vector<TopicBusinessItem> items;
};

std::vector<uint8_t> encodeTopicBusiness(const std::map<std::string, std::set<std::string>>& topicMap);
std::optional<TopicBusinessMessage> decodeTopicBusiness(const std::vector<uint8_t>& bytes);

}  // namespace oplus_commcenter
