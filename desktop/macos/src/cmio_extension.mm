#import <Foundation/Foundation.h>
#import <CoreMedia/CoreMedia.h>
#import <CoreMediaIO/CMIOExtension.h>
#import <CoreVideo/CoreVideo.h>

#include "phonecam_ipc.h"
#include <iostream>
#include <vector>
#include <atomic>
#include <thread>
#include <chrono>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#include <mach/mach_time.h>

@interface PhoneCamCMIOStreamSource : NSObject <CMIOExtensionStreamSource>
@property (nonatomic, strong) CMIOExtensionStream *stream;
@property (nonatomic, strong) dispatch_queue_t queue;
- (instancetype)initWithLocalizedName:(NSString *)localizedName streamID:(NSUUID *)streamID;
- (void)pushPixelBuffer:(CVPixelBufferRef)pixelBuffer hostTimeNs:(uint64_t)hostTimeNs rtpTimestamp:(uint32_t)rtpTimestamp;
@end

@interface PhoneCamCMIODeviceSource : NSObject <CMIOExtensionDeviceSource>
@property (nonatomic, strong) CMIOExtensionDevice *device;
@property (nonatomic, strong) PhoneCamCMIOStreamSource *streamSource;
- (instancetype)initWithLocalizedName:(NSString *)localizedName deviceID:(NSUUID *)deviceID;
@end

@interface PhoneCamCMIOProviderDelegate : NSObject <CMIOExtensionProviderDelegate>
@property (nonatomic, strong) CMIOExtensionProvider *provider;
@property (nonatomic, strong) PhoneCamCMIODeviceSource *deviceSource;
@end

// Implementation of PhoneCamCMIOStreamSource
@implementation PhoneCamCMIOStreamSource {
    std::atomic<bool> _streaming;
    std::atomic<bool> _hostConnected;
    std::thread _socketThread;
    std::thread _fallbackThread;
    uint64_t _frameCounter;
    CMVideoFormatDescriptionRef _formatDescBGRA;
    CMVideoFormatDescriptionRef _formatDescNV12;
    int _serverFd;
}

- (instancetype)initWithLocalizedName:(NSString *)localizedName streamID:(NSUUID *)streamID {
    self = [super init];
    if (self) {
        _streaming = false;
        _hostConnected = false;
        _frameCounter = 0;
        _serverFd = -1;
        _queue = dispatch_queue_create("com.phonecam.cmio.streamqueue", DISPATCH_QUEUE_SERIAL);

        // Create format descriptions
        CMVideoFormatDescriptionCreate(kCFAllocatorDefault, kCVPixelFormatType_32BGRA, 3840, 2160, NULL, &_formatDescBGRA);
        CMVideoFormatDescriptionCreate(kCFAllocatorDefault, kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange, 3840, 2160, NULL, &_formatDescNV12);

        // Build supported stream formats
        CMIOExtensionStreamFormat *format4KBGRA = [CMIOExtensionStreamFormat streamFormatWithFormatDescription:_formatDescBGRA
                                                                                                maxFrameDuration:CMTimeMake(1, 60)
                                                                                                minFrameDuration:CMTimeMake(1, 60)
                                                                                            validFrameDurations:nil];
        CMIOExtensionStreamFormat *format4KNV12 = [CMIOExtensionStreamFormat streamFormatWithFormatDescription:_formatDescNV12
                                                                                                maxFrameDuration:CMTimeMake(1, 60)
                                                                                                minFrameDuration:CMTimeMake(1, 60)
                                                                                            validFrameDurations:nil];

        _stream = [CMIOExtensionStream streamWithLocalizedName:localizedName
                                                       streamID:streamID
                                                      direction:CMIOExtensionStreamDirectionOutput
                                                      clockType:CMIOExtensionStreamClockTypeHostTime
                                                         source:self];
        [_stream setFormats:@[format4KBGRA, format4KNV12]];
        [_stream setActiveFormatIndex:0 error:nil];
    }
    return self;
}

- (void)dealloc {
    [self stopIPCServer];
    if (_formatDescBGRA) CFRelease(_formatDescBGRA);
    if (_formatDescNV12) CFRelease(_formatDescNV12);
}

- (NSSet<CMIOExtensionProperty> *)availableProperties {
    return [NSSet setWithObjects:CMIOExtensionPropertyStreamFrameDuration,
                                  CMIOExtensionPropertyStreamActiveFormatIndex, nil];
}

