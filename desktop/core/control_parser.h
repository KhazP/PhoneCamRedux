#pragma once
#include <cstdint>
#include <string>
#include <vector>
#include <map>

namespace phonecam {

struct JsonValue {
    enum class Type { Null, Bool, Number, String, Array, Object };
    Type type = Type::Null;
    bool boolVal = false;
    double numVal = 0.0;
    std::string strVal;
    std::vector<JsonValue> arrVal;
    std::map<std::string, JsonValue> objVal;

    bool isNull() const { return type == Type::Null; }
    bool isBool() const { return type == Type::Bool; }
    bool isNumber() const { return type == Type::Number; }
    bool isString() const { return type == Type::String; }
    bool isArray() const { return type == Type::Array; }
    bool isObject() const { return type == Type::Object; }

    const JsonValue& operator[](const std::string& key) const {
        static const JsonValue nullVal;
        if (type != Type::Object) return nullVal;
        auto it = objVal.find(key);
        if (it == objVal.end()) return nullVal;
        return it->second;
    }

    const JsonValue& operator[](size_t index) const {
        static const JsonValue nullVal;
        if (type != Type::Array || index >= arrVal.size()) return nullVal;
        return arrVal[index];
    }
};

class JsonParser {
public:
    static JsonValue parse(const std::string& json);
};

struct ControlMessage {
    std::string version;
    std::string type;
    std::string status;
    std::string deviceName;
    std::string transport;
    int streamPort = 0;
    int width = 0;
    int height = 0;
    int fps = 0;
    int bitrate = 0;
    std::vector<uint16_t> seqs;
    double lossFraction = 0.0;
    double jitterMs = 0.0;

    uint64_t timestamp = 0;

    // Extended feedback fields (v1.1 JSON & 32-byte binary format)
    uint32_t feedbackSeq = 0;
    uint16_t nackCount = 0;
    double nackRate = 0.0;
    double rttMs = 0.0;
    double arrivalDeltaMs = 0.0;
    std::string congestionState = "normal";
    uint32_t timestampEcho = 0;
    bool isBinaryFeedback = false;
};

ControlMessage parseControlMessage(const std::string& jsonStr);
bool parseBinaryFeedback(const uint8_t* data, size_t len, ControlMessage& msg);
uint32_t calculateCrc32(const uint8_t* data, size_t len);

std::string makeConnectMessage(int width, int height, int fps, const std::string& transport, int streamPort);
std::string makeStartMessage();
std::string makeStopMessage();
std::string makePingMessage(uint64_t timestamp = 0);
std::string makePongMessage(uint64_t timestamp = 0);
std::string makeNackMessage(const std::vector<uint16_t>& seqs);
std::string makePliMessage();
std::string makeFeedbackMessage(double lossFraction, double jitterMs);
std::string makeFeedbackMessageV11(double lossFraction, double jitterMs, double nackRate, double rttMs,
                                   double arrivalDeltaMs, const std::string& congestionState,
                                   uint32_t timestampEcho, uint32_t seq);
std::vector<uint8_t> makeBinaryFeedback(uint32_t seq, double lossFraction, uint16_t nackCount, double jitterMs,
                                         double rttMs, double arrivalDeltaMs, uint32_t timestampEcho);

} // namespace phonecam
