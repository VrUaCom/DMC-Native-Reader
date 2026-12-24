// Video of the view on macOS: the core draws each frame at the size and rate
// its camera plan says (dmc_camera_plan_of, dmc_video_frame); AVAssetWriter
// encodes them, as Android's ViewRecorder hands them to MediaCodec.
@preconcurrency import AVFoundation
import CDMCReader
import CoreMedia
import CoreVideo
import QuartzCore

@MainActor
final class ViewRecorder {
    private var writer: AVAssetWriter?
    private var input: AVAssetWriterInput?
    private var adaptor: AVAssetWriterInputPixelBufferAdaptor?
    private var timer: Timer?
    private var soundInput: AVAssetWriterInput?
    private var soundFormat: CMAudioFormatDescription?
    private var frameIndex: Int64 = 0
    /// The film's clock: pictures are stamped with it and the sound is read as far as it went.
    private var started: CFTimeInterval = 0
    private var lastTime = CMTime.invalid
    private var soundRead: Int64 = 0
    private var soundWritten: Int64 = 0
    private var pending: [Int16] = []
    private static let rate = Int32(DMC_FILM_SOUND_RATE), channels = Int(DMC_FILM_SOUND_CHANNELS)
    private(set) var recording = false

    /// Starts recording the view to `url` (.mov). `frame` draws one frame into a buffer.
    func start(url: URL, viewWidth: Int, viewHeight: Int,
               frame: @escaping (_ rgba: UnsafeMutablePointer<UInt8>, _ capacity: Int) -> Bool,
               sound: @escaping (_ frames: Int) -> [Int16]) -> String? {
        let plan = dmc_camera_plan_of(true, Int32(viewWidth), Int32(viewHeight))
        guard plan.width > 0, plan.height > 0 else { return "The camera has no video plan for this view." }
        try? FileManager.default.removeItem(at: url)
        guard let writer = try? AVAssetWriter(outputURL: url, fileType: .mov) else { return "Could not create \(url.lastPathComponent)." }
        let codec: AVVideoCodecType = plan.format == 1 ? .hevc : .h264
        let settings: [String: Any] = [
            AVVideoCodecKey: codec,
            AVVideoWidthKey: Int(plan.width),
            AVVideoHeightKey: Int(plan.height),
            AVVideoCompressionPropertiesKey: [
                AVVideoAverageBitRateKey: max(1_000_000, Int(plan.quality)),
                AVVideoMaxKeyFrameIntervalDurationKey: Double(max(1, plan.keyframe_ms)) / 1000,
                AVVideoExpectedSourceFrameRateKey: Int(max(1, plan.fps)),
            ] as [String: Any],
        ]
        let input = AVAssetWriterInput(mediaType: .video, outputSettings: settings)
        input.expectsMediaDataInRealTime = true
        let adaptor = AVAssetWriterInputPixelBufferAdaptor(
            assetWriterInput: input,
            sourcePixelBufferAttributes: [kCVPixelBufferPixelFormatTypeKey as String: kCVPixelFormatType_32BGRA,
                                          kCVPixelBufferWidthKey as String: Int(plan.width),
                                          kCVPixelBufferHeightKey as String: Int(plan.height)])
        guard writer.canAdd(input) else { return "This Mac cannot encode the video plan." }
        writer.add(input)
        let soundInput = AVAssetWriterInput(mediaType: .audio, outputSettings: [
            AVFormatIDKey: kAudioFormatMPEG4AAC, AVSampleRateKey: Double(Self.rate),
            AVNumberOfChannelsKey: Self.channels, AVEncoderBitRateKey: 160_000,
        ])
        soundInput.expectsMediaDataInRealTime = true
        let hasSound = writer.canAdd(soundInput)
        if hasSound { writer.add(soundInput) }
        guard writer.startWriting() else { return writer.error?.localizedDescription ?? "Could not start recording." }
        writer.startSession(atSourceTime: .zero)
        self.writer = writer
        self.input = input
        self.adaptor = adaptor
        self.soundInput = hasSound ? soundInput : nil
        let fps = max(1, plan.fps)
        frameIndex = 0
        lastTime = .invalid
        soundRead = 0
        soundWritten = 0
        pending = []
        started = CACurrentMediaTime()
        recording = true
        dmc_video_begin()
        let width = Int(plan.width), height = Int(plan.height)
        var rgba = [UInt8](repeating: 0, count: width * height * 4)
        timer = Timer.scheduledTimer(withTimeInterval: 1.0 / Double(fps), repeats: true) { [weak self] _ in
            Task { @MainActor in
                guard let self, self.recording else { return }
                let ok = rgba.withUnsafeMutableBufferPointer { frame($0.baseAddress!, $0.count) }
                if ok { self.append(rgba: rgba, width: width, height: height) }
                let due = Int64((CACurrentMediaTime() - self.started) * Double(Self.rate)) - self.soundRead
                if self.soundInput != nil, due > 0 {
                    self.pending += sound(Int(due))
                    self.soundRead += due
                    self.appendSound()
                }
            }
        }
        return nil
    }