- (CMIOExtensionStreamProperties *)streamPropertiesForProperties:(NSSet<CMIOExtensionProperty> *)properties error:(NSError **)outError {
    CMIOExtensionStreamProperties *props = [CMIOExtensionStreamProperties streamPropertiesWithDictionary:@{}];
    if ([properties containsObject:CMIOExtensionPropertyStreamFrameDuration]) {
        props.frameDuration = CMTimeMake(1, 60);
    }
    if ([properties containsObject:CMIOExtensionPropertyStreamActiveFormatIndex]) {
        props.activeFormatIndex = @(0);
    }
    return props;
}

- (BOOL)setStreamProperties:(CMIOExtensionStreamProperties *)streamProperties error:(NSError **)outError {
    if (streamProperties.activeFormatIndex != nil) {
        [_stream setActiveFormatIndex:streamProperties.activeFormatIndex.unsignedIntegerValue error:outError];
    }
    return YES;
}

- (BOOL)authorizedToStartStreamForClient:(CMIOExtensionClient *)client {
    std::cout << "[PhoneCamCMIO] Client authorized to start stream: " << client.clientID.UUIDString.UTF8String << std::endl;
    return YES;
}

- (BOOL)startStreamAndAuditToken:(CMIOExtensionClient *)client error:(NSError **)outError {
    std::cout << "[PhoneCamCMIO] Stream starting requested by client: " << client.clientID.UUIDString.UTF8String << std::endl;
    _streaming = true;
    [self startIPCServer];
    [self startFallbackGenerator];
    return YES;
}

- (BOOL)stopStreamAndAuditToken:(CMIOExtensionClient *)client error:(NSError **)outError {
    std::cout << "[PhoneCamCMIO] Stream stopping requested by client: " << client.clientID.UUIDString.UTF8String << std::endl;
    _streaming = false;
    [self stopIPCServer];
    return YES;
}

- (void)startIPCServer {
    if (_socketThread.joinable()) return;
    _socketThread = std::thread([self]() {
        [self runIPCListener];
    });
}

- (void)stopIPCServer {
    _streaming = false;
    if (_serverFd >= 0) {
        close(_serverFd);
        _serverFd = -1;
    }
    unlink(phonecam::PHONECAM_IPC_SOCKET_PATH);
    if (_socketThread.joinable()) {
        _socketThread.join();
    }
    if (_fallbackThread.joinable()) {
        _fallbackThread.join();
    }
}

