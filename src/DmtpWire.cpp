#include "DmtpWire.h"

#include <algorithm>
#include <cstring>

namespace oplus_commcenter {

namespace {

inline void writeLe16(std::vector<uint8_t>& out, uint16_t v) {
    out.push_back(static_cast<uint8_t>(v & 0xFF));
    out.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
}

inline uint16_t readLe16(const uint8_t* p) {
    return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
}

void writeVarint(std::vector<uint8_t>& out, uint64_t val) {
    while (val >= 0x80) {
        out.push_back(static_cast<uint8_t>((val & 0x7F) | 0x80));
        val >>= 7;
    }
    out.push_back(static_cast<uint8_t>(val));
}

bool readVarint(const uint8_t* data, size_t len, size_t& pos, uint64_t& out) {
    out = 0;
    unsigned shift = 0;
    for (int i = 0; i < 10; ++i) {
        if (pos >= len) {
            return false;
        }
        uint8_t b = data[pos++];
        out |= static_cast<uint64_t>(b & 0x7F) << shift;
        if ((b & 0x80) == 0) {
            return true;
        }
        shift += 7;
    }
    return false;
}

bool skipUnknownField(const uint8_t* data, size_t len, size_t& pos, uint32_t wireType) {
    uint64_t tmp = 0;
    switch (wireType) {
        case 0:  // varint
            return readVarint(data, len, pos, tmp);
        case 1:  // 64-bit
            if (len - pos < 8) return false;
            pos += 8;
            return true;
        case 2:  // length-delimited
            if (!readVarint(data, len, pos, tmp)) return false;
            if (tmp > len - pos) return false;
            pos += static_cast<size_t>(tmp);
            return true;
        case 5:  // 32-bit
            if (len - pos < 4) return false;
            pos += 4;
            return true;
        default:
            return false;
    }
}

void writeLengthDelimited(std::vector<uint8_t>& out, uint8_t tag, const void* ptr, size_t n) {
    out.push_back(tag);
    writeVarint(out, static_cast<uint64_t>(n));
    const auto* bytes = static_cast<const uint8_t*>(ptr);
    out.insert(out.end(), bytes, bytes + n);
}

bool decodeTopicBusinessItem(const uint8_t* data, size_t len, TopicBusinessItem& item) {
    size_t pos = 0;
    while (pos < len) {
        uint64_t tag = 0;
        if (!readVarint(data, len, pos, tag)) {
            return false;
        }
        uint32_t fieldNum = static_cast<uint32_t>(tag >> 3);
        uint32_t wireType = static_cast<uint32_t>(tag & 0x7);
        if (fieldNum == 1 && wireType == 2) {
            uint64_t slen = 0;
            if (!readVarint(data, len, pos, slen) || slen > len - pos) {
                return false;
            }
            item.topic.assign(reinterpret_cast<const char*>(data + pos), static_cast<size_t>(slen));
            pos += static_cast<size_t>(slen);
        } else if (fieldNum == 2 && wireType == 2) {
            uint64_t slen = 0;
            if (!readVarint(data, len, pos, slen) || slen > len - pos) {
                return false;
            }
            item.businesses.emplace(reinterpret_cast<const char*>(data + pos),
                                    static_cast<size_t>(slen));
            pos += static_cast<size_t>(slen);
        } else {
            if (!skipUnknownField(data, len, pos, wireType)) {
                return false;
            }
        }
    }
    return true;
}

}  // namespace

std::vector<uint8_t> serializeDmtpFrame(const DmtpFrame& frame) {
    const size_t payloadLen = std::min(frame.data.size(), kDmtpMaxPayloadSize);
    std::vector<uint8_t> out;
    out.reserve(kDmtpFrameHeadSize + payloadLen);

    out.push_back(frame.magic);
    writeLe16(out, static_cast<uint16_t>(payloadLen));
    out.push_back(frame.topicId);
    out.push_back(frame.businessId);
    out.push_back(frame.msgType);
    writeLe16(out, frame.reply);
    writeLe16(out, frame.serialNumb);
    writeLe16(out, frame.msgId);
    if (payloadLen > 0) {
        out.insert(out.end(), frame.data.begin(), frame.data.begin() + payloadLen);
    }
    return out;
}

std::optional<DmtpFrame> deserializeDmtpFrame(const std::vector<uint8_t>& raw) {
    if (raw.size() < kDmtpFrameHeadSize) {
        return std::nullopt;
    }

    const uint8_t* p = raw.data();
    DmtpFrame frame;
    frame.magic = p[0];
    frame.dataSize = readLe16(p + 1);
    frame.topicId = p[3];
    frame.businessId = p[4];
    frame.msgType = p[5];
    frame.reply = readLe16(p + 6);
    frame.serialNumb = readLe16(p + 8);
    frame.msgId = readLe16(p + 10);

    const size_t available = raw.size() - kDmtpFrameHeadSize;
    if (frame.dataSize > available) {
        return std::nullopt;
    }
    if (frame.dataSize > 0) {
        frame.data.assign(p + kDmtpFrameHeadSize, p + kDmtpFrameHeadSize + frame.dataSize);
    }
    return frame;
}

std::vector<uint8_t> encodeTopicBusiness(
        const std::map<std::string, std::set<std::string>>& topicMap) {
    std::vector<uint8_t> out;
    // Field 1 (varint, tag 0x08): num = count of topics
    out.push_back(0x08);
    writeVarint(out, static_cast<uint64_t>(topicMap.size()));

    // Field 2 (repeated message, tag 0x12): TopicBusinessItem
    for (const auto& [topic, businesses] : topicMap) {
        std::vector<uint8_t> itemBuf;
        // Item field 1 (string, tag 0x0A): topic
        writeLengthDelimited(itemBuf, 0x0A, topic.data(), topic.size());
        // Item field 2 (repeated string, tag 0x12): business
        for (const auto& biz : businesses) {
            if (!biz.empty()) {
                writeLengthDelimited(itemBuf, 0x12, biz.data(), biz.size());
            }
        }
        writeLengthDelimited(out, 0x12, itemBuf.data(), itemBuf.size());
    }
    return out;
}

std::optional<TopicBusinessMessage> decodeTopicBusiness(const std::vector<uint8_t>& bytes) {
    TopicBusinessMessage msg;
    const uint8_t* data = bytes.data();
    const size_t len = bytes.size();
    size_t pos = 0;

    while (pos < len) {
        uint64_t tag = 0;
        if (!readVarint(data, len, pos, tag)) {
            return std::nullopt;
        }
        uint32_t fieldNum = static_cast<uint32_t>(tag >> 3);
        uint32_t wireType = static_cast<uint32_t>(tag & 0x7);

        if (fieldNum == 1 && wireType == 0) {
            uint64_t num = 0;
            if (!readVarint(data, len, pos, num)) {
                return std::nullopt;
            }
            msg.num = static_cast<int32_t>(num);
        } else if (fieldNum == 2 && wireType == 2) {
            uint64_t itemLen = 0;
            if (!readVarint(data, len, pos, itemLen) || itemLen > len - pos) {
                return std::nullopt;
            }
            TopicBusinessItem item;
            if (!decodeTopicBusinessItem(data + pos, static_cast<size_t>(itemLen), item)) {
                return std::nullopt;
            }
            msg.items.push_back(std::move(item));
            pos += static_cast<size_t>(itemLen);
        } else {
            if (!skipUnknownField(data, len, pos, wireType)) {
                return std::nullopt;
            }
        }
    }
    return msg;
}

}  // namespace oplus_commcenter
