#ifndef PHONECAM_IPC_H
#define PHONECAM_IPC_H

#include <cstdint>
#include <cstring>
#include <string>
#include <vector>
#include <cerrno>

#if defined(__APPLE__) || defined(__linux__) || defined(__unix__)
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#include <fcntl.h>
#endif

namespace phonecam {

constexpr uint32_t PHONECAM_IPC_MAGIC = 0x5043414D; // 'PCAM'
constexpr const char* PHONECAM_IPC_SOCKET_PATH = "/tmp/phonecam_cmio.sock";

enum class PhoneCamIPCMessageType : uint32_t {
    Frame = 1,
    Heartbeat = 2,
    Shutdown = 3
};

enum class PhoneCamIPCPixelFormat : uint32_t {
    BGRA = 0x42475241, // 'BGRA' - kCVPixelFormatType_32BGRA
    NV12 = 0x34323076  // '420v' - kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange
};

#pragma pack(push, 1)
struct PhoneCamIPCHeader {
    uint32_t magic;         // PHONECAM_IPC_MAGIC
    uint32_t messageType;   // PhoneCamIPCMessageType
    uint32_t width;         // Frame width (e.g. 3840, 1920)
    uint32_t height;        // Frame height (e.g. 2160, 1080)
    uint32_t pixelFormat;   // PhoneCamIPCPixelFormat ('BGRA' or '420v')
    uint32_t payloadSize;   // Size of frame pixel data following header
    uint64_t frameNumber;   // Monotonic frame index
    uint64_t timestampNs;   // Host monotonic timestamp in nanoseconds
    uint32_t rtpTimestamp;  // RTP timestamp
};
#pragma pack(pop)

inline bool validateIPCHeader(const PhoneCamIPCHeader& header, size_t maxAllowedPayload = 64 * 1024 * 1024) {
    if (header.magic != PHONECAM_IPC_MAGIC) return false;
    if (header.messageType < 1 || header.messageType > 3) return false;
    if (header.messageType == static_cast<uint32_t>(PhoneCamIPCMessageType::Frame)) {
        if (header.width == 0 || header.width > 7680) return false;
        if (header.height == 0 || header.height > 4320) return false;
        if (header.payloadSize == 0 || header.payloadSize > maxAllowedPayload) return false;
    }
    return true;
}

#if defined(__APPLE__) || defined(__linux__) || defined(__unix__)
class PhoneCamIPCClient {
public:
    PhoneCamIPCClient(const std::string& socketPath = PHONECAM_IPC_SOCKET_PATH)
        : socketPath_(socketPath), fd_(-1), frameCounter_(0) {}

    ~PhoneCamIPCClient() {
        disconnect();
    }

    bool connectSocket() {
        if (fd_ >= 0) return true;
        fd_ = socket(AF_UNIX, SOCK_STREAM, 0);
        if (fd_ < 0) return false;

        struct sockaddr_un addr;
        std::memset(&addr, 0, sizeof(addr));
        addr.sun_family = AF_UNIX;
        std::strncpy(addr.sun_path, socketPath_.c_str(), sizeof(addr.sun_path) - 1);

        if (connect(fd_, (struct sockaddr*)&addr, sizeof(addr)) < 0) {
            close(fd_);
            fd_ = -1;
            return false;
        }
        return true;
    }

    void disconnect() {
        if (fd_ >= 0) {
            close(fd_);
            fd_ = -1;
        }
    }

    bool sendFrame(uint32_t width, uint32_t height, uint32_t pixelFormat,
                   const uint8_t* payload, size_t payloadSize,
                   uint64_t timestampNs, uint32_t rtpTimestamp) {
        if (!connectSocket()) return false;

        PhoneCamIPCHeader header;
        header.magic = PHONECAM_IPC_MAGIC;
        header.messageType = static_cast<uint32_t>(PhoneCamIPCMessageType::Frame);
        header.width = width;
        header.height = height;
        header.pixelFormat = pixelFormat;
        header.payloadSize = static_cast<uint32_t>(payloadSize);
        header.frameNumber = ++frameCounter_;
        header.timestampNs = timestampNs;
        header.rtpTimestamp = rtpTimestamp;

        if (sendAll(&header, sizeof(header)) != sizeof(header)) {
            disconnect();
            return false;
        }

        if (payloadSize > 0 && payload != nullptr) {
            if (sendAll(payload, payloadSize) != payloadSize) {
                disconnect();
                return false;
            }
        }
        return true;
    }

    bool isConnected() const {
        return fd_ >= 0;
    }

private:
    ssize_t sendAll(const void* buf, size_t len) {
        size_t totalSent = 0;
        const char* ptr = static_cast<const char*>(buf);
        while (totalSent < len) {
            ssize_t sent = write(fd_, ptr + totalSent, len - totalSent);
            if (sent <= 0) {
                if (errno == EINTR) continue;
                return -1;
            }
            totalSent += sent;
        }
        return static_cast<ssize_t>(totalSent);
    }

    std::string socketPath_;
    int fd_;
    uint64_t frameCounter_;
};
#endif

} // namespace phonecam

#endif // PHONECAM_IPC_H