    /// Stops and finishes the file; `done` gets the core-free outcome line.
    func stop(done: @escaping (String) -> Void) {
        timer?.invalidate()
        timer = nil
        recording = false
        guard let writer, let input else { done("Nothing was recorded."); return }
        appendSound()
        input.markAsFinished()
        soundInput?.markAsFinished()
        let frames = frameIndex
        let name = writer.outputURL.lastPathComponent
        Task { @MainActor in
            await writer.finishWriting()
            done(writer.status == .completed ? "Saved \(name) (\(frames) frames)."
                                              : (writer.error?.localizedDescription ?? "Recording failed."))
        }
        self.writer = nil
        self.input = nil
        self.adaptor = nil
        soundInput = nil
        pending = []
    }

    private func append(rgba: [UInt8], width: Int, height: Int) {
        guard let input, let adaptor, input.isReadyForMoreMediaData, let pool = adaptor.pixelBufferPool else { return }
        var buffer: CVPixelBuffer?
        guard CVPixelBufferPoolCreatePixelBuffer(nil, pool, &buffer) == kCVReturnSuccess, let buffer else { return }
        CVPixelBufferLockBaseAddress(buffer, [])
        if let base = CVPixelBufferGetBaseAddress(buffer)?.assumingMemoryBound(to: UInt8.self) {
            let stride = CVPixelBufferGetBytesPerRow(buffer)
            rgba.withUnsafeBufferPointer { src in
                for y in 0..<height {
                    let row = base + y * stride
                    let from = y * width * 4
                    for x in 0..<width {  // RGBA -> BGRA
                        row[x * 4] = src[from + x * 4 + 2]
                        row[x * 4 + 1] = src[from + x * 4 + 1]
                        row[x * 4 + 2] = src[from + x * 4]
                        row[x * 4 + 3] = src[from + x * 4 + 3]
                    }
                }
            }
        }
        CVPixelBufferUnlockBaseAddress(buffer, [])
        let time = frameIndex == 0 ? CMTime.zero : CMTime(seconds: CACurrentMediaTime() - started, preferredTimescale: 90_000)
        guard !lastTime.isValid || time > lastTime else { return }
        if adaptor.append(buffer, withPresentationTime: time) {
            frameIndex += 1
            lastTime = time
        }
    }

    /// The waiting sound as one sample buffer; what the encoder has no room for waits on.
    private func appendSound() {
        guard let soundInput, soundInput.isReadyForMoreMediaData, !pending.isEmpty else { return }
        let bytesPerFrame = 2 * Self.channels
        if soundFormat == nil {
            var layout = AudioStreamBasicDescription(
                mSampleRate: Double(Self.rate), mFormatID: kAudioFormatLinearPCM,
                mFormatFlags: kAudioFormatFlagIsSignedInteger | kAudioFormatFlagIsPacked,
                mBytesPerPacket: UInt32(bytesPerFrame), mFramesPerPacket: 1, mBytesPerFrame: UInt32(bytesPerFrame),
                mChannelsPerFrame: UInt32(Self.channels), mBitsPerChannel: 16, mReserved: 0)
            CMAudioFormatDescriptionCreate(allocator: nil, asbd: &layout, layoutSize: 0, layout: nil, magicCookieSize: 0,
                                           magicCookie: nil, extensions: nil, formatDescriptionOut: &soundFormat)
        }
        let frames = pending.count / Self.channels, bytes = frames * bytesPerFrame
        var block: CMBlockBuffer?
        guard let soundFormat,
              CMBlockBufferCreateWithMemoryBlock(allocator: nil, memoryBlock: nil, blockLength: bytes, blockAllocator: nil,
                                                 customBlockSource: nil, offsetToData: 0, dataLength: bytes,
                                                 flags: kCMBlockBufferAssureMemoryNowFlag, blockBufferOut: &block) == kCMBlockBufferNoErr,
              let block,
              pending.withUnsafeBytes({ CMBlockBufferReplaceDataBytes(with: $0.baseAddress!, blockBuffer: block, offsetIntoDestination: 0,
                                                                      dataLength: bytes) }) == kCMBlockBufferNoErr
        else { return }
        var buffer: CMSampleBuffer?
        guard CMAudioSampleBufferCreateReadyWithPacketDescriptions(
            allocator: nil, dataBuffer: block, formatDescription: soundFormat, sampleCount: frames,
            presentationTimeStamp: CMTime(value: soundWritten, timescale: Self.rate), packetDescriptions: nil,
            sampleBufferOut: &buffer) == noErr, let buffer, soundInput.append(buffer) else { return }
        soundWritten += Int64(frames)
        pending.removeAll(keepingCapacity: true)
    }
}
