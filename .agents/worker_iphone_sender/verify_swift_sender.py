import os
import sys

def check_file(path, expected_symbols):
    print(f"Checking {os.path.basename(path)}...")
    if not os.path.exists(path):
        print(f"ERROR: File missing: {path}")
        return False
    
    with open(path, "r", encoding="utf8") as f:
        content = f.read()
    
    missing = []
    for sym in expected_symbols:
        if sym not in content:
            missing.append(sym)
            
    if missing:
        print(f"FAIL: {os.path.basename(path)} missing symbols: {missing}")
        return False
    else:
        print(f"PASS: {os.path.basename(path)} contains all required symbols.")
        return True

def main():
    base_dir = r"C:\Users\alpya\Documents\GitHub\PhoneCamRedux\ios"
    
    files_and_symbols = [
        (
            os.path.join(base_dir, "PhoneCamSend", "CaptureEncoder.swift"),
            ["enum VideoCodec", "enum CameraPosition", "case hevc", "case h264", "case mjpeg", "case back", "case front", "CMVideoFormatDescriptionGetH264ParameterSetAtIndex", "CMVideoFormatDescriptionGetHEVCParameterSetAtIndex", "kCMVideoCodecType_JPEG"]
        ),
        (
            os.path.join(base_dir, "PhoneCamSend", "RtpSwiftPacketizer.swift"),
            ["public private(set) var codec: VideoCodec", "case .mjpeg:", "case .h264:", "case .hevc:", "buildH264FuAPackets", "h264NalTypeFuA = 28", "h264NalTypeAud = 9"]
        ),
        (
            os.path.join(base_dir, "PhoneCamSend", "ControlClient.swift"),
            ["public let codec: VideoCodec", "codec: .hevc", "codec: .h264", "codec: .mjpeg", "reqCodec"]
        ),
        (
            os.path.join(base_dir, "PhoneCamSend", "StreamController.swift"),
            ["selectedCameraPosition", "setCameraPosition", "selectLadder", "tcpFrameCounter", "tcpByteCounter", "liveFps", "liveMbps"]
        ),
        (
            os.path.join(base_dir, "PhoneCamSend", "ContentView.swift"),
            ["selectedCamera", "selectedCodec", "Picker(\"Camera\"", "Picker(\"Codec\"", "Capture & Codec Settings"]
        ),
        (
            os.path.join(base_dir, "PhoneCamSendTests", "PhoneCamSendTests.swift"),
            ["testH264PacketizationSingleNalAndFuA", "testH264AudNalsAreDropped", "testMjpegPacketization", "testControlClientH264AndMjpegLadders", "testCaptureEncoderConfiguration"]
        ),
        (
            os.path.join(base_dir, "PhoneCamSend.xcodeproj", "project.pbxproj"),
            ["CaptureEncoder.swift in Sources for Tests", "ControlClient.swift in Sources for Tests", "StreamController.swift in Sources for Tests", "UdpStreamSender.swift in Sources for Tests"]
        )
    ]
    
    all_ok = True
    for path, symbols in files_and_symbols:
        if not check_file(path, symbols):
            all_ok = False
            
    if all_ok:
        print("\nAll iPhone Sender verification checks PASSED!")
        sys.exit(0)
    else:
        print("\nVerification checks FAILED!")
        sys.exit(1)

if __name__ == "__main__":
    main()
