#include "control_parser.h"
#include <sstream>
#include <stdexcept>
#include <cmath>
#include <functional>
#include <algorithm>
#include <limits>

namespace phonecam {

JsonValue JsonParser::parse(const std::string& json) {
    if (json.size() > 65535) return {};
    int depth = 0; bool quoted = false, escaped = false;
    for (char c : json) {
        if (quoted) {
            if (escaped) escaped = false;
            else if (c == '\\') escaped = true;
            else if (c == '"') quoted = false;
        } else if (c == '"') quoted = true;
        else if (c == '{' || c == '[') { if (++depth > 16) return {}; }
        else if (c == '}' || c == ']') { if (--depth < 0) return {}; }
    }
    if (quoted || depth != 0) return {};
    size_t index = 0;
    auto skipWhitespace = [](const std::string& js, size_t& idx) {
        while (idx < js.size() && (js[idx] == ' ' || js[idx] == '\t' || js[idx] == '\n' || js[idx] == '\r')) {
            idx++;
        }
    };

    auto parseString = [](const std::string& js, size_t& idx) -> JsonValue {
        JsonValue val;
        val.type = JsonValue::Type::String;
        idx++; // skip '"'
        std::string s;
        while (idx < js.size()) {
            char c = js[idx];
            if (c == '"') {
                idx++;
                break;
            }
            if (c == '\\' && idx + 1 < js.size()) {
                idx++;
                c = js[idx];
                if (c == 'n') s += '\n';
                else if (c == 'r') s += '\r';
                else if (c == 't') s += '\t';
                else s += c;
            } else {
                s += c;
            }
            idx++;
        }
        val.strVal = s;
        return val;
    };

    auto parseNumber = [](const std::string& js, size_t& idx) -> JsonValue {
        JsonValue val;
        val.type = JsonValue::Type::Number;
        size_t start = idx;
        if (js[idx] == '-') idx++;
        while (idx < js.size() && ((js[idx] >= '0' && js[idx] <= '9') || js[idx] == '.' || js[idx] == 'e' || js[idx] == 'E' || js[idx] == '+' || js[idx] == '-')) {
            idx++;
        }
        std::string s = js.substr(start, idx - start);
        try {
            val.numVal = std::stod(s);
        } catch (...) {
            val.numVal = 0.0;
        }
        return val;
    };

    std::function<JsonValue(const std::string&, size_t&)> parseValue = [&](const std::string& js, size_t& idx) -> JsonValue {
        skipWhitespace(js, idx);
        if (idx >= js.size()) return {};

        char c = js[idx];
        if (c == '{') {
            JsonValue val;
            val.type = JsonValue::Type::Object;
            idx++; // skip '{'
            while (idx < js.size()) {
                skipWhitespace(js, idx);
                if (idx >= js.size()) break;
                if (js[idx] == '}') {
                    idx++;
                    break;
                }
                if (js[idx] != '"') break;
                JsonValue keyVal = parseString(js, idx);
                skipWhitespace(js, idx);
                if (idx >= js.size() || js[idx] != ':') break;
                idx++; // skip ':'
                JsonValue memberVal = parseValue(js, idx);
                val.objVal[keyVal.strVal] = memberVal;

                skipWhitespace(js, idx);
                if (idx >= js.size()) break;
                if (js[idx] == ',') {
                    idx++;
                } else if (js[idx] == '}') {
                    idx++;
                    break;
                } else {
                    break;
                }
            }
            return val;
        } else if (c == '[') {
            JsonValue val;
            val.type = JsonValue::Type::Array;
            idx++; // skip '['
            while (idx < js.size()) {
                skipWhitespace(js, idx);
                if (idx >= js.size()) break;
                if (js[idx] == ']') {
                    idx++;
                    break;
                }
                JsonValue item = parseValue(js, idx);
                val.arrVal.push_back(item);

                skipWhitespace(js, idx);
                if (idx >= js.size()) break;
                if (js[idx] == ',') {
                    idx++;
                } else if (js[idx] == ']') {
                    idx++;
                    break;
                } else {
                    break;
                }
            }
            return val;
        } else if (c == '"') {
            return parseString(js, idx);
        } else if (c == '-' || (c >= '0' && c <= '9')) {
            return parseNumber(js, idx);
        } else if (js.compare(idx, 4, "true") == 0) {
            idx += 4;
            JsonValue val;
            val.type = JsonValue::Type::Bool;
            val.boolVal = true;
            return val;
        } else if (js.compare(idx, 5, "false") == 0) {
            idx += 5;
            JsonValue val;
            val.type = JsonValue::Type::Bool;
            val.boolVal = false;
            return val;
        } else if (js.compare(idx, 4, "null") == 0) {
            idx += 4;
            return {};
        }
        return {};
    };

    return parseValue(json, index);
}

ControlMessage parseControlMessage(const std::string& jsonStr) {
    JsonValue root = JsonParser::parse(jsonStr);
    ControlMessage msg;
    msg.version = root["version"].strVal;
    msg.type = root["type"].strVal;
    msg.status = root["status"].strVal;
    msg.deviceName = root["device_name"].strVal;
    msg.transport = root["transport"].strVal;
    auto integer = [](const JsonValue& value) {
        return value.isNumber() && std::isfinite(value.numVal) && value.numVal >= 0 &&
            value.numVal <= std::numeric_limits<int>::max() ? static_cast<int>(value.numVal) : 0;
    };
    msg.streamPort = integer(root["stream_port"]);

    const auto& ladder = root["selected_ladder"];
    if (ladder.isObject()) {
        msg.width = integer(ladder["width"]);
        msg.height = integer(ladder["height"]);
        msg.fps = integer(ladder["fps"]);
        msg.bitrate = integer(ladder["bitrate"]);
    }

    const auto& seqsVal = root["seqs"];
    if (seqsVal.isArray()) {
        for (const auto& item : seqsVal.arrVal) {
            if (item.isNumber() && std::isfinite(item.numVal) && item.numVal >= 0 && item.numVal <= 65535 && msg.seqs.size() < 128) {
                msg.seqs.push_back(static_cast<uint16_t>(item.numVal));
            }
        }
    }

    auto unsignedNumber = [](const JsonValue& value, double upperExclusive) -> uint64_t {
        return value.isNumber() && std::isfinite(value.numVal) && value.numVal >= 0 && value.numVal < upperExclusive
            ? static_cast<uint64_t>(value.numVal) : 0;
    };
    if (root["loss_fraction"].isNumber()) msg.lossFraction = root["loss_fraction"].numVal;
    if (root["jitter_ms"].isNumber()) msg.jitterMs = root["jitter_ms"].numVal;
    msg.feedbackSeq = unsignedNumber(root["seq"], 4294967296.0);
    if (root["nack_rate"].isNumber()) msg.nackRate = root["nack_rate"].numVal;
    if (root["rtt_ms"].isNumber()) msg.rttMs = root["rtt_ms"].numVal;
    if (root["arrival_delta_ms"].isNumber()) msg.arrivalDeltaMs = root["arrival_delta_ms"].numVal;
    if (root["congestion_state"].isString()) msg.congestionState = root["congestion_state"].strVal;
    msg.timestampEcho = unsignedNumber(root["timestamp_echo"], 4294967296.0);
    msg.timestamp = unsignedNumber(root["timestamp"], 18446744073709551616.0);

    if (!std::isfinite(msg.lossFraction) || !std::isfinite(msg.jitterMs) || !std::isfinite(msg.nackRate) ||
        !std::isfinite(msg.rttMs) || !std::isfinite(msg.arrivalDeltaMs)) return {};
    return msg;
}

uint32_t calculateCrc32(const uint8_t* data, size_t len) {
    uint32_t crc = 0xFFFFFFFF;
    for (size_t i = 0; i < len; ++i) {
        crc ^= data[i];
        for (int b = 0; b < 8; ++b) {
            uint32_t mask = -(crc & 1);
            crc = (crc >> 1) ^ (0xEDB88320 & mask);
        }
    }
    return ~crc;
}

bool parseBinaryFeedback(const uint8_t* data, size_t len, ControlMessage& msg) {
    if (!data || len != 32) return false;
    if (data[0] != 'F' || data[1] != 'B' || data[2] != 0x01 || data[3] != 0x01) {
        return false;
    }

    uint32_t computedCrc = calculateCrc32(data, 28);
    uint32_t packetCrc = (static_cast<uint32_t>(data[28]) << 24) |
                         (static_cast<uint32_t>(data[29]) << 16) |
                         (static_cast<uint32_t>(data[30]) << 8) |
                         static_cast<uint32_t>(data[31]);
    if (computedCrc != packetCrc) {
        return false;
    }

    msg.isBinaryFeedback = true;
    msg.version = "1.1";
    msg.type = "feedback";
    msg.feedbackSeq = (static_cast<uint32_t>(data[4]) << 24) |
                       (static_cast<uint32_t>(data[5]) << 16) |
                       (static_cast<uint32_t>(data[6]) << 8) |
                       static_cast<uint32_t>(data[7]);

    uint16_t lossQ16 = (static_cast<uint16_t>(data[8]) << 8) | data[9];
    msg.lossFraction = lossQ16 / 65535.0;

    msg.nackCount = (static_cast<uint16_t>(data[10]) << 8) | data[11];
    msg.nackRate = static_cast<double>(msg.nackCount);

    uint32_t jitterFixed = (static_cast<uint32_t>(data[12]) << 24) |
                           (static_cast<uint32_t>(data[13]) << 16) |
                           (static_cast<uint32_t>(data[14]) << 8) |
                           static_cast<uint32_t>(data[15]);
    msg.jitterMs = jitterFixed / 65536.0;

    uint32_t rttFixed = (static_cast<uint32_t>(data[16]) << 24) |
                        (static_cast<uint32_t>(data[17]) << 16) |
                        (static_cast<uint32_t>(data[18]) << 8) |
                        static_cast<uint32_t>(data[19]);
    msg.rttMs = rttFixed / 65536.0;

    int32_t deltaFixed = static_cast<int32_t>(
        (static_cast<uint32_t>(data[20]) << 24) |
        (static_cast<uint32_t>(data[21]) << 16) |
        (static_cast<uint32_t>(data[22]) << 8) |
        static_cast<uint32_t>(data[23])
    );
    msg.arrivalDeltaMs = deltaFixed / 65536.0;

    if (msg.arrivalDeltaMs > 15.0) {
        msg.congestionState = "overuse";
    } else if (msg.arrivalDeltaMs < -15.0) {
        msg.congestionState = "underuse";
    } else {
        msg.congestionState = "normal";
    }

    msg.timestampEcho = (static_cast<uint32_t>(data[24]) << 24) |
                        (static_cast<uint32_t>(data[25]) << 16) |
                        (static_cast<uint32_t>(data[26]) << 8) |
                        static_cast<uint32_t>(data[27]);
    return true;
}

std::string makeConnectMessage(int width, int height, int fps, const std::string& transport, int streamPort) {
    std::stringstream ss;
    ss << "{\"version\":\"1.0\",\"type\":\"connect\",\"selected_ladder\":{"
       << "\"width\":" << width << ",\"height\":" << height << ",\"fps\":" << fps
       << "},\"transport\":\"" << transport << "\",\"stream_port\":" << streamPort << "}";
    return ss.str();
}

std::string makeStartMessage() {
    return "{\"version\":\"1.0\",\"type\":\"start\"}";
}

std::string makeStopMessage() {
    return "{\"version\":\"1.0\",\"type\":\"stop\"}";
}

std::string makePingMessage(uint64_t timestamp) {
    std::stringstream ss;
    ss << "{\"version\":\"1.0\",\"type\":\"ping\"";
    if (timestamp > 0) {
        ss << ",\"timestamp\":" << timestamp;
    }
    ss << "}";
    return ss.str();
}

std::string makePongMessage(uint64_t timestamp) {
    std::stringstream ss;
    ss << "{\"version\":\"1.0\",\"type\":\"pong\"";
    if (timestamp > 0) {
        ss << ",\"timestamp\":" << timestamp;
    }
    ss << "}";
    return ss.str();
}

std::string makeNackMessage(const std::vector<uint16_t>& seqs) {
    std::stringstream ss;
    ss << "{\"version\":\"1.0\",\"type\":\"nack\",\"seqs\":[";
    for (size_t i = 0; i < seqs.size(); ++i) {
        ss << seqs[i];
        if (i + 1 < seqs.size()) ss << ",";
    }
    ss << "]}";
    return ss.str();
}

std::string makePliMessage() {
    return "{\"version\":\"1.0\",\"type\":\"pli\"}";
}

std::string makeFeedbackMessage(double lossFraction, double jitterMs) {
    std::stringstream ss;
    ss << "{\"version\":\"1.0\",\"type\":\"feedback\",\"loss_fraction\":" << lossFraction
       << ",\"jitter_ms\":" << jitterMs << "}";
    return ss.str();
}

std::string makeFeedbackMessageV11(double lossFraction, double jitterMs, double nackRate, double rttMs,
                                   double arrivalDeltaMs, const std::string& congestionState,
                                   uint32_t timestampEcho, uint32_t seq) {
    std::stringstream ss;
    ss << "{\"version\":\"1.1\",\"type\":\"feedback\",\"seq\":" << seq
       << ",\"loss_fraction\":" << lossFraction
       << ",\"jitter_ms\":" << jitterMs
       << ",\"nack_rate\":" << nackRate
       << ",\"rtt_ms\":" << rttMs
       << ",\"arrival_delta_ms\":" << arrivalDeltaMs
       << ",\"congestion_state\":\"" << congestionState << "\""
       << ",\"timestamp_echo\":" << timestampEcho << "}";
    return ss.str();
}

std::vector<uint8_t> makeBinaryFeedback(uint32_t seq, double lossFraction, uint16_t nackCount, double jitterMs,
                                         double rttMs, double arrivalDeltaMs, uint32_t timestampEcho) {
    std::vector<uint8_t> pkt(32, 0);
    pkt[0] = 'F';
    pkt[1] = 'B';
    pkt[2] = 0x01;
    pkt[3] = 0x01;

    pkt[4] = (seq >> 24) & 0xFF;
    pkt[5] = (seq >> 16) & 0xFF;
    pkt[6] = (seq >> 8) & 0xFF;
    pkt[7] = seq & 0xFF;

    uint16_t lossQ16 = static_cast<uint16_t>(std::clamp(lossFraction, 0.0, 1.0) * 65535.0);
    pkt[8] = (lossQ16 >> 8) & 0xFF;
    pkt[9] = lossQ16 & 0xFF;

    pkt[10] = (nackCount >> 8) & 0xFF;
    pkt[11] = nackCount & 0xFF;

    uint32_t jitterFixed = static_cast<uint32_t>(jitterMs * 65536.0);
    pkt[12] = (jitterFixed >> 24) & 0xFF;
    pkt[13] = (jitterFixed >> 16) & 0xFF;
    pkt[14] = (jitterFixed >> 8) & 0xFF;
    pkt[15] = jitterFixed & 0xFF;

    uint32_t rttFixed = static_cast<uint32_t>(rttMs * 65536.0);
    pkt[16] = (rttFixed >> 24) & 0xFF;
    pkt[17] = (rttFixed >> 16) & 0xFF;
    pkt[18] = (rttFixed >> 8) & 0xFF;
    pkt[19] = rttFixed & 0xFF;

    int32_t deltaFixed = static_cast<int32_t>(arrivalDeltaMs * 65536.0);
    pkt[20] = (deltaFixed >> 24) & 0xFF;
    pkt[21] = (deltaFixed >> 16) & 0xFF;
    pkt[22] = (deltaFixed >> 8) & 0xFF;
    pkt[23] = deltaFixed & 0xFF;

    pkt[24] = (timestampEcho >> 24) & 0xFF;
    pkt[25] = (timestampEcho >> 16) & 0xFF;
    pkt[26] = (timestampEcho >> 8) & 0xFF;
    pkt[27] = timestampEcho & 0xFF;

    uint32_t crc = calculateCrc32(pkt.data(), 28);
    pkt[28] = (crc >> 24) & 0xFF;
    pkt[29] = (crc >> 16) & 0xFF;
    pkt[30] = (crc >> 8) & 0xFF;
    pkt[31] = crc & 0xFF;

    return pkt;
}

} // namespace phonecam
