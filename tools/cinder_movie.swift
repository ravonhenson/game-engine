// Encode the Vulkan capture sequence without a third-party video dependency.
import AVFoundation
import CoreGraphics
import ImageIO

struct ExportFailure: Error {
    let reason: String
    init(_ reason: String) { self.reason = reason }
}

let frames = URL(fileURLWithPath: CommandLine.arguments[1], isDirectory: true)
let output = URL(fileURLWithPath: CommandLine.arguments[2])
let width = 1280, height = 720
let fps: Int32 = 30
let writer = try AVAssetWriter(outputURL: output, fileType: .mp4)
let video = AVAssetWriterInput(mediaType: .video, outputSettings: [
    AVVideoCodecKey: AVVideoCodecType.h264,
    AVVideoWidthKey: width,
    AVVideoHeightKey: height,
    AVVideoCompressionPropertiesKey: [AVVideoAverageBitRateKey: 3_200_000,
                                      AVVideoMaxKeyFrameIntervalKey: 60]
])
let format = kCVPixelFormatType_32BGRA
let buffers = AVAssetWriterInputPixelBufferAdaptor(
    assetWriterInput: video,
    sourcePixelBufferAttributes: [kCVPixelBufferPixelFormatTypeKey as String: format,
                                  kCVPixelBufferWidthKey as String: width,
                                  kCVPixelBufferHeightKey as String: height])
writer.add(video)
guard writer.startWriting() else { throw writer.error ?? ExportFailure("Could not start encoding") }
writer.startSession(atSourceTime: .zero)
guard let pool = buffers.pixelBufferPool else { throw ExportFailure("No pixel buffer pool") }

func load(_ frame: Int) throws -> CVPixelBuffer {
    let url = frames.appendingPathComponent("\(frame).png")
    guard let source = CGImageSourceCreateWithURL(url as CFURL, nil),
          let image = CGImageSourceCreateImageAtIndex(source, 0, nil) else {
        throw ExportFailure("Missing frame \(frame)")
    }
    var result: CVPixelBuffer?
    guard CVPixelBufferPoolCreatePixelBuffer(nil, pool, &result) == kCVReturnSuccess,
          let pixels = result, CVPixelBufferLockBaseAddress(pixels, []) == kCVReturnSuccess
    else { throw ExportFailure("No pixel buffer") }
    defer { CVPixelBufferUnlockBaseAddress(pixels, []) }
    let layout = CGBitmapInfo.byteOrder32Little.rawValue | CGImageAlphaInfo.noneSkipFirst.rawValue
    guard let context = CGContext(data: CVPixelBufferGetBaseAddress(pixels),
                                  width: width, height: height, bitsPerComponent: 8,
                                  bytesPerRow: CVPixelBufferGetBytesPerRow(pixels),
                                  space: CGColorSpaceCreateDeviceRGB(), bitmapInfo: layout)
    else { throw ExportFailure("No BGRA context") }
    context.interpolationQuality = .high
    context.draw(image, in: CGRect(x: 0, y: 0, width: width, height: height))
    return pixels
}

for frame in 0..<900 {
    try autoreleasepool {
        while !video.isReadyForMoreMediaData {
            if writer.status != .writing { throw writer.error ?? ExportFailure("Encoder stopped") }
            Thread.sleep(forTimeInterval: 0.002)
        }
        let time = CMTime(value: CMTimeValue(frame), timescale: fps)
        guard buffers.append(try load(frame), withPresentationTime: time) else {
            throw writer.error ?? ExportFailure("Failed at frame \(frame)")
        }
    }
}
video.markAsFinished()
let done = DispatchSemaphore(value: 0)
writer.finishWriting { done.signal() }
done.wait()
guard writer.status == .completed else { throw writer.error ?? ExportFailure("Incomplete movie") }
print("Exported \(output.path) at \(width)x\(height), 30 fps")