- (void)runIPCListener {
    unlink(phonecam::PHONECAM_IPC_SOCKET_PATH);
    _serverFd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (_serverFd < 0) {
        std::cerr << "[PhoneCamCMIO] Failed to create IPC socket." << std::endl;
        return;
    }

    struct sockaddr_un addr;
    std::memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    std::strncpy(addr.sun_path, phonecam::PHONECAM_IPC_SOCKET_PATH, sizeof(addr.sun_path) - 1);

    if (bind(_serverFd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        std::cerr << "[PhoneCamCMIO] IPC bind failed." << std::endl;
        close(_serverFd);
        _serverFd = -1;
        return;
    }

    if (listen(_serverFd, 5) < 0) {
        std::cerr << "[PhoneCamCMIO] IPC listen failed." << std::endl;
        close(_serverFd);
        _serverFd = -1;
        return;
    }

    std::cout << "[PhoneCamCMIO] Listening for host app IPC on " << phonecam::PHONECAM_IPC_SOCKET_PATH << std::endl;

    while (_streaming) {
        int clientFd = accept(_serverFd, NULL, NULL);
        if (clientFd < 0) {
            if (!_streaming) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
            continue;
        }

        std::cout << "[PhoneCamCMIO] Host app connected to IPC socket." << std::endl;
        _hostConnected = true;

        while (_streaming) {
            phonecam::PhoneCamIPCHeader header;
            ssize_t n = read(clientFd, &header, sizeof(header));
            if (n <= 0) {
                if (n < 0 && errno == EINTR) continue;
                break; // Disconnected
            }

            if (n != sizeof(header) || !phonecam::validateIPCHeader(header)) {
                std::cerr << "[PhoneCamCMIO] Invalid IPC header received." << std::endl;
                break;
            }

            std::vector<uint8_t> payload(header.payloadSize);
            size_t bytesRead = 0;
            bool readOk = true;
            while (bytesRead < header.payloadSize) {
                ssize_t r = read(clientFd, payload.data() + bytesRead, header.payloadSize - bytesRead);
                if (r <= 0) {
                    if (r < 0 && errno == EINTR) continue;
                    readOk = false;
                    break;
                }
                bytesRead += r;
            }

            if (!readOk) break;

            // Process valid frame
            if (header.messageType == static_cast<uint32_t>(phonecam::PhoneCamIPCMessageType::Frame)) {
                CVPixelBufferRef pixelBuffer = NULL;
                OSType pixelFormat = (header.pixelFormat == static_cast<uint32_t>(phonecam::PhoneCamIPCPixelFormat::NV12)) ?
                    kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange : kCVPixelFormatType_32BGRA;

                CVReturn status = CVPixelBufferCreate(kCFAllocatorDefault, header.width, header.height, pixelFormat, NULL, &pixelBuffer);
                if (status == kCVReturnSuccess && pixelBuffer) {
                    CVPixelBufferLockBaseAddress(pixelBuffer, 0);
                    void *baseAddr = CVPixelBufferGetBaseAddress(pixelBuffer);
                    size_t bytesPerRow = CVPixelBufferGetBytesPerRow(pixelBuffer);
                    size_t copyLen = (payload.size() < bytesPerRow * header.height) ? payload.size() : bytesPerRow * header.height;
                    std::memcpy(baseAddr, payload.data(), copyLen);
                    CVPixelBufferUnlockBaseAddress(pixelBuffer, 0);

                    [self pushPixelBuffer:pixelBuffer hostTimeNs:header.timestampNs rtpTimestamp:header.rtpTimestamp];
                    CVPixelBufferRelease(pixelBuffer);
                }
            }
        }

        close(clientFd);
        _hostConnected = false;
        std::cout << "[PhoneCamCMIO] Host app disconnected from IPC socket." << std::endl;
    }
}

- (void)startFallbackGenerator {
    if (_fallbackThread.joinable()) return;
    _fallbackThread = std::thread([self]() {
        uint64_t frameIdx = 0;
        while (_streaming) {
            std::this_thread::sleep_for(std::chrono::milliseconds(16)); // ~60 FPS
            if (!_streaming) break;
            if (_hostConnected) continue; // Host app streaming real frames

            // Generate fallback frame
            uint32_t width = 1920;
            uint32_t height = 1080;
            CVPixelBufferRef pixelBuffer = NULL;
            CVReturn status = CVPixelBufferCreate(kCFAllocatorDefault, width, height, kCVPixelFormatType_32BGRA, NULL, &pixelBuffer);
            if (status == kCVReturnSuccess && pixelBuffer) {
                CVPixelBufferLockBaseAddress(pixelBuffer, 0);
                uint32_t *baseAddr = (uint32_t *)CVPixelBufferGetBaseAddress(pixelBuffer);
                size_t bytesPerRow = CVPixelBufferGetBytesPerRow(pixelBuffer) / 4;

                uint8_t r = static_cast<uint8_t>((frameIdx * 2) % 255);
                uint8_t g = static_cast<uint8_t>((frameIdx * 3) % 255);
                uint8_t b = static_cast<uint8_t>((frameIdx * 5) % 255);
                uint32_t color = (0xFF << 24) | (r << 16) | (g << 8) | b;

                for (size_t y = 0; y < height; ++y) {
                    for (size_t x = 0; x < width; ++x) {
                        baseAddr[y * bytesPerRow + x] = color;
                    }
                }
                CVPixelBufferUnlockBaseAddress(pixelBuffer, 0);

                uint64_t hostTimeNs = mach_absolute_time();
                [self pushPixelBuffer:pixelBuffer hostTimeNs:hostTimeNs rtpTimestamp:static_cast<uint32_t>(frameIdx)];
                CVPixelBufferRelease(pixelBuffer);
            }
            frameIdx++;
        }
    });
}

- (void)pushPixelBuffer:(CVPixelBufferRef)pixelBuffer hostTimeNs:(uint64_t)hostTimeNs rtpTimestamp:(uint32_t)rtpTimestamp {
    if (!_streaming || !pixelBuffer) return;

    CMVideoFormatDescriptionRef formatDesc = NULL;
    CMVideoFormatDescriptionCreateForImageBuffer(kCFAllocatorDefault, pixelBuffer, &formatDesc);
    if (!formatDesc) return;

    CMSampleTimingInfo timingInfo;
    timingInfo.duration = CMTimeMake(1, 60);
    timingInfo.presentationTimeStamp = CMTimeMake(hostTimeNs, 1000000000);
    timingInfo.decodeTimeStamp = kCMTimeInvalid;

    CMSampleBufferRef sampleBuffer = NULL;
    OSStatus status = CMSampleBufferCreateForImageBuffer(kCFAllocatorDefault,
                                                         pixelBuffer,
                                                         true,
                                                         NULL,
                                                         NULL,
                                                         formatDesc,
                                                         &timingInfo,
                                                         &sampleBuffer);
    CFRelease(formatDesc);

    if (status == noErr && sampleBuffer) {
        [_stream sendSampleBuffer:sampleBuffer
                    discontinuity:CMIOExtensionStreamDiscontinuityFlagNone
           hostTimeInNanoseconds:hostTimeNs];
        CFRelease(sampleBuffer);
    }
}

@end

// Implementation of PhoneCamCMIODeviceSource
@implementation PhoneCamCMIODeviceSource

- (instancetype)initWithLocalizedName:(NSString *)localizedName deviceID:(NSUUID *)deviceID {
    self = [super init];
    if (self) {
        _streamSource = [[PhoneCamCMIOStreamSource alloc] initWithLocalizedName:@"PhoneCam Video Stream"
                                                                        streamID:[[NSUUID alloc] initWithUUIDString:@"B2C3D4E5-F6A7-8901-2345-6789ABCDEF01"]];

        _device = [CMIOExtensionDevice deviceWithLocalizedName:localizedName
                                                       deviceID:deviceID
                                                 legacyDeviceID:nil
                                                         source:self];
        NSError *error = nil;
        [_device addStream:_streamSource.stream error:&error];
        if (error) {
            std::cerr << "[PhoneCamCMIO] Error adding stream to device: " << error.localizedDescription.UTF8String << std::endl;
        }
    }
    return self;
}

- (NSSet<CMIOExtensionProperty> *)availableProperties {
    return [NSSet setWithObjects:CMIOExtensionPropertyDeviceModel,
                                  CMIOExtensionPropertyDeviceIsRunningSomewhere, nil];
}

- (CMIOExtensionDeviceProperties *)devicePropertiesForProperties:(NSSet<CMIOExtensionProperty> *)properties error:(NSError **)outError {
    CMIOExtensionDeviceProperties *props = [CMIOExtensionDeviceProperties devicePropertiesWithDictionary:@{}];
    if ([properties containsObject:CMIOExtensionPropertyDeviceModel]) {
        props.model = @"PhoneCam Virtual Camera";
    }
    if ([properties containsObject:CMIOExtensionPropertyDeviceIsRunningSomewhere]) {
        props.isRunningSomewhere = @(YES);
    }
    return props;
}

- (BOOL)setDeviceProperties:(CMIOExtensionDeviceProperties *)deviceProperties error:(NSError **)outError {
    return YES;
}

@end

// Implementation of PhoneCamCMIOProviderDelegate
@implementation PhoneCamCMIOProviderDelegate

- (instancetype)init {
    self = [super init];
    if (self) {
        _deviceSource = [[PhoneCamCMIODeviceSource alloc] initWithLocalizedName:@"PhoneCam Virtual Camera"
                                                                        deviceID:[[NSUUID alloc] initWithUUIDString:@"A1B2C3D4-E5F6-7890-1234-56789ABCDEF0"]];
    }
    return self;
}

- (BOOL)provider:(CMIOExtensionProvider *)provider connectClient:(CMIOExtensionClient *)client {
    std::cout << "[PhoneCamCMIO] Client connecting to provider: " << client.clientID.UUIDString.UTF8String << std::endl;
    return YES;
}

- (void)provider:(CMIOExtensionProvider *)provider disconnectClient:(CMIOExtensionClient *)client {
    std::cout << "[PhoneCamCMIO] Client disconnected from provider: " << client.clientID.UUIDString.UTF8String << std::endl;
}

@end

int main(int argc, char* argv[]) {
    @autoreleasepool {
        std::cout << "Starting PhoneCam CMIO Extension (com.phonecam.PhoneCamCMIO)..." << std::endl;
        PhoneCamCMIOProviderDelegate* delegate = [[PhoneCamCMIOProviderDelegate alloc] init];
        CMIOExtensionProvider* provider = [CMIOExtensionProvider startProviderWithExtensionDelegate:delegate];
        delegate.provider = provider;

        if (provider) {
            NSError *error = nil;
            [provider addDevice:delegate.deviceSource.device error:&error];
            if (error) {
                std::cerr << "[PhoneCamCMIO] Failed to add device to provider: " << error.localizedDescription.UTF8String << std::endl;
                return 1;
            }
            std::cout << "[PhoneCamCMIO] CoreMediaIO extension provider registered successfully with PhoneCam Virtual Camera device." << std::endl;
            [[NSRunLoop currentRunLoop] run];
        } else {
            std::cerr << "[PhoneCamCMIO] Failed to start CoreMediaIO extension provider." << std::endl;
            return 1;
        }
    }
    return 0;
}
